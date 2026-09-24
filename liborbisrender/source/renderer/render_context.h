#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <atomic>
#include <kernel.h>

#include <gnm.h>
#include <gnmx.h>
#include <shader_liveediting.h>

#include <liborbisutil.h>

#include "render_context_base.h"

#include "imgui/backend/imgui_impl_orbis.h"
#include "imgui/backend/imgui_impl_gnm.h"

#include "utils/texture.h"

struct SceVideoOutBuffer
{
	void* videoBuffer;
	size_t idk;
	char _0x00[0x10];
};


// bits - 0x298
// width - 0x214
struct SceVideoOutBuffers
{
	char _0x00[0x48];
	SceVideoOutBuffer buffers[5];	// 0x48
	char _0xA0[0x1B0];				// 0xE8
	unsigned int formatBits;		// 0x298
	char unk[8];
	int width;
	int height;
};

// Which of the three flip entry points is driving the overlay. All three are hooked
// because there's no way to know up front which one a game uses, but some games call
// more than one of them (e.g. a submit path on the RHI thread plus sceVideoOutSubmitFlip
// on the present thread). Letting more than one drive the user callback re-enters ImGui's
// single global frame state and trips "Forgot to call Render() or EndFrame() at the end
// of the previous frame?", so the first path to fire claims the overlay and the other two
// forward straight to the original for the rest of the process.
enum class flip_path
{
	none = 0,
	gnm,
	gnm_workload,
	video_out,
};

// label_active/label_free, and the RenderBeforeFlip/FunctionImGui/FunctionRenderDebug/
// StateRunning/StateDestroying/UnlockFps bits, now live in render_context_base.h's
// render_label_base/render_flags_base — identical on both backends, so no reason to
// define them twice. Only the ORBIS-specific bits stay here, filling the gaps left
// between the shared ones (see the comment in render_flags_base for which bit is which).
enum render_flags
{
	SubmitSelf = 1 << 1,

	// 1 << 4, 1 << 5, 1 << 6 formerly selected which of sceGnmSubmitAndFlipCommandBuffers
	// / ...ForWorkload / sceVideoOutSubmitFlip to hook (HookFlip / HookFlipForWorkload /
	// HookFlipVideoOut). create() now always hooks all three and works out which one
	// actually drives the overlay at runtime instead — see flip_path / claim_flip_path.

	FlipModeVSync = 1 << 9,

	InjectDCB = 1 << 11, // Inject overlay DCB into game's submit batch to eliminate scan-out race

	// Source render target buffer/width/height/format from the game's own PM4 stream
	// (see pm4::find_largest_render_target) instead of the private SceVideoOutBuffers
	// struct. Targets are populated live by the sceGnmSubmitAndFlip* hooks as the game
	// submits, rather than being derived up front in create_render_targets().
	UsePm4RenderTarget = 1 << 12
};

struct frame_context
{
	sce::Gnmx::LightweightGfxContext* context;
	sce::Gnm::RenderTarget* target;
	volatile uint64_t* context_label;
};

class eqevent
{
public:
	eqevent() = default;
	~eqevent();
	void create(const std::string& name);
	void release();

	bool wait();

	SceKernelEqueue equeue;
	std::string name;
};

// Same shape as render_context_base's debug_context_base — kept as an alias (rather
// than switching every debug_ctx.field / get_debug_context() caller in
// render_context.cpp over to the base's type name) purely to minimize the diff here.
using debug_context = debug_context_base;

class render_context : public render_context_base
{
public:
	static bool create(uint32_t flags, std::function<void(int)> user_callback = nullptr, std::function<void(ImGuiIO&)> load_fonts_cb = nullptr);
	static void release();

	static bool begin_frame(int flip_index);
	static void update_frame();
	static void end_frame();

	static void stall();
	static void advance_frame();

	static texture create_texture(const std::string& file, bool should_use_cache = false);

	static bool is_target_srgb();

	static uint32_t get_video_handle() { return video_out_handle; }
	static uint64_t get_video_module_base() { return video_out_module_base; }
	static SceVideoOutBuffers* get_video_out_info() { return video_out_info; }

	// Current display size, regardless of source: video_out_info normally, or the
	// PM4-captured render target under UsePm4RenderTarget (video_out_info is never
	// populated in that mode, so get_video_out_info() alone isn't safe to use for this).
	// Returns false if nothing is known yet (e.g. UsePm4RenderTarget before the game's
	// first submit) — callers should skip using width/height for that frame.
	static bool get_display_size(uint32_t& out_width, uint32_t& out_height);

	static std::vector<texture>& get_textures() { return textures; }
	static std::vector<sce::Gnm::RenderTarget>& get_render_targets() { return render_targets; }
	static sce::Gnmx::LightweightGfxContext* get_current_context() { return current_lw_context; }

	static frame_context* get_current_frame_context() { return curr_frame_context; }
	static frame_context* get_previous_frame_context() { return prev_frame_context; }
	static uint32_t get_current_frame_index() { return curr_frame_index; }
	static uint32_t get_previous_frame_index() { return prev_frame_index; }

	static void dump_render_targets();
	static void dump_textures();

	// Largest render target seen in the most recent submit, reconstructed from the
	// game's own PM4 command stream (see pm4::find_largest_render_target). Distinct
	// from get_render_targets(), which are the overlay's own targets tied to the
	// swapchain buffer.
	static bool get_captured_render_target(sce::Gnm::RenderTarget& out) { if (!has_captured_render_target) return false; out = captured_render_target; return true; }
private:
	static bool create_device();
	static bool create_render_targets();
	static bool create_event_queue();
	static bool create_contexts();

	static void clear_submits();

	// True only for the flip path that owns the overlay: the first path to call this
	// claims it, and every other path gets false from then on. See flip_path above.
	static bool claim_flip_path(flip_path path);

	// True once every display buffer slot has a render target, i.e. there's nothing
	// left for the submit observers to look for.
	static bool all_render_target_slots_captured();

	// Scans a plain (non-flip) submit and stashes what it finds as the pending capture.
	static void observe_submit(void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, uint32_t count);

	// Works out this flip's render target and binds it to the given display buffer slot.
	static void capture_flip_render_target(void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, uint32_t count, uint32_t displayBufferIndex);

	static void release_hooks();
	static void release_device();
	static void release_render_targets();
	static void release_event_queue();
	static void release_contexts();

	static void dump();

	// per frame context
	inline static uint32_t prev_frame_index;
	inline static uint32_t curr_frame_index;

	inline static frame_context* prev_frame_context;
	inline static frame_context* curr_frame_context;

	inline static sce::Gnmx::LightweightGfxContext* current_lw_context;

	inline static SceVideoOutBuffers* video_out_info;

	inline static std::vector<sce::Gnm::RenderTarget> render_targets;
	inline static bool target_is_srgb;

	// per instance context
	static constexpr uint32_t kMaxFrameContexts = 3; // hard cap on distinct displayBufferIndex slots we support
	inline static sce::Gnmx::LightweightGfxContext* context;
	inline static frame_context* frame_contexts[kMaxFrameContexts];
	inline static eqevent eop_event_queue;

	// release objects (used when releasing)
	inline static volatile uint64_t* release_label;
	inline static const uint64_t release_value = 1; // (label_free)

	inline static uint32_t video_out_handle;
	inline static uint64_t video_out_module_base;

	inline static std::vector<texture> textures;

	inline static bool dump_dcb;
	inline static bool dcb_frame_ready = false;

	inline static sce::Gnm::RenderTarget captured_render_target;
	inline static bool has_captured_render_target = false;

	// Most recent target seen by the plain submit hooks. Many games do all of their
	// rendering through sceGnmSubmitCommandBuffers and hand the flip call a small
	// flip-only command buffer with no draws in it at all, so the target has to be
	// picked up from the submits that precede the flip and applied when it arrives.
	inline static sce::Gnm::RenderTarget pending_render_target;
	inline static bool has_pending_render_target = false;

	// One entry per displayBufferIndex slot: once a render target has been captured for
	// a slot, its buffer/format/size don't change frame to frame, so the submit hooks
	// stop re-scanning that slot's DCBs on every call.
	inline static bool render_target_slot_captured[kMaxFrameContexts] = {};

	inline static std::atomic<flip_path> flip_owner{ flip_path::none };

	// detours...
	inline static liborbisutil::hook::manager detour_manager;

	// hooks...
	inline static liborbisutil::hook::detour sceGnmSubmitAndFlipCommandBuffer_d;
	inline static liborbisutil::hook::detour sceGnmSubmitAndFlipCommandBufferForWorkload_d;
	inline static liborbisutil::hook::detour sceVideoOutSubmitFlip_d;

	// Observers only: these never drive the overlay and never alter the submit, they
	// just get a look at the command buffers the game actually renders through.
	inline static liborbisutil::hook::detour sceGnmSubmitCommandBuffers_d;
	inline static liborbisutil::hook::detour sceGnmSubmitCommandBuffersForWorkload_d;

	static int sceGnmSubmitAndFlipCommandBuffers_h(uint32_t count, void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, void* ccbGpuAddrs[], uint32_t* ccbSizesInBytes, uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg);
	static int sceGnmSubmitAndFlipCommandBuffersForWorkload_h(int workloadId, uint32_t count, void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, void* ccbGpuAddrs[], uint32_t* ccbSizesInBytes, uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg);
	static int sceVideoOutSubmitFlip_h(uint32_t videoOutHandle, uint32_t displayBufferIndex, uint32_t flipMode, int64_t flipArg);

	static int sceGnmSubmitCommandBuffers_h(uint32_t count, void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, void* ccbGpuAddrs[], uint32_t* ccbSizesInBytes);
	static int sceGnmSubmitCommandBuffersForWorkload_h(uint64_t workload, uint32_t count, void* dcbGpuAddrs[], uint32_t* dcbSizesInBytes, void* ccbGpuAddrs[], uint32_t* ccbSizesInBytes);
};