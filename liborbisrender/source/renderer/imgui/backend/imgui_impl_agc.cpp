#include "imgui_impl_agc.h"

#include "../../utils/shaders_agc.h"

// Definitions for the extern sce::Agc::Shader* pointers declared in
// imgui_impl_prospero.h — mirrors DEFINE_SHADER's `sce::Agc::Shader *name = nullptr;`
// line (sampleutil/graphics/platform_agc/shader_ags.h). Must be defined exactly once;
// this is that one place. The _header/_text/_metadata symbols themselves aren't
// defined anywhere in source — they're the raw ELF sections the Prospero shader
// compiler emits for imgui_vv.pssl/imgui_p.pssl (see the WavePsslc Embed=true items in
// liborbisrender.vcxproj), just declared extern here so C++ can name them.
namespace Shader
{
	sce::Agc::Shader* imgui_agc_vv = nullptr;
	sce::Agc::Shader* imgui_agc_p = nullptr;
}

namespace
{
	// Cx state block for the overlay draw — same fields as the sample's CxState.
	struct ImGuiCxState
	{
		static const sce::Agc::RegisterType m_type = sce::Agc::RegisterType::kCx;

		sce::Agc::CxViewport            m_vport;
		sce::Agc::CxRenderTargetMask    m_rtMask;
		sce::Agc::CxPrimitiveSetup      m_cull;
		sce::Agc::CxDepthStencilControl m_dsc;
		sce::Agc::CxBlendControl        m_bc;
	};

	// Default-constructed (empty) here rather than built with ::Shader::imgui_agc_vv/_p
	// directly: those are nullptr until sce::Agc::createShader() actually runs, which
	// happens later in ImGui_ImplAgc_CreateDeviceObjects() — not at this static-init
	// point — so constructing with them now would freeze in null pointers forever.
	// Reassigned once the real shaders exist; see ImGui_ImplAgc_CreateDeviceObjects().
	// bind() does the interpolant-mapping/register-upload boilerplate that used to be
	// inlined here.
	shader_program_agc imgui_shader_program;
}

bool ImGui_ImplAgc_Init(std::function<void(ImGuiIO& io)> loadFontsCb)
{
	ImGui_ImplAgc_CreateDeviceObjects();
	ImGui_ImplAgc_CreateFontsTexture(loadFontsCb);

	return true;
}

void ImGui_ImplAgc_Shutdown()
{
	ImGui_ImplAgc_DestroyDeviceObjects();
}

void ImGui_ImplAgc_NewFrame()
{
}

void ImGui_ImplAgc_SetupRenderState(sce::Agc::DrawCommandBuffer* dcb, ImDrawData* draw_data)
{
	dcb->contextStateOp(sce::Agc::ContextStateOperation::kPushState);

	ImGuiCxState cxState;

	ImGuiIO& io = ImGui::GetIO();
	sce::Agc::Core::setViewport(&cxState.m_vport, io.DisplaySize.x, io.DisplaySize.y, 0, 0, -1.f, 1.f);

	cxState.m_rtMask.init().setMask(0, 0xf);

	cxState.m_cull.init()
		.setCullFace(sce::Agc::CxPrimitiveSetup::CullFace::kNone)
		.setFrontFace(sce::Agc::CxPrimitiveSetup::FrontFace::kCw)
		.setFrontPolygonMode(sce::Agc::CxPrimitiveSetup::FrontPolygonMode::kFill)
		.setBackPolygonMode(sce::Agc::CxPrimitiveSetup::BackPolygonMode::kFill);

	cxState.m_dsc.init()
		.setDepthFunction(sce::Agc::CxDepthStencilControl::DepthFunction::kAlways);

	cxState.m_bc.init()
		.setBlend(sce::Agc::CxBlendControl::Blend::kEnable)
		.setAlphaBlendFunc(sce::Agc::CxBlendControl::AlphaBlendFunc::kAdd)
		.setAlphaDestMultiplier(sce::Agc::CxBlendControl::AlphaDestMultiplier::kOneMinusSrcAlpha)
		.setAlphaSourceMultiplier(sce::Agc::CxBlendControl::AlphaSourceMultiplier::kOne)
		.setColorBlendFunc(sce::Agc::CxBlendControl::ColorBlendFunc::kAdd)
		.setColorDestMultiplier(sce::Agc::CxBlendControl::ColorDestMultiplier::kOneMinusSrcAlpha)
		.setColorSourceMultiplier(sce::Agc::CxBlendControl::ColorSourceMultiplier::kSrcAlpha);

	agc_shader::set_cx_registers(dcb, cxState);

	dcb->setNumInstances(1);
	dcb->setIndexSize(sizeof(ImDrawIdx) == 2 ? sce::Agc::IndexSize::k16 : sce::Agc::IndexSize::k32);

	imgui_shader_program.bind(dcb);
}

void ImGui_ImplAgc_RenderDrawData(ImDrawData* draw_data, sce::Agc::DrawCommandBuffer* dcb)
{
	ImGui_ImplProspero_Data* bd = ImGui_ImplProspero_GetBackendData();
	IM_ASSERT(bd != NULL && "Did you call ImGui_ImplProspero_Init()?");

	if (draw_data->TotalIdxCount == 0 || draw_data->TotalVtxCount == 0)
		return;

	ImGuiIO& io = ImGui::GetIO();
	draw_data->ScaleClipRects(io.DisplayFramebufferScale);

	static int target = 0;

	auto& vertex_buffer = m_agc_vtx_buffer[target];
	auto& index_buffer = m_agc_idx_buffer[target];

	auto allocator = bd->garlic_allocator;

	if (vertex_buffer.m_size < draw_data->TotalVtxCount * sizeof(ImDrawVert))
	{
		if (vertex_buffer.m_vb != nullptr)
			allocator->free(vertex_buffer.m_vb);

		vertex_buffer.m_size = (draw_data->TotalVtxCount + 5000) * sizeof(ImDrawVert);
		vertex_buffer.m_vb = (ImDrawVert*)allocator->allocate(vertex_buffer.m_size, 4, liborbisutil::string::format("Agc Vertex Buffer %i", target));
	}
	if (index_buffer.m_size < draw_data->TotalIdxCount * sizeof(ImDrawIdx))
	{
		if (index_buffer.m_ib != nullptr)
			allocator->free(index_buffer.m_ib);

		index_buffer.m_size = (draw_data->TotalIdxCount + 10000) * sizeof(ImDrawIdx);
		index_buffer.m_ib = (ImDrawIdx*)allocator->allocate(index_buffer.m_size, 4, liborbisutil::string::format("Agc Index Buffer %i", target));
	}

	ImDrawVert* vtx_dst = vertex_buffer.m_vb;
	ImDrawIdx* idx_dst = index_buffer.m_ib;
	for (int n = 0; n < draw_data->CmdListsCount; n++)
	{
		const ImDrawList* cmd_list = draw_data->CmdLists[n];
		memcpy(vtx_dst, cmd_list->VtxBuffer.Data, cmd_list->VtxBuffer.Size * sizeof(ImDrawVert));
		memcpy(idx_dst, cmd_list->IdxBuffer.Data, cmd_list->IdxBuffer.Size * sizeof(ImDrawIdx));
		vtx_dst += cmd_list->VtxBuffer.Size;
		idx_dst += cmd_list->IdxBuffer.Size;
	}

	Frame::ImguiSrtData& userData = bd->userData;

	// Setup orthographic projection matrix and vertex SRT buffer for this frame.
	userData.m_frameData = (Frame::PerFrameData*)dcb->allocateTopDown(sizeof(Frame::PerFrameData), 16);
	{
		float L = draw_data->DisplayPos.x;
		float R = draw_data->DisplayPos.x + draw_data->DisplaySize.x;
		float T = draw_data->DisplayPos.y;
		float B = draw_data->DisplayPos.y + draw_data->DisplaySize.y;
		float mvp[4][4] =
		{
			{ 2.0f / (R - L),		0.0f,				0.0f,       0.0f },
			{ 0.0f,					2.0f / (T - B),     0.0f,       0.0f },
			{ 0.0f,					0.0f,				0.5f,       0.0f },
			{ (R + L) / (L - R),	(T + B) / (B - T),	0.5f,       1.0f },
		};
		memcpy(&userData.m_frameData->m_mvp, mvp, sizeof(mvp));
		userData.m_frameData->m_hdr = 0;

		sce::Agc::Core::initialize(&userData.m_frameData->m_vertex, &sce::Agc::Core::BufferSpec().initAsRegularBuffer(vertex_buffer.m_vb, sizeof(ImDrawVert), draw_data->TotalVtxCount));
	}

	dcb->pushMarker("ImGui Render (AGC)");

	ImGui_ImplAgc_SetupRenderState(dcb, draw_data);

	int vtx_offset = 0;
	int idx_offset = 0;
	ImVec2 pos = draw_data->DisplayPos;
	for (int n = 0; n < draw_data->CmdListsCount; n++)
	{
		const ImDrawList* cmd_list = draw_data->CmdLists[n];

		for (int cmd_i = 0; cmd_i < cmd_list->CmdBuffer.Size; cmd_i++)
		{
			const ImDrawCmd* pcmd = &cmd_list->CmdBuffer[cmd_i];
			if (pcmd->UserCallback)
			{
				if (pcmd->UserCallback == ImDrawCallback_ResetRenderState)
					ImGui_ImplAgc_SetupRenderState(dcb, draw_data);
				else
					pcmd->UserCallback(cmd_list, pcmd);
				continue;
			}

			sce::Agc::CxScreenScissor scissor;
			scissor.init()
				.setLeft((int32_t)(pcmd->ClipRect.x - pos.x))
				.setTop((int32_t)(pcmd->ClipRect.y - pos.y))
				.setRight((int32_t)(pcmd->ClipRect.z - pos.x))
				.setBottom((int32_t)(pcmd->ClipRect.w - pos.y));
			agc_shader::set_cx_registers(dcb, scissor);

			userData.m_drawData = (Frame::PerDrawData*)dcb->allocateTopDown(sizeof(Frame::PerDrawData), 16);
			userData.m_drawData->m_texture = *((sce::Agc::Core::Texture*)pcmd->TexRef._TexID);
			userData.m_drawData->m_vtxOffset = vtx_offset;

			imgui_shader_program.bind_srt_data(dcb, &userData);

			dcb->drawIndex(pcmd->ElemCount, index_buffer.m_ib + idx_offset + pcmd->IdxOffset, ::Shader::imgui_agc_vv->m_specials->m_drawModifier);
		}
		idx_offset += cmd_list->IdxBuffer.Size;
		vtx_offset += cmd_list->VtxBuffer.Size;
	}

	dcb->popMarker();
	dcb->contextStateOp(sce::Agc::ContextStateOperation::kPopState);

	target = (target + 1) % render_context_agc::get_target_count();
}

bool ImGui_ImplAgc_CreateFontsTexture(std::function<void(ImGuiIO& io)> loadFontsCb)
{
	ImGui_ImplProspero_Data* bd = ImGui_ImplProspero_GetBackendData();
	IM_ASSERT(bd != NULL && "Did you call ImGui_ImplProspero_Init()?");

	auto allocator = bd->garlic_allocator;

	ImGuiIO& io = ImGui::GetIO();
	unsigned char* pixels;
	int width, height;

	if (loadFontsCb)
		loadFontsCb(io);
	else
	{
		bool fontsLoaded = false;
		for (auto& file : liborbisutil::directory_iterator("/data/ImGui Fonts/"))
		{
			io.Fonts->AddFontFromFileTTF(file.data(), 15.0f);
			fontsLoaded = true;
		}

		if (!fontsLoaded)
			io.Fonts->AddFontDefault();
	}

	io.FontDefault = io.Fonts->Fonts[0];
	io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

	sce::Agc::Core::TextureSpec spec;
	spec.init();
	spec.m_type = sce::Agc::Core::Texture::Type::k2d;
	spec.m_width = width;
	spec.m_height = height;
	spec.m_format = { sce::Agc::Core::TypedFormat::k8_8_8_8Srgb, sce::Agc::Core::Swizzle::kRGBA_R4S4 };
	spec.m_tileMode = sce::Agc::Core::Texture::TileMode::kLinear;

	m_agc_font_texture_size_align = sce::Agc::Core::getSize(&spec);

	void* buffer = allocator->allocate(m_agc_font_texture_size_align.m_size, m_agc_font_texture_size_align.m_align, "ImGui Font Texture (AGC)");
	if (!buffer)
		return false;

	spec.m_dataAddress = buffer;
	if (sce::Agc::Core::initialize(&m_agc_font_texture, &spec) != SCE_OK)
		return false;

	// Tile the untiled RGBA32 atlas into the allocated surface — see tileSurface() in
	// the Prospero SDK sample (sampleutil/graphics/platform_agc/context_agc.cpp).
	{
		sce::AgcGpuAddress::SurfaceDescription desc;
		if (sce::Agc::Core::translate(&desc, &spec) != SCE_OK)
			return false;

		sce::AgcGpuAddress::SurfaceSummary summary;
		if (sce::AgcGpuAddress::computeSurfaceSummary(&summary, &desc) != SCE_OK)
			return false;

		sce::Agc::Core::ElementDimensions elemDim;
		if (sce::Agc::Core::translate(&elemDim, spec.m_format.m_format) != SCE_OK)
			return false;

		uint32_t totalBitsPerElement = (UINT32_C(1) << elemDim.m_bytesPerElementLog2) << 3;
		uint32_t texelsPerElement = elemDim.m_texelsPerElementWide * elemDim.m_texelsPerElementTall;

		if (sce::AgcGpuAddress::tileSurface(buffer, m_agc_font_texture_size_align.m_size, pixels,
			width * height * (totalBitsPerElement / texelsPerElement) / 8,
			&summary, 0, 0) != SCE_OK)
			return false;
	}

	io.Fonts->TexID = (void*)&m_agc_font_texture;
	return true;
}

void ImGui_ImplAgc_DestroyDeviceObjects()
{
	ImGui_ImplProspero_Data* bd = ImGui_ImplProspero_GetBackendData();
	IM_ASSERT(bd != NULL && "Did you call ImGui_ImplProspero_Init()?");
	auto allocator = bd->garlic_allocator;
	if (m_agc_font_texture.getDataAddress())
	{
		allocator->free((void*)m_agc_font_texture.getDataAddress());
		m_agc_font_texture.setDataAddress(nullptr);
	}
}

void ImGui_ImplAgc_InvalidateDeviceObjects()
{
}

bool ImGui_ImplAgc_CreateDeviceObjects()
{
	// AGC shaders are linked in directly, but still need one runtime step —
	// sce::Agc::createShader() turns the compiled header+text ELF sections into a
	// usable sce::Agc::Shader* — mirroring CREATE_SHADER from the Prospero SDK sample
	// (sampleutil/graphics/platform_agc/shader_ags.h). See the note in
	// imgui_impl_prospero.h for why this isn't a no-op the way the comment here used to
	// claim.
	if (Shader::imgui_agc_vv == nullptr)
	{
		if (sce::Agc::createShader(&Shader::imgui_agc_vv, Shader::imgui_agc_vv_header, Shader::imgui_agc_vv_text) != SCE_OK)
			return false;
	}

	if (Shader::imgui_agc_p == nullptr)
	{
		if (sce::Agc::createShader(&Shader::imgui_agc_p, Shader::imgui_agc_p_header, Shader::imgui_agc_p_text) != SCE_OK)
			return false;
	}

	imgui_shader_program = shader_program_agc("imgui_agc", Shader::imgui_agc_vv, Shader::imgui_agc_p);

	return true;
}
