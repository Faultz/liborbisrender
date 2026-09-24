#pragma once

#include <agc.h>

// AGC counterpart of pm4/pm4_render_target.h — same job (reconstruct the render target
// a game bound, directly from its own command stream, so the overlay doesn't depend on
// catching a one-time setup call before it fires) but for Agc's packet format instead
// of Gnm's.
//
// Why this exists instead of hooking sceVideoOutRegisterBuffers2: that call happens
// once, early, when a title sets up its scan-out buffers. A module injected after the
// title is already running never sees it — the hook installs after the call already
// fired. Scanning the game's own submitted command buffers has no such timing
// dependency: every frame's sce::Agc::submitGraphics() call carries fresh
// CxRenderTarget register writes, regardless of when the module attached.
//
// The packet format below isn't publicly documented by Sony; it's confirmed against
// disassembly of sceAgcDcbSetCxRegisterDirect/sceAgcDcbSetCxRegistersIndirect. Both
// turned out to still be plain PM4 (Type-3 packets) underneath Agc's C++ API surface,
// same as Gnm:
//
//   - setCxRegisterDirect(): IT_SET_CONTEXT_REG (opcode 0x69, the same opcode Gnm uses)
//     — a 3-dword packet: header, then {offset (low 16 bits), value}.
//   - setCxRegistersIndirect(): a LOAD_CONTEXT_REG_INDEX-style packet (opcode 0x9F) in
//     "index" mode — a 5-dword packet: header, then a 64-bit pointer to memory holding
//     {offset:32, value:32} pairs (not inline data — the packet itself only carries the
//     address), then a fixed 0x80000000 flag dword and the pair count. Since that
//     memory is plain CPU-readable memory (not something that only makes sense once the
//     GPU executes the packet), the scanner just dereferences it directly.
//
// CxRenderTarget's 10 register offsets for slot 0 (0x0318, 0x031b..0x0325 — see
// agc/registeroffsetdefs.h) are Sony's own published values, not reverse engineered.
namespace pm4_agc
{
	// What one scan turned up. Mirrors pm4::scan_result, minus the "last drawn" slot 0
	// refinement — we don't have a confirmed draw-packet opcode to sample at, so this
	// only tracks the largest target seen (see the file comment in pm4_render_target.h
	// for why "largest" is normally just the fallback there; here it's the only signal).
	struct scan_result
	{
		sce::Agc::CxRenderTarget largest{};
		bool has_largest = false;
	};

	// Scans every DCB in a single sce::Agc::submitGraphics() call. Sizes are in DWORDs,
	// matching submitGraphics()'s own dcbSizesInDwords parameter (unlike Gnm's
	// sceGnmSubmitCommandBuffers, which counts bytes) — so hook implementations can pass
	// the sizes straight through with no conversion.
	bool find_render_targets(void* const dcbGpuAddrs[], const uint32_t dcbSizesInDwords[], uint32_t count, scan_result& out);

	// Convenience wrapper for callers that only want the largest target.
	bool find_largest_render_target(void* const dcbGpuAddrs[], const uint32_t dcbSizesInDwords[], uint32_t count, sce::Agc::CxRenderTarget& outTarget);
}
