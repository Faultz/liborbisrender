#pragma once

// Shared base for render_context (Gnm/ORBIS) and render_context_agc (Agc/Prospero).
//
// Both platform classes use the "static utility class" pattern — every member is
// static, called as e.g. render_context::begin_frame(...) rather than through an
// instance — because that's what odyssey-game's call sites (prx.cpp and friends)
// already expect, and rewriting every call site to instance-based polymorphism wasn't
// worth the churn for two backends that are only ever compiled one-at-a-time anyway
// (ORBIS xor Prospero, never both in the same binary). That means this base doesn't
// need virtual dispatch: a derived class's static methods use the base class's static
// fields/methods directly by name (ordinary C++ name lookup through inheritance), and
// callers always go through the concrete derived class name (render_context:: or
// render_context_agc::), never through render_context_base*.
//
// What lives here is only what's genuinely identical between the two backends —
// allocator ownership, the ImGui lifecycle flags, frame/debug bookkeeping. Device and
// command-buffer objects, render target capture, submission and hook installation stay
// in the derived classes, because Gnm and Agc differ enough there (flip-integrated
// submit vs decoupled submit+flip, PM4 scanning vs sceVideoOutRegisterBuffers2, ...)
// that forcing a common shape onto them would be artificial — see the file comment at
// the top of render_context_agc.h for the specifics.

#include <liborbisutil.h>

#include <functional>
#include <string>
#include <vector>

#include "imgui/imgui.h"

// Bits common to both backends. Values match what render_context.h originally defined
// (unchanged, to avoid touching the tested ORBIS flag combinations odyssey-game/prx.cpp
// already passes to render_context::create()) — the gaps are where each backend's own
// platform-specific bits (SubmitSelf, FlipModeVSync, InjectDCB, UsePm4RenderTarget on
// the Gnm side) live, declared in that backend's own header instead of here.
enum render_flags_base : uint32_t
{
	RenderBeforeFlip    = 1 << 0,
	// 1 << 1 reserved — render_context::SubmitSelf (ORBIS-only)
	FunctionImGui       = 1 << 2,
	FunctionRenderDebug = 1 << 3,
	// 1 << 4, 1 << 5, 1 << 6 reserved — formerly flip-hook selectors, see
	// render_context.h's render_flags for why they're unused now.
	StateRunning        = 1 << 7,
	StateDestroying     = 1 << 8,
	// 1 << 9 reserved — render_context::FlipModeVSync (ORBIS-only)
	UnlockFps           = 1 << 10,
	// 1 << 11, 1 << 12 reserved — render_context::InjectDCB / UsePm4RenderTarget (ORBIS-only)
};

enum render_label_base : uint64_t
{
	label_active = 0x0,
	label_free = 0x1,
};

struct debug_context_base
{
	uint64_t last_frame_time = 0;
	std::vector<float> frame_fps_history;
};

class render_context_base
{
public:
	static const int get_target_count() { return target_count; }
	static bool is_initialized() { return (flags & StateRunning) != 0; }

	static uint32_t get_flags() { return flags; }
	static void set_flags(uint32_t new_flags) { flags = new_flags; }
	static void add_flags(uint32_t new_flags) { flags |= new_flags; }

	static void set_user_callback(std::function<void(int)> callback) { user_callback = callback; }

	static liborbisutil::memory::direct_memory_allocator* get_garlic_allocator() { return garlic_memory_allocator; }
	static liborbisutil::memory::direct_memory_allocator* get_onion_allocator() { return onion_memory_allocator; }

	static debug_context_base& get_debug_context() { return debug_ctx; }

protected:
	// Allocates the garlic (GPU-local) and onion (CPU-write/GPU-read) direct-memory
	// pools every backend needs, including the direct-memory-plugin.sprx reattach
	// fallback for when a pool is already owned (e.g. recreating the render context
	// without a full process restart). Handles the ORBIS Garlic/Onion vs Prospero
	// MTYPE_C/MTYPE_C_SHARED split (Prospero's unified memory architecture dropped the
	// separate GPU write-combine/CPU write-back buses PS4 had) in one place.
	static bool create_allocators(size_t garlic_size, size_t onion_size);
	static void release_allocators();

	inline static uint32_t flags = 0;
	inline static int target_count = 0;
	inline static std::function<void(int)> user_callback;
	inline static debug_context_base debug_ctx;
	inline static liborbisutil::memory::direct_memory_allocator* garlic_memory_allocator = nullptr;
	inline static liborbisutil::memory::direct_memory_allocator* onion_memory_allocator = nullptr;
};
