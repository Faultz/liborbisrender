#pragma once

#include "../imconfig.h"
#include "../imgui.h"

#include "imgui_impl_prospero.h"

#include <array>

// Mirrors combined_vertex_buffer/combined_index_buffer from imgui_impl_gnm.h — a
// growable buffer per frame-in-flight, kept alive across frames instead of being
// carved out of the command buffer every draw.
struct agc_combined_vertex_buffer
{
	ImDrawVert* m_vb = nullptr;
	uint32_t    m_size = 0;
};

struct agc_combined_index_buffer
{
	ImDrawIdx* m_ib = nullptr;
	uint32_t   m_size = 0;
};

inline std::array<agc_combined_vertex_buffer, 3> m_agc_vtx_buffer;
inline std::array<agc_combined_index_buffer, 3>  m_agc_idx_buffer;

IMGUI_API bool ImGui_ImplAgc_Init(std::function<void(ImGuiIO& io)> loadFontsCb = nullptr);
IMGUI_API void ImGui_ImplAgc_Shutdown();
IMGUI_API void ImGui_ImplAgc_NewFrame();
IMGUI_API void ImGui_ImplAgc_SetupRenderState(sce::Agc::DrawCommandBuffer* dcb, ImDrawData* draw_data);
IMGUI_API void ImGui_ImplAgc_RenderDrawData(ImDrawData* draw_data, sce::Agc::DrawCommandBuffer* dcb);

IMGUI_API bool ImGui_ImplAgc_CreateFontsTexture(std::function<void(ImGuiIO& io)> loadFontsCb = nullptr);

// Use if you want to reset your rendering device without losing ImGui state.
IMGUI_API void ImGui_ImplAgc_DestroyDeviceObjects();
IMGUI_API void ImGui_ImplAgc_InvalidateDeviceObjects();
IMGUI_API bool ImGui_ImplAgc_CreateDeviceObjects();
