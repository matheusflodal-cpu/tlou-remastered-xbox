// SPDX-License-Identifier: GPL-2.0-or-later
// What the draw recording thread (vk_draw_pipe.h) spends its time on, for the report of the longest frames
// (videoout/driver.cpp): each moment counts for the innermost scope only. Costs two time stamps a scope.
#pragma once

#include <atomic>
#include <cstdint>
#include <x86intrin.h>
#include "gow3_toggles.h"

namespace Gow3Stage {
enum Kind : int { Other, Buffers, Textures, Images, Upload, Dma, Vertices, Dispatch, Arenas, GpuWait, Count };
inline constexpr const char* Names[Count] = {"other",  "buffers",  "textures", "images",     "uploads",
                                             "by-address", "vertices", "dispatches", "guest buffers", "GPU"};
inline std::atomic<std::uint64_t> cycles[Count];
/// Of all that: its time in the paging file and waiting for the lock of the game's memory (ns).
inline std::atomic<std::uint64_t> disk_ns{0}, lock_ns{0};

struct State {
    int kind = -1; ///< -1: not in a packet of that thread
    std::uint64_t mark = 0;
};
inline thread_local State state;

inline void Switch(int kind) {
    const std::uint64_t now = __rdtsc();
    if (state.kind >= 0) {
        auto& total = cycles[state.kind]; // written by this thread only
        total.store(total.load(std::memory_order_relaxed) + now - state.mark, std::memory_order_relaxed);
    }
    state = {kind, now};
}
/// Around each packet, on that thread.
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
