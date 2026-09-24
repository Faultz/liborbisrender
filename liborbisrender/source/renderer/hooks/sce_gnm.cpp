#include "../render_context.h"
#include "../pm4/pm4_render_target.h"

#include <video_out.h>

bool render_context::all_render_target_slots_captured()
{
	for (int i = 0; i < target_count && i < static_cast<int>(kMaxFrameContexts); i++)
	{
		if (!render_target_slot_captured[i])
			return false;
	}

	return true;
}

void render_context::observe_submit(void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, uint32_t count)
{
	pm4::scan_result result;
	if (!pm4::find_render_targets(dcbGpuAddrs, dcbSizesInBytes, count, result))
		return;

	// Slot 0 at the submit's last draw is the closest thing to "what the game was
	// drawing into most recently"; fall back to the largest target if this submit never
	// drew through slot 0.
	pending_render_target     = result.has_last ? result.last : result.largest;
	has_pending_render_target = true;
}

void render_context::capture_flip_render_target(void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, uint32_t count, uint32_t displayBufferIndex)
{
	if (displayBufferIndex >= kMaxFrameContexts || render_target_slot_captured[displayBufferIndex])
		return;

	sce::Gnm::RenderTarget target;
	bool                   have_target = false;

	// The flip command buffer carries the frame's last pass in some games and nothing
	// but the flip itself in others; when it comes up empty, use whatever the plain
	// submits leading up to this flip turned up.
	pm4::scan_result result;
	if (pm4::find_render_targets(dcbGpuAddrs, dcbSizesInBytes, count, result))
	{
		target      = result.has_last ? result.last : result.largest;
		have_target = true;
	}
	else if (has_pending_render_target)
	{
		target      = pending_render_target;
		have_target = true;
	}

	if (!have_target)
		return;

	captured_render_target     = target;
	has_captured_render_target = true;

	render_targets[displayBufferIndex]              = target;
	render_target_slot_captured[displayBufferIndex] = true;

	// Each display buffer index should end up with a distinct base address; if two
	// slots report the same one, the target being picked isn't the buffer being flipped.
	LOG_INFO("pm4: display buffer %u -> %ux%u @ 0x%p\n", displayBufferIndex, target.getWidth(), target.getHeight(), target.getBaseAddress());

	// Consumed - the next flip wants a capture from the frame that follows this one.
	has_pending_render_target = false;
}

// Plain submits carry the game's actual rendering. These hooks observe only: they never
// drive the overlay and never touch the submit itself.
int render_context::sceGnmSubmitCommandBuffers_h(uint32_t count, void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, void* ccbGpuAddrs[], uint32_t* ccbSizesInBytes)
{
	if ((flags & UsePm4RenderTarget) && (flags & StateDestroying) == 0 && !all_render_target_slots_captured())
		observe_submit(dcbGpuAddrs, dcbSizesInBytes, count);

	return sceGnmSubmitCommandBuffers_d.invoke<int>(count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes);
}

int render_context::sceGnmSubmitCommandBuffersForWorkload_h(uint64_t workload, uint32_t count, void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, void* ccbGpuAddrs[], uint32_t* ccbSizesInBytes)
{
	if ((flags & UsePm4RenderTarget) && (flags & StateDestroying) == 0 && !all_render_target_slots_captured())
		observe_submit(dcbGpuAddrs, dcbSizesInBytes, count);

	return sceGnmSubmitCommandBuffersForWorkload_d.invoke<int>(workload, count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes);
}

int render_context::sceGnmSubmitAndFlipCommandBuffers_h(uint32_t count, void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, void* ccbGpuAddrs[], uint32_t* ccbSizesInBytes, uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg)
{
	if (flags & UsePm4RenderTarget)
	{
		// No manual sigscan/resolve needed for the handle — the game hands it to us.
		video_out_handle = videoOutHandle;

		// Capture the game's own render target straight from its PM4 stream, before we
		// might append our overlay DCB below — but only once per displayBufferIndex
		// slot. The buffer/format/size for a given slot don't change frame to frame, so
		// there's no reason to keep walking the DCB for it once we already have it.
		capture_flip_render_target(dcbGpuAddrs, dcbSizesInBytes, count, displayBufferIndex);
	}

	if (flags & UnlockFps)
		sceVideoOutSetFlipRate(video_out_handle, 0);

	if (flags & FlipModeVSync)
		flipMode = SCE_VIDEO_OUT_FLIP_MODE_VSYNC;

	// Only the flip path that owns the overlay drives the user callback. A game that
	// also calls one of the other two flip entry points would otherwise re-enter ImGui
	// mid-frame; see flip_path in render_context.h.
	if (!claim_flip_path(flip_path::gnm))
		return sceGnmSubmitAndFlipCommandBuffer_d.invoke<int>(count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes, videoOutHandle, displayBufferIndex, flipMode, flipArg);

	if ((flags & InjectDCB) && (flags & StateDestroying) == 0 && user_callback)
	{
		// Record our overlay into our DCB — end_frame will NOT submit it separately
		user_callback(displayBufferIndex);

		// Only inject if end_frame() fully completed (dcb_frame_ready guards against
		// stale DCBs from the previous frame when user_callback returns early during cleanup)
		if (!dcb_frame_ready)
		{
			return sceGnmSubmitAndFlipCommandBuffer_d.invoke<int>(count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes, videoOutHandle, displayBufferIndex, flipMode, flipArg);
		}

		// Consume the flag — one DCB per inject
		dcb_frame_ready = false;

		// Grab the recorded DCB pointer and size (same calc as dump())
		void*    our_dcb  = (void*)current_lw_context->m_dcb.m_beginptr;
		uint32_t our_size = (uint32_t)((uintptr_t)current_lw_context->m_dcb.m_cmdptr -
		                               (uintptr_t)current_lw_context->m_dcb.m_beginptr);

		constexpr uint32_t kMaxDCBs = 16;
		void*    new_dcbs     [kMaxDCBs] = {};
		uint32_t new_dcb_sizes[kMaxDCBs] = {};
		void*    new_ccbs     [kMaxDCBs] = {};
		uint32_t new_ccb_sizes[kMaxDCBs] = {};

		memcpy(new_dcbs,      dcbGpuAddrs,    count * sizeof(void*));
		memcpy(new_dcb_sizes, dcbSizesInBytes, count * sizeof(uint32_t));
		if (ccbGpuAddrs)    memcpy(new_ccbs,      ccbGpuAddrs,    count * sizeof(void*));
		if (ccbSizesInBytes) memcpy(new_ccb_sizes, ccbSizesInBytes, count * sizeof(uint32_t));

		new_dcbs     [count] = our_dcb;
		new_dcb_sizes[count] = our_size;
		// new_ccbs[count] / new_ccb_sizes[count] stay nullptr/0

		auto res = sceGnmSubmitAndFlipCommandBuffer_d.invoke<int>(
			count + 1, new_dcbs, new_dcb_sizes, new_ccbs, new_ccb_sizes,
			videoOutHandle, displayBufferIndex, flipMode, flipArg);

		if (render_context::dump_dcb)
			dump();

		stall();
		return res;
	}

	auto should_render_after_flip = flags & RenderBeforeFlip;
	if (should_render_after_flip && (flags & StateDestroying) == 0)
	{
		if (user_callback)
			user_callback(displayBufferIndex);
	}

	auto res = sceGnmSubmitAndFlipCommandBuffer_d.invoke<int>(count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes, videoOutHandle, displayBufferIndex, flipMode, flipArg);

	if (!should_render_after_flip && (flags & StateDestroying) == 0)
	{
		if (user_callback)
			user_callback(displayBufferIndex);
	}

	if (render_context::dump_dcb)
		dump();

	stall();
	return res;
}

int render_context::sceGnmSubmitAndFlipCommandBuffersForWorkload_h(int workloadId, uint32_t count, void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, void* ccbGpuAddrs[], uint32_t* ccbSizesInBytes, uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg)
{
	if (flags & UsePm4RenderTarget)
	{
		video_out_handle = videoOutHandle;

		capture_flip_render_target(dcbGpuAddrs, dcbSizesInBytes, count, displayBufferIndex);
	}

	if (flags & UnlockFps)
		sceVideoOutSetFlipRate(video_out_handle, 0);

	if (flags & FlipModeVSync)
		flipMode = SCE_VIDEO_OUT_FLIP_MODE_VSYNC;

	// Only the flip path that owns the overlay drives the user callback. A game that
	// also calls one of the other two flip entry points would otherwise re-enter ImGui
	// mid-frame; see flip_path in render_context.h.
	if (!claim_flip_path(flip_path::gnm_workload))
		return sceGnmSubmitAndFlipCommandBufferForWorkload_d.invoke<int>(workloadId, count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes, videoOutHandle, displayBufferIndex, flipMode, flipArg);

	if ((flags & InjectDCB) && (flags & StateDestroying) == 0 && user_callback)
	{
		user_callback(displayBufferIndex);

		if (!dcb_frame_ready)
		{
			return sceGnmSubmitAndFlipCommandBufferForWorkload_d.invoke<int>(workloadId, count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes, videoOutHandle, displayBufferIndex, flipMode, flipArg);
		}

		dcb_frame_ready = false;

		void*    our_dcb  = (void*)current_lw_context->m_dcb.m_beginptr;
		uint32_t our_size = (uint32_t)((uintptr_t)current_lw_context->m_dcb.m_cmdptr -
		                               (uintptr_t)current_lw_context->m_dcb.m_beginptr);

		constexpr uint32_t kMaxDCBs = 16;
		void*    new_dcbs     [kMaxDCBs] = {};
		uint32_t new_dcb_sizes[kMaxDCBs] = {};
		void*    new_ccbs     [kMaxDCBs] = {};
		uint32_t new_ccb_sizes[kMaxDCBs] = {};

		memcpy(new_dcbs,      dcbGpuAddrs,    count * sizeof(void*));
		memcpy(new_dcb_sizes, dcbSizesInBytes, count * sizeof(uint32_t));
		if (ccbGpuAddrs)     memcpy(new_ccbs,      ccbGpuAddrs,    count * sizeof(void*));
		if (ccbSizesInBytes) memcpy(new_ccb_sizes, ccbSizesInBytes, count * sizeof(uint32_t));

		new_dcbs     [count] = our_dcb;
		new_dcb_sizes[count] = our_size;

		auto res = sceGnmSubmitAndFlipCommandBufferForWorkload_d.invoke<int>(
			workloadId, count + 1, new_dcbs, new_dcb_sizes, new_ccbs, new_ccb_sizes,
			videoOutHandle, displayBufferIndex, flipMode, flipArg);

		if (render_context::dump_dcb)
			dump();

		stall();
		return res;
	}

	auto should_render_after_flip = flags & RenderBeforeFlip;
	if (should_render_after_flip && (flags & StateDestroying) == 0)
	{
		if (user_callback)
			user_callback(displayBufferIndex);
	}

	auto res = sceGnmSubmitAndFlipCommandBufferForWorkload_d.invoke<int>(workloadId, count, dcbGpuAddrs, dcbSizesInBytes, ccbGpuAddrs, ccbSizesInBytes, videoOutHandle, displayBufferIndex, flipMode, flipArg);

	if (!should_render_after_flip && (flags & StateDestroying) == 0)
	{
		if (user_callback)
			user_callback(displayBufferIndex);
	}

	if (render_context::dump_dcb)
		dump();

	stall();
	return res;
}