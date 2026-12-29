// SPDX-License-Identifier: GPL-2.0-or-later
// What the draw recording thread (vk_draw_pipe.h) spends its time on, for the report of the longest frames
// (videoout/driver.cpp): each moment counts for the innermost scope only. Costs two time stamps a scope.
#pragma once

#include <atomic>
#include <cstdint>
#include <x86intrin.h>
#include "gow3_toggles.h"

namespace Gow3Stage {
enum Kind : int {
    Other, Buffers, Textures, Images, Upload, Dma, Vertices, Dispatch, Arenas, GpuWait,
    Pipeline, Targets, States, Tasks, Submit, Flip, Protect, Drain, Idle, Upkeep, Draws, Readback,
    Decode, Record, Descriptors, Commands, Barriers, Count
};
inline constexpr const char* Names[Count] = {
    "other", "buffers", "textures", "images", "uploads", "by-address", "vertices", "dispatches",
    "guest buffers", "GPU", "pipelines", "targets", "states", "tasks", "submits", "flip", "protections",
    "waiting for the other", "idle", "upkeep", "draws", "readbacks",
    "packets", "the draw itself", "descriptors", "commands", "barriers"};
/// [0]: the draw recording thread, [1]: the command thread.
inline std::atomic<std::uint64_t> cycles[2][Count];
/// Of all that: its time in the paging file and waiting for the lock of the game's memory (ns).
inline std::atomic<std::uint64_t> disk_ns{0}, lock_ns{0};

/// Of the draw recording thread's draws: all, depth only, with the pipeline of the one before, their buffers,
/// images, instances.
inline std::atomic<std::uint64_t> draws[6];
inline void Count1(int which, std::uint64_t n = 1) { // that thread only
    draws[which].store(draws[which].load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}

struct State {
    int kind = -1; ///< -1: not in a packet of that thread
    std::uint64_t mark = 0;
    int thread = 0;
};
inline thread_local State state;

inline void Switch(int kind) {
    const std::uint64_t now = __rdtsc();
    if (state.kind >= 0) {
        auto& total = cycles[state.thread][state.kind]; // written by this thread only
        total.store(total.load(std::memory_order_relaxed) + now - state.mark, std::memory_order_relaxed);
    }
    state.kind = kind;
    state.mark = now;
}
/// The command thread, once: all its time counts.
inline void CommandThread() {
    if (Gow3Stats::enabled) {
        state.thread = 1;
        Switch(Other);
    }
}
/// Around each packet, on the draw recording thread.
struct Packet {
    Packet() {
        if (Gow3Stats::enabled) {
            Switch(Other);
        }
    }
    ~Packet() {
        if (Gow3Stats::enabled) {
            Switch(-1);
        }
    }
};
struct Scope {
    int before;
    explicit Scope(int kind) : before{state.kind} {
        // Uploads for shaders that read by address stay with those.
        if (before >= 0 && !(before == Dma && kind == Upload)) {
            Switch(kind);
        }
    }
    ~Scope() {
        if (before >= 0 && state.kind != before) {
            Switch(before);
        }
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};
} // namespace Gow3Stage
