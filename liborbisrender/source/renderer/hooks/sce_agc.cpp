#include "../render_context_agc.h"

// sceVideoOutRegisterBuffers2 is how a game hands VideoOut its scan-out buffers'
// addresses, dimensions and pixel format up front (see createScanoutBuffers() in the
// Prospero SDK sample, sampleutil/graphics/platform_agc/context_agc.cpp) — this is the
// AGC equivalent of the private SceVideoOutBuffers struct render_context.cpp reads on
// GNM, except it's a public, stable, documented call, so there's no PM4/ACB scanning
// needed to learn a slot's target (contrast with render_context.h's UsePm4RenderTarget
// path). Observe-only: never alters the call.
int32_t render_context_agc::sceVideoOutRegisterBuffers2_h(int32_t handle, int32_t setIndex, int32_t bufferIndexStart, const SceVideoOutBuffers* buffers, int32_t bufferNum, const SceVideoOutBufferAttribute2* attribute, int32_t category, void* option)
{
	if ((flags & StateDestroying) == 0)
		on_register_buffers(setIndex, bufferIndexStart, buffers, bufferNum, attribute, category);

	return sceVideoOutRegisterBuffers2_d.invoke<int32_t>(handle, setIndex, bufferIndexStart, buffers, bufferNum, attribute, category, option);
}

// Unlike Gnm, Agc submission (sce::Agc::submitGraphics) carries no flip — flipping a
// registered buffer is always this separate VideoOut call, so it's the only hook
// needed to drive the overlay (see the note at the top of render_context_agc.h).
int render_context_agc::sceVideoOutSubmitFlip_h(uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg)
{
	video_out_handle = videoOutHandle;

	if (flags & UnlockFps)
		flipMode = SCE_VIDEO_OUT_FLIP_MODE_VSYNC;

	if ((flags & StateDestroying) == 0 && user_callback)
		user_callback(displayBufferIndex);

	// Our own frame's command buffer was recorded into by user_callback() above (via
	// begin_frame()/end_frame()) and already submitted from end_frame() — see
	// render_context_agc.cpp. There's nothing to inject into this call; just forward it
	// once our submission has been made, same as RenderBeforeFlip on the GNM side.
	return sceVideoOutSubmitFlip_d.invoke<int>(videoOutHandle, displayBufferIndex, flipMode, flipArg);
}
