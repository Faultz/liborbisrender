#pragma once

#include <gnm.h>

// Reads GNM draw command buffers (DCBs) as submitted by the game and reconstructs
// render target(s) set via CB_COLORn_* context registers (i.e. calls to
// GfxContext::setRenderTarget), directly from the PM4 command stream instead of
// relying on private/reverse-engineered structs like SceVideoOutBuffers.
//
// The scan follows IT_INDIRECT_BUFFER chains, because Gnmx splits a frame's command
// buffer into segments and the buffer handed to a submit call is often only the first
// of them. It also shadows the CB_COLORn_* registers across packets rather than
// expecting one packet to carry a whole target: setRenderTarget() emits its 14
// registers as more than one IT_SET_CONTEXT_REG. All 8 MRT slots are tracked, and the
// shadow is only sampled at draw packets, where the register state is coherent.
namespace pm4
{
	// What one scan turned up.
	struct scan_result
	{
		// Largest target by area seen anywhere in the submit — the best guess at the
		// primary scene target.
		sce::Gnm::RenderTarget largest{};

		// Colour slot 0 as it stood at the last draw of the submit. For the submit that
		// ends a frame that is the final pass's target, i.e. the buffer about to be
		// flipped, which is normally what an overlay wants to draw into. Prefer this
		// over 'largest', which among several same-size targets keeps whichever was
		// bound first (typically a G-buffer, not the back buffer).
		sce::Gnm::RenderTarget last{};

		bool has_largest = false;
		bool has_last    = false;
	};

	// Scans every DCB in a single submit call — either a plain
	// sceGnmSubmitCommandBuffers(ForWorkload) or a
	// sceGnmSubmitAndFlipCommandBuffer(s)/ForWorkload.
	//
	// Returns false if no render target could be found (e.g. this submit carries no
	// rendering, or the PM4 stream was malformed/truncated), and logs a one-time
	// breakdown of what the scan did see when that happens.
	bool find_render_targets(void* const dcbGpuAddrs[], const uint32_t dcbSizesInBytes[], uint32_t count, scan_result& out);

	// Convenience wrapper for callers that only want the largest target.
	bool find_largest_render_target(void* const dcbGpuAddrs[], const uint32_t dcbSizesInBytes[], uint32_t count, sce::Gnm::RenderTarget& outTarget);
}
