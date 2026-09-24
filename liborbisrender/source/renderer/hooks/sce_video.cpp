#include "../render_context.h"

#include <video_out.h>

int render_context::sceVideoOutSubmitFlip_h(uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg)
{
	if (flags & UsePm4RenderTarget)
		video_out_handle = videoOutHandle;

	if (flags & UnlockFps)
		sceVideoOutSetFlipRate(videoOutHandle, 0);

	if (flags & FlipModeVSync)
	{
		flipMode = SCE_VIDEO_OUT_FLIP_MODE_VSYNC;
	}

	// Only the flip path that owns the overlay drives the user callback. A game that
	// also calls one of the sceGnmSubmitAndFlip* entry points would otherwise re-enter
	// ImGui mid-frame; see flip_path in render_context.h.
	if (!claim_flip_path(flip_path::video_out))
		return sceVideoOutSubmitFlip_d.invoke<int>(videoOutHandle, displayBufferIndex, flipMode, flipArg);

	auto should_render_after_flip = flags & RenderBeforeFlip;
	if (should_render_after_flip && (flags & StateDestroying) == 0)
	{
		if (user_callback)
			user_callback((displayBufferIndex + 1) % get_target_count());
	}

	stall();

	auto res = sceVideoOutSubmitFlip_d.invoke<int>(videoOutHandle, displayBufferIndex, flipMode, flipArg);

	if (!should_render_after_flip && (flags & StateDestroying) == 0)
	{
		if (user_callback)
			user_callback((displayBufferIndex + 1) % get_target_count());
	}

	if (render_context::dump_dcb)
	{
		dump();
	}

	return res;
}
