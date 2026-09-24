#include "imgui_impl_prospero.h"

#include <ime_dialog.h>

// See the matching comment in imgui_impl_orbis.cpp — caching a size here would break
// once render_context_agc reports a slot whose scan-out buffer hasn't registered yet.
static uint32_t g_agc_display_width = 0;
static uint32_t g_agc_display_height = 0;

ImGui_ImplProspero_Data* ImGui_ImplProspero_GetBackendData()
{
	return ImGui::GetCurrentContext() ? (ImGui_ImplProspero_Data*)ImGui::GetIO().BackendPlatformUserData : NULL;
}

bool ImGui_ImplProspero_Init()
{
	ImGuiIO& io = ImGui::GetIO();
	IM_ASSERT(io.BackendPlatformUserData == NULL && "Already initialized a platform backend!");

	ImGui_ImplProspero_Data* bd = IM_NEW(ImGui_ImplProspero_Data)();
	io.BackendPlatformUserData = (void*)bd;
	io.BackendPlatformName = "imgui_impl_prospero";
	io.BackendRendererName = "imgui_impl_agc";
	io.ConfigFlags |= (ImGuiConfigFlags_NavEnableGamepad);
	io.BackendFlags |= ImGuiBackendFlags_HasGamepad;

	bd->renderContext = nullptr;
	bd->garlic_allocator = render_context_agc::get_garlic_allocator();
	bd->onion_allocator = render_context_agc::get_onion_allocator();

	bd->WantUpdateHasGamepad = true;
	bd->HasMouseControl = false;
	bd->HasTouchpadControl = false;

	return true;
}

void ImGui_ImplProspero_Shutdown()
{
	ImGui_ImplProspero_Data* bd = ImGui_ImplProspero_GetBackendData();
	IM_ASSERT(bd != NULL && "No platform backend to shutdown, or already shutdown?");
	ImGuiIO& io = ImGui::GetIO();

	io.BackendPlatformName = NULL;
	io.BackendPlatformUserData = NULL;

	IM_DELETE(bd);
}

// Gamepad navigation mapping — mirrors ImGui_ImplOrbis_UpdateGamepads(). ScePad's
// button/data layout is unchanged between Gnm and Agc titles (same libScePad API), so
// this is a straight copy rather than a port.
static void ImGui_ImplProspero_UpdateGamepads()
{
	ImGuiIO& io = ImGui::GetIO();
	ImGui_ImplProspero_Data* bd = ImGui_ImplProspero_GetBackendData();
	if ((io.ConfigFlags & ImGuiConfigFlags_NavEnableGamepad) == 0)
		return;

	if (bd->WantUpdateHasGamepad)
	{
		bd->HasGamepad = true;
		bd->WantUpdateHasGamepad = false;
	}

	io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
	io.BackendFlags |= ImGuiBackendFlags_HasGamepad;

	ScePadData data = bd->m_sce_pad;

	float leftStickX = liborbisutil::pad::get_left_stick_x(), leftStickY = liborbisutil::pad::get_left_stick_y();
	float rightStickX = liborbisutil::pad::get_right_stick_x(), rightStickY = liborbisutil::pad::get_right_stick_y();

	io.AddKeyEvent(ImGuiKey_GamepadStart, data.buttons & SCE_PAD_BUTTON_START);
	io.AddKeyEvent(ImGuiKey_GamepadBack, data.buttons & SCE_PAD_BUTTON_TOUCH_PAD);
	io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, data.buttons & SCE_PAD_BUTTON_SQUARE);
	io.AddKeyEvent(ImGuiKey_GamepadFaceRight, data.buttons & SCE_PAD_BUTTON_CIRCLE);
	io.AddKeyEvent(ImGuiKey_GamepadFaceUp, data.buttons & SCE_PAD_BUTTON_TRIANGLE);
	io.AddKeyEvent(ImGuiKey_GamepadFaceDown, data.buttons & SCE_PAD_BUTTON_CROSS);
	io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, data.buttons & SCE_PAD_BUTTON_LEFT);
	io.AddKeyEvent(ImGuiKey_GamepadDpadRight, data.buttons & SCE_PAD_BUTTON_RIGHT);
	io.AddKeyEvent(ImGuiKey_GamepadDpadUp, data.buttons & SCE_PAD_BUTTON_UP);
	io.AddKeyEvent(ImGuiKey_GamepadDpadDown, data.buttons & SCE_PAD_BUTTON_DOWN);
	io.AddKeyEvent(ImGuiKey_GamepadL1, data.buttons & SCE_PAD_BUTTON_L1);
	io.AddKeyEvent(ImGuiKey_GamepadR1, data.buttons & SCE_PAD_BUTTON_R1);
	io.AddKeyEvent(ImGuiKey_GamepadL2, data.buttons & SCE_PAD_BUTTON_L2);
	io.AddKeyEvent(ImGuiKey_GamepadR2, data.buttons & SCE_PAD_BUTTON_R2);
	io.AddKeyEvent(ImGuiKey_GamepadL3, data.buttons & SCE_PAD_BUTTON_L3);
	io.AddKeyEvent(ImGuiKey_GamepadR3, data.buttons & SCE_PAD_BUTTON_R3);

	io.AddKeyAnalogEvent(ImGuiKey_GamepadL2, data.buttons & SCE_PAD_BUTTON_L2, liborbisutil::pad::l2_pressure);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadR2, data.buttons & SCE_PAD_BUTTON_R2, liborbisutil::pad::r2_pressure);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickLeft, leftStickX != 0.0f, -leftStickX);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickRight, leftStickX != 0.0f, leftStickX);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp, leftStickY != 0.0f, -leftStickY);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, leftStickY != 0.0f, leftStickY);

	io.AddKeyAnalogEvent(ImGuiKey_GamepadRStickLeft, rightStickX != 0.0f, -rightStickX);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadRStickRight, rightStickX != 0.0f, rightStickX);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadRStickUp, rightStickY != 0.0f, -rightStickY);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadRStickDown, rightStickY != 0.0f, rightStickY);
}

void ImGui_ImplProspero_NewFrame()
{
	ImGuiIO& io = ImGui::GetIO();

	// Setup display size (every frame — a slot's target isn't known until the game's
	// first sceVideoOutRegisterBuffers2 call for it, see render_context_agc.h).
	render_context_agc::get_display_size(g_agc_display_width, g_agc_display_height);

	io.DisplaySize = ImVec2((float)g_agc_display_width, (float)g_agc_display_height);
	io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

	uint64_t current_time = sceKernelGetProcessTime();
	io.DeltaTime = (float)(current_time - g_agc_time) / 1000000.f;
	g_agc_time = current_time;

	ImGui_ImplProspero_UpdateGamepads();
}

bool ImGui_ImplProspero_HandleEvent()
{
	return true;
}
