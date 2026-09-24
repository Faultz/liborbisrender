#pragma once

#include <agc.h>
#include <pad.h>

#include "../imgui.h"
#include "../imgui_internal.h"

#include "../shaders/imgui_srt_common.h"

#include "../../render_context_agc.h"

class render_context_agc;

// Mirrors ImGui_ImplOrbis_Osk from imgui_impl_orbis.h — same on-screen-keyboard state
// machine, just decoupled from the GNM-specific render context type.
enum ImGui_Prospero_Osk_State
{
	AGC_OSK_IDLE = 0,
	AGC_OSK_OPENED = 1,
	AGC_OSK_ENTERED = 2,
	AGC_OSK_CLOSED = 3,
	AGC_OSK_CANCELLED = 4
};

struct ImGui_ImplProspero_Osk
{
	ImGui_Prospero_Osk_State State;
	bool WantTextInput;
	wchar_t Text[1024];
};

// AGC shaders are linked in directly, but — unlike what the earlier version of this
// comment assumed — the [CxxSymbol("Shader::name")] attribute (see shaders/imgui_vv.pssl
// / imgui_p.pssl) does not produce a ready-to-use `const sce::Agc::Shader` object
// symbol. It produces three raw ELF section symbols instead: `name_header`,
// `name_text`, `name_metadata` (confirmed via nm against the compiled .ags.o — they
// mangle to Shader::name_header/_text/_metadata). Turning those into a usable
// `Agc::Shader*` still needs a runtime step, sce::Agc::createShader(), same as GNM's
// backend needs sce::Gnmx::parseShader() for its .sb blobs — just under a different
// name. This mirrors the DEFINE_SHADER/CREATE_SHADER macros from the Prospero SDK
// sample (sampleutil/graphics/platform_agc/shader_ags.h) without pulling in the rest of
// sampleutil: imgui_impl_agc.cpp defines the ::Shader::imgui_agc_vv/_p pointers and
// calls createShader() on them once, in ImGui_ImplAgc_CreateDeviceObjects().
namespace Shader
{
	extern char imgui_agc_vv_header[];
	extern const char imgui_agc_vv_text[];
	extern const char imgui_agc_vv_metadata[];
	extern sce::Agc::Shader* imgui_agc_vv;

	extern char imgui_agc_p_header[];
	extern const char imgui_agc_p_text[];
	extern const char imgui_agc_p_metadata[];
	extern sce::Agc::Shader* imgui_agc_p;
}

struct ImGui_ImplProspero_Data
{
	bool                                             HasGamepad;
	bool                                             WantUpdateHasGamepad;
	bool                                              HasTouchpadControl;
	bool                                              HasMouseControl;
	render_context_agc*                               renderContext;
	liborbisutil::memory::direct_memory_allocator*    garlic_allocator;
	liborbisutil::memory::direct_memory_allocator*    onion_allocator;
	ScePadData                                        m_sce_pad;
	Frame::ImguiSrtData                               userData;
	ImGui_ImplProspero_Osk                            osk;

	ImGui_ImplProspero_Data() { memset(this, 0, sizeof(*this)); }
};

inline sce::Agc::Core::Texture m_agc_font_texture;
inline sce::Agc::SizeAlign     m_agc_font_texture_size_align;

inline uint64_t g_agc_time = 0;

ImGui_ImplProspero_Data* ImGui_ImplProspero_GetBackendData();

IMGUI_IMPL_API bool ImGui_ImplProspero_Init();
IMGUI_IMPL_API void ImGui_ImplProspero_Shutdown();
IMGUI_IMPL_API void ImGui_ImplProspero_NewFrame();
IMGUI_IMPL_API bool ImGui_ImplProspero_HandleEvent();
