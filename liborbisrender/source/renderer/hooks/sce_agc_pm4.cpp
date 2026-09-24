#include "../render_context_agc.h"
#include "../pm4/pm4_render_target_agc.h"

// AGC counterpart of hooks/sce_gnm.cpp's plain-submit observers. Unlike Gnm, there's no
// separate "flip-integrated" submit call to distinguish from plain ones — every
// sce::Agc::submitGraphics() call is a plain submit, and the flip itself is a wholly
// separate sceVideoOutSubmitFlip call (see the file comment at the top of
// render_context_agc.h) — so there's only one capture point here, not two, and nothing
// keyed to a displayBufferIndex slot.
void render_context_agc::observe_submit(void* const dcbGpuAddrs[], const uint32_t dcbSizesInDwords[], uint32_t count)
{
	sce::Agc::CxRenderTarget target;
	if (!pm4_agc::find_largest_render_target(dcbGpuAddrs, dcbSizesInDwords, count, target))
		return;

	captured_render_target     = target;
	has_captured_render_target = true;
}

// sceAgcDriverSubmitCommandBuffer(driverHandle, info) — the one real low-level submit
// point both sce::Agc::submitGraphics() overloads funnel through (see the comment on
// submit_command_buffer_info in render_context_agc.h). Observer only: never alters the
// submit itself, and driverHandle/info are forwarded to the real implementation
// untouched.
int64_t render_context_agc::sceAgcDriverSubmitCommandBuffer_h(int64_t driverHandle, submit_command_buffer_info* info)
{
	if ((flags & UsePm4RenderTarget) && (flags & StateDestroying) == 0 && info && info->dcbGpuAddr && info->dcbSizeInDwords > 0)
	{
		void* addr = const_cast<void*>(info->dcbGpuAddr);
		observe_submit(&addr, &info->dcbSizeInDwords, 1);
	}

	return sceAgcDriverSubmitCommandBuffer_d.invoke<int64_t>(driverHandle, info);
}
