#pragma once

// AGC/Prospero counterpart of render_context.h (render_context.h). Same job — an
// injected overlay renderer that hooks a game's own submission path, captures its
// scan-out buffers, and draws an ImGui overlay into whichever buffer is about to be
// flipped — but rebuilt on Agc APIs instead of Gnm/Gnmx, since PS5 titles don't call
// any of the Gnm entry points render_context hooks.
//
// The two GPU submission models differ in a way that changes the hook shape, not just
// the types:
//   - Gnm has flip-integrated submit calls (sceGnmSubmitAndFlipCommandBuffers*) that
//     carry both the game's draw commands *and* the flip in one call, so render_context
//     can inject its own DCB into that same batch (see InjectDCB in render_context.h).
//   - Agc submission (sce::Agc::submitGraphics) and display (sceVideoOutSubmitFlip) are
//     fully decoupled: a game submits any number of command buffers, then separately
//     tells VideoOut to flip a previously-registered buffer index. There is no single
//     call that carries both, so there's nothing to inject an overlay DCB *into* — the
//     overlay instead submits its own command buffer (see SubmitSelf/RenderBeforeFlip
//     in render_context.h) from the sceVideoOutSubmitFlip hook, before forwarding to
//     the real flip. InjectDCB / UsePm4RenderTarget-style DCB scanning therefore don't
//     apply here; see render_target_agc.h for how the scan-out buffer is identified
//     instead (sceVideoOutRegisterBuffers2, not PM4 parsing).
//
// The flags/state genuinely shared with render_context (Gnm) — allocator ownership,
// ImGui lifecycle bits, frame/debug bookkeeping — live in render_context_base.h and
// this class inherits them (see that header's file comment for why plain, non-virtual
// inheritance is enough here). What's declared below is only the Agc-specific pieces:
// the scan-out buffer capture, the DrawCommandBuffer-based frame context, and the
// sceVideoOutSubmitFlip/sceVideoOutRegisterBuffers2 hooks.

#include <stdio.h>
#include <stdlib.h>
#include <atomic>
#include <kernel.h>
#include <sys/dmem.h>

#include <agc.h>
#include <video_out.h>

#include <liborbisutil.h>

#include "render_context_base.h"

#include "imgui/backend/imgui_impl_prospero.h"
#include "imgui/backend/imgui_impl_agc.h"

#include "utils/texture_agc.h"

#include "pm4/pm4_render_target_agc.h"

// Agc doesn't need any of Gnm's flip-selection or DCB-injection bits (see the file
// comment above for why), but it does need its own version of UsePm4RenderTarget: same
// idea as render_context.h's (identify the game's own render target by scanning its
// submitted command buffers instead of relying on it registering scan-out buffers up
// front), but for a different reason here — see pm4_render_target_agc.h's file comment.
// A module attached to an already-running title never sees sceVideoOutRegisterBuffers2
// fire (it only ever fires once, early), so on_register_buffers() alone isn't reliable
// for late injection; this is the fallback/primary source for that case.
//
// Reuses the bit position render_context.h uses for its own UsePm4RenderTarget (1 << 11)
// — safe, since a build only ever includes one of render_context.h / render_context_agc.h.
enum render_flags_agc
{
	UsePm4RenderTarget = 1 << 11
};

// Mirrors SceVideoOutBuffers/SceVideoOutBuffer usage in render_context.h, but on AGC
// the equivalent state is populated directly from the arguments of
// sceVideoOutRegisterBuffers2 (see render_target_agc.cpp) rather than reverse
// engineered from a private driver struct, so there's no struct to shadow here — only
// what's needed to redraw with a target already known.
struct agc_scanout_buffer
{
	void*    data = nullptr;     // CxRenderTarget data address, as handed to sceVideoOutRegisterBuffers2
	void*    metadata = nullptr; // DCC metadata address, if compressed
	uint32_t width = 0;
	uint32_t height = 0;
	uint64_t pixel_format = 0;   // SceVideoOutBufferAttribute2::pixelFormat
	bool     captured = false;
};

// label_active/label_free and RenderBeforeFlip/FunctionImGui/FunctionRenderDebug/
// StateRunning/StateDestroying/UnlockFps come from render_context_base.h — Agc doesn't
// currently need any platform-specific flag bits of its own (unlike render_context,
// which adds SubmitSelf/FlipModeVSync/InjectDCB/UsePm4RenderTarget for Gnm-only
// concepts — see the note at the top of this file for why those don't apply here).

struct frame_context_agc
{
	sce::Agc::DrawCommandBuffer* dcb;
	agc_scanout_buffer* target;
	volatile uint64_t* context_label;

	// Backing storage for dcb's command buffer. Unlike Gnmx::LightweightGfxContext,
	// native Agc::DrawCommandBuffer::init() takes no separate resource buffer — it
	// only takes an out-of-memory callback (see create_contexts() in
	// render_context_agc.cpp).
	void* cb_storage;
};

class eqevent_agc
{
public:
	eqevent_agc() = default;
	~eqevent_agc();
	void create(const std::string& name);
	void release();

	bool wait();

	SceKernelEqueue equeue;
	std::string name;
};

class render_context_agc : public render_context_base
{
public:
	static bool create(uint32_t flags, std::function<void(int)> user_callback = nullptr, std::function<void(ImGuiIO&)> load_fonts_cb = nullptr);
	static void release();

	static bool begin_frame(int flip_index);
	static void update_frame();
	static void end_frame();

	static void stall();

	static uint32_t get_video_handle() { return video_out_handle; }

	static bool get_display_size(uint32_t& out_width, uint32_t& out_height);

	static sce::Agc::DrawCommandBuffer* get_current_context() { return current_dcb; }

	static frame_context_agc* get_current_frame_context() { return curr_frame_context; }
	static uint32_t get_current_frame_index() { return curr_frame_index; }

	// Called by the sceVideoOutRegisterBuffers2 hook (render_target_agc.cpp) as the
	// game registers its scan-out buffers — this is how render_context_agc learns
	// target width/height/format/addresses instead of scanning PM4/ACB.
	static void on_register_buffers(int32_t setIndex, int32_t bufferIndexStart, const SceVideoOutBuffers* buffers, int32_t bufferNum, const SceVideoOutBufferAttribute2* attribute, int32_t category);

	// Largest render target seen in the most recent sce::Agc::submitGraphics() call,
	// reconstructed straight from the game's own PM4 stream (see
	// pm4_agc::find_largest_render_target) rather than from sceVideoOutRegisterBuffers2 —
	// works regardless of when this module attached. Only meaningful when create() was
	// called with UsePm4RenderTarget.
	static bool get_captured_render_target(sce::Agc::CxRenderTarget& out) { if (!has_captured_render_target) return false; out = captured_render_target; return true; }

private:
	static bool create_contexts();
	static void release_hooks();
	static void release_contexts();

	static int sceVideoOutSubmitFlip_h(uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg);
	static int32_t sceVideoOutRegisterBuffers2_h(int32_t handle, int32_t setIndex, int32_t bufferIndexStart, const SceVideoOutBuffers* buffers, int32_t bufferNum, const SceVideoOutBufferAttribute2* attribute, int32_t category, void* option);

	// Observer only: scans the game's own command buffer and stashes what it finds as
	// captured_render_target. Never alters the submit itself. See hooks/sce_agc_pm4.cpp.
	// Unlike Gnm's sceGnmSubmitAndFlip* hooks, Agc's submitGraphics carries no
	// displayBufferIndex (submission and flip are fully decoupled — see the file comment
	// at the top of this header) so there's nothing to key a per-slot capture off of;
	// the most recently observed target is used directly instead, independent of
	// scanout_buffers[]'s slot indexing.
	//
	// This is the one real low-level submit entry point both sce::Agc::submitGraphics()
	// C++ overloads funnel through (confirmed via disassembly, not guessed — see the note
	// on the detour member below): it only ever carries a single command buffer per call,
	// so the multi-buffer overload must call it once per buffer, which means hooking just
	// this one function observes every DCB submitted through either overload.
	struct submit_command_buffer_info
	{
		const void* dcbGpuAddr;      // offset 0x0, 8 bytes
		uint32_t    dcbSizeInDwords; // offset 0x8, 4 bytes
		uint8_t     queueType;       // offset 0xC, 1 byte — internal queue/type discriminator, not interpreted here
	};
	static int64_t sceAgcDriverSubmitCommandBuffer_h(int64_t driverHandle, submit_command_buffer_info* info);

	static void observe_submit(void* const dcbGpuAddrs[], const uint32_t dcbSizesInDwords[], uint32_t count);

	inline static uint32_t curr_frame_index;
	inline static frame_context_agc* curr_frame_context;
	inline static sce::Agc::DrawCommandBuffer* current_dcb;

	static constexpr uint32_t kMaxFrameContexts = 3;
	inline static agc_scanout_buffer scanout_buffers[kMaxFrameContexts];
	inline static frame_context_agc* frame_contexts[kMaxFrameContexts];
	inline static eqevent_agc eop_event_queue;

	inline static uint32_t video_out_handle;

	inline static bool dcb_ready = false;

	inline static sce::Agc::CxRenderTarget captured_render_target;
	inline static bool has_captured_render_target = false;

	inline static liborbisutil::hook::manager detour_manager;

	inline static liborbisutil::hook::detour sceVideoOutSubmitFlip_d;
	inline static liborbisutil::hook::detour sceVideoOutRegisterBuffers2_d;

	// libSceAgcDriver.sprx's low-level submit entry — confirmed via disassembly (see
	// submit_command_buffer_info above): both sce::Agc::submitGraphics() C++ overloads
	// funnel through this one function, one command buffer per call, so hooking it here
	// observes every DCB submitted through either overload.
	inline static liborbisutil::hook::detour sceAgcDriverSubmitCommandBuffer_d;
};
