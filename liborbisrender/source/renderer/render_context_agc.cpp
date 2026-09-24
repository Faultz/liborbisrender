#include "render_context_agc.h"

void* allocMemAgc(size_t size, void* userData)
{
	auto onion_allocator = render_context_agc::get_onion_allocator();
	if (onion_allocator)
		return render_context_agc::get_onion_allocator()->allocate(size, 8, "");

	return nullptr;
}
void freeMemAgc(void* ptr, void* userData)
{
	auto onion_allocator = render_context_agc::get_onion_allocator();
	if (onion_allocator)
		render_context_agc::get_onion_allocator()->free(ptr);
}

eqevent_agc::~eqevent_agc()
{
}

void eqevent_agc::create(const std::string& name)
{
	SceKernelEqueue event_queue;
	auto res = sceKernelCreateEqueue(&event_queue, name.data());
	if (res < 0)
	{
		LOG_ERROR("failed to create event queue: 0x%08X\n", res);
		return;
	}

	this->equeue = event_queue;
	this->name = name;
}

void eqevent_agc::release()
{
	sceKernelDeleteEqueue(equeue);
}

bool eqevent_agc::wait()
{
	SceKernelEvent ev;
	int num;
	sceKernelWaitEqueue(equeue, &ev, 1, &num, nullptr);
	return true;
}

bool render_context_agc::create(uint32_t flags_, std::function<void(int)> user_callback_, std::function<void(ImGuiIO&)> load_fonts_cb)
{
	if (is_initialized())
		return false;

	flags = flags_;
	user_callback = user_callback_;

	if (!create_allocators(25_MB, 25_MB))
		return false;

	texture_agc::allocator = garlic_memory_allocator;

	debug_ctx.frame_fps_history.resize(120, 0.0f);
	debug_ctx.last_frame_time = sceKernelGetProcessTime();

	target_count = kMaxFrameContexts;

	if (!create_contexts())
		return false;

	curr_frame_index = 0;
	curr_frame_context = frame_contexts[0];
	current_dcb = curr_frame_context->dcb;

	if (flags & FunctionImGui)
	{
		ImGui::SetAllocatorFunctions(allocMemAgc, freeMemAgc, nullptr);

		ImGui::CreateContext();
		ImGui_ImplProspero_Init();

		ImGui_ImplAgc_Init(load_fonts_cb);
	}

	flags |= StateRunning;

	auto sce_video_out_handle = sceKernelLoadStartModule("libSceVideoOut.sprx", 0, nullptr, 0, nullptr, nullptr);
	if (sce_video_out_handle < 0)
	{
		LOG_ERROR("failed to load sce video out library: 0x%08X\n", sce_video_out_handle);
		return false;
	}

	// Unlike Gnm, Agc submission and flip are separate calls (see render_context_agc.h)
	// so sceVideoOutSubmitFlip is the only hook needed to drive the overlay — there's
	// no flip-integrated submit call to observe or inject into.
	detour_manager.create("sceVideoOutSubmitFlip", "libSceVideoOut.sprx", "sceVideoOutSubmitFlip", sceVideoOutSubmitFlip_h, false);
	sceVideoOutSubmitFlip_d = *detour_manager.get("sceVideoOutSubmitFlip");
	sceVideoOutSubmitFlip_d.enable();

	detour_manager.create("sceVideoOutRegisterBuffers2", "libSceVideoOut.sprx", "sceVideoOutRegisterBuffers2", sceVideoOutRegisterBuffers2_h, false);
	sceVideoOutRegisterBuffers2_d = *detour_manager.get("sceVideoOutRegisterBuffers2");
	sceVideoOutRegisterBuffers2_d.enable();

	if (flags & UsePm4RenderTarget)
	{
		detour_manager.create("sceAgcDriverSubmitCommandBuffer", "libSceAgcDriver.sprx", "sceAgcDriverSubmitCommandBuffer", sceAgcDriverSubmitCommandBuffer_h, false);
		sceAgcDriverSubmitCommandBuffer_d = *detour_manager.get("sceAgcDriverSubmitCommandBuffer");
		sceAgcDriverSubmitCommandBuffer_d.enable();
	}

	return true;
}

void render_context_agc::release()
{
	if (!is_initialized())
		return;

	if (flags & StateDestroying)
		return;

	flags |= StateDestroying;

	release_hooks();

	if (flags & FunctionImGui)
	{
		LOG_INFO("destroying imgui context (agc)\n");

		ImGui_ImplAgc_Shutdown();
		ImGui_ImplProspero_Shutdown();
		ImGui::DestroyContext();
	}

	release_contexts();
	release_allocators();

	LOG_INFO("render context (agc) cleanup done!\n");
}

bool render_context_agc::begin_frame(int flip_index)
{
	if (!is_initialized() || (flags & StateDestroying))
		return false;

	if (flip_index < 0 || flip_index >= target_count)
		return false;

	dcb_ready = false;

	curr_frame_index = flip_index;
	curr_frame_context = frame_contexts[curr_frame_index];
	current_dcb = curr_frame_context->dcb;

	current_dcb->resetBuffer();

	// Rough equivalent of Gnmx's initializeDefaultHardwareState()/ ...ToDefaultContextState()
	// on native Agc — there's no single named call for it, see baselayer.h's
	// suspendPoint() docs, which describe this same flag combination as "equivalent to
	// resetQueue(ResetQueueOp::kAllAccessible)".
	current_dcb->resetQueue(sce::Agc::ResetQueueOp::kCxState | sce::Agc::ResetQueueOp::kShState | sce::Agc::ResetQueueOp::kUcState);

	// Don't render into a buffer still being scanned out — this is Agc's own
	// replacement for the GNM pattern of CPU-stalling on a completion label between
	// frames (see the "no stall()/context_label" note in render_context_agc.h); it's a
	// GPU-side wait inserted into this frame's own command stream, no CPU spin needed.
	if (video_out_handle)
		current_dcb->waitUntilSafeForRendering(video_out_handle, curr_frame_index);

	auto& target = scanout_buffers[curr_frame_index];

	// UsePm4RenderTarget's capture is a fallback, not a replacement: sceVideoOutRegisterBuffers2
	// (when it fires before this module attaches) gives an exact per-slot address, so prefer
	// it when available. When it isn't — the late-injection case this flag exists for — bind
	// the most recently scanned CxRenderTarget directly, register-for-register, straight from
	// the game's own PM4 stream. No RenderTargetSpec round-trip needed here: unlike the
	// registerBuffers2 path (which only knows width/height/format and has to reconstruct a
	// CxRenderTarget from scratch), the PM4 scan already recovered the game's actual register
	// values, tiling mode and all.
	if ((flags & UsePm4RenderTarget) && !target.captured && has_captured_render_target)
	{
		for (uint32_t i = 0; i < sizeof(captured_render_target) / sizeof(sce::Agc::CxRegister); i++)
			current_dcb->setCxRegisterDirect(((sce::Agc::CxRegister*)&captured_render_target)[i]);
	}
	else
	{
		if (!target.captured)
			return false;

		// CxRenderTarget is a plain Cx register block, same as CxViewport/CxRenderTargetMask
		// below — bound the same way (setCxRegisterDirect over each dword), not via a
		// dedicated "setRenderTargets" call.
		sce::Agc::CxRenderTarget cxTarget;
		sce::Agc::Core::RenderTargetSpec spec;
		spec.init();
		spec.m_width = target.width;
		spec.m_height = target.height;
		spec.m_format = { (sce::Agc::Core::TypedFormat)(target.pixel_format & 0xff), sce::Agc::Core::Swizzle::kRGBA_R4S4 };
		spec.m_tileMode = sce::Agc::CxRenderTarget::TileMode::kLinear;
		if (sce::Agc::Core::initialize(&cxTarget, &spec) == SCE_OK)
		{
			cxTarget.setDataAddress(target.data);
			if (target.metadata)
				cxTarget.setDccAddress(target.metadata);

			for (uint32_t i = 0; i < sizeof(cxTarget) / sizeof(sce::Agc::CxRegister); i++)
				current_dcb->setCxRegisterDirect(((sce::Agc::CxRegister*)&cxTarget)[i]);
		}
	}

	sce::Agc::CxRenderTargetMask rtMask;
	rtMask.init().setMask(0, 0xf);
	current_dcb->setCxRegisterDirect(*(sce::Agc::CxRegister*)&rtMask);

	uint32_t viewport_width = 0, viewport_height = 0;
	if (!get_display_size(viewport_width, viewport_height))
		return false;

	sce::Agc::CxScreenScissor scissor;
	scissor.init().setLeft(0).setTop(0).setRight(viewport_width).setBottom(viewport_height);
	current_dcb->setCxRegisterDirect(*(sce::Agc::CxRegister*)&scissor);

	sce::Agc::CxViewport viewport;
	sce::Agc::Core::setViewport(&viewport, viewport_width, viewport_height, 0, 0, -1.f, 1.f);
	current_dcb->setCxRegisterDirect(*(sce::Agc::CxRegister*)&viewport);

	return true;
}

void render_context_agc::update_frame()
{
	if (!is_initialized() || (flags & StateDestroying))
		return;

	if (flags & FunctionImGui)
	{
		ImGui_ImplProspero_NewFrame();
		ImGui_ImplAgc_NewFrame();
		ImGui::NewFrame();

		if (flags & FunctionRenderDebug)
		{
			auto last_frame_time = debug_ctx.last_frame_time;
			auto current_time = sceKernelGetProcessTime();
			float delta_time = (float)(current_time - last_frame_time);
			debug_ctx.last_frame_time = current_time;

			float frame_time = delta_time / 1000.0f;
			float fps = 1000.0f / frame_time;

			ImGui::Begin("Render Info (AGC)");
			ImGui::Text("Framerate: %.2f", ImGui::GetIO().Framerate);
			ImGui::Text("Frame Time: %.2f ms", frame_time);
			ImGui::Text("FPS: %.1f", fps);
			ImGui::Text("Frame Index: %d", curr_frame_index);

			ImGui::Separator();

			auto& target = scanout_buffers[curr_frame_index];
			if (target.captured)
			{
				ImGui::Text("Width: %dx%d", target.width, target.height);
				ImGui::Text("Pixel Format: 0x%016llX", (unsigned long long)target.pixel_format);
			}
			else
			{
				ImGui::TextDisabled("Width: <none registered yet>");
			}

			ImGui::End();
		}
	}
}

void render_context_agc::end_frame()
{
	if (!is_initialized() || (flags & StateDestroying))
		return;

	if (flags & FunctionImGui)
	{
		ImGui::Render();
		ImGui_ImplAgc_RenderDrawData(ImGui::GetDrawData(), current_dcb);
	}

	dcb_ready = true;

	auto result = sce::Agc::submitGraphics(sce::Agc::GraphicsQueue::kNormal, current_dcb->getSubmitPointer(), current_dcb->getSubmitSize());
	if (result != SCE_OK)
		LOG_ERROR("agc: submitGraphics failed: 0x%08X\n", result);
}

void render_context_agc::stall()
{
	// No CPU-side stall needed on Agc: waitUntilSafeForRendering() in begin_frame()
	// already inserts a GPU-side wait before this frame's context touches a buffer
	// still on screen, which is Agc's own replacement for the GNM label-poll pattern
	// (see the note in render_context_agc.h). Kept as a no-op for API parity with
	// render_context::stall().
}

bool render_context_agc::get_display_size(uint32_t& out_width, uint32_t& out_height)
{
	auto& target = scanout_buffers[curr_frame_index];
	if (target.captured)
	{
		out_width = target.width;
		out_height = target.height;
		return true;
	}

	// Same fallback as begin_frame(): no registerBuffers2 capture for this slot, so fall
	// back to whatever the PM4 scan most recently turned up.
	if ((flags & UsePm4RenderTarget) && has_captured_render_target)
	{
		sce::Agc::Core::RenderTargetSpec spec;
		if (sce::Agc::Core::translate(&spec, &captured_render_target) == SCE_OK)
		{
			out_width = spec.getWidth();
			out_height = spec.getHeight();
			return true;
		}
	}

	return false;
}

void render_context_agc::on_register_buffers(int32_t setIndex, int32_t bufferIndexStart, const SceVideoOutBuffers* buffers, int32_t bufferNum, const SceVideoOutBufferAttribute2* attribute, int32_t category)
{
	for (int32_t i = 0; i < bufferNum; i++)
	{
		uint32_t slot = (uint32_t)(bufferIndexStart + i);
		if (slot >= kMaxFrameContexts)
			continue;

		auto& target = scanout_buffers[slot];
		target.data = (void*)buffers[i].data;
		target.metadata = (void*)buffers[i].metadata;
		target.width = attribute->width;
		target.height = attribute->height;
		target.pixel_format = attribute->pixelFormat;
		target.captured = true;

		LOG_INFO("agc: registered scan-out buffer %u -> %ux%u @ 0x%p\n", slot, target.width, target.height, target.data);
	}
}

bool render_context_agc::create_contexts()
{
	constexpr uint32_t k_command_buffer_size = 4_MB;

	eop_event_queue.create("render context agc eop event queue");

	for (uint32_t i = 0; i < kMaxFrameContexts; i++)
	{
		auto frame = new frame_context_agc();

		frame->cb_storage = onion_memory_allocator->allocate(k_command_buffer_size, sce::Agc::Alignment::kCommandBuffer, "agc draw command buffer");
		if (!frame->cb_storage)
		{
			LOG_ERROR("failed to allocate agc command buffer\n");
			delete frame;
			return false;
		}

		// Native Agc::DrawCommandBuffer::init() only takes a buffer and an
		// out-of-memory callback — unlike Gnmx::LightweightGfxContext there's no
		// separate resource buffer to allocate (see the note on cb_storage in
		// render_context_agc.h).
		frame->dcb = new sce::Agc::DrawCommandBuffer();
		frame->dcb->init(frame->cb_storage, k_command_buffer_size, nullptr, nullptr);

		frame->target = &scanout_buffers[i];

		frame->context_label = reinterpret_cast<volatile uint64_t*>(garlic_memory_allocator->allocate(sizeof(uint64_t), 8, "agc context label"));
		*frame->context_label = label_free;

		frame_contexts[i] = frame;
	}

	return true;
}

void render_context_agc::release_hooks()
{
	detour_manager.clear();
}

void render_context_agc::release_contexts()
{
	for (auto& frame : frame_contexts)
	{
		if (frame)
		{
			garlic_memory_allocator->free((void*)frame->context_label);
			delete frame->dcb;

			delete frame;
			frame = nullptr;
		}
	}

	curr_frame_context = nullptr;
	current_dcb = nullptr;
}
