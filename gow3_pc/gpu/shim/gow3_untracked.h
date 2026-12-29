// SPDX-License-Identifier: GPL-2.0-or-later
// Writes to guest memory that the page protections do not show: the runtime's own, behind the protections,
// and the GPU's. For each 64 KiB: how many there were, and when the last one was. (Two bits said "ever"
// before: a level loaded where the GPU had once written had its meshes copied for every draw from then on,
// 80 MB in five seconds at first and up to 2,250 MB some areas later.)
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#ifdef _WIN32
#include <windows.h>
#endif

namespace Gow3Untracked {
/// 32 GiB of addresses; others share an entry with one of these, which costs a copy and nothing else.
constexpr std::uint64_t Windows = std::uint64_t(1) << 19;
struct Window {
    std::atomic<std::uint32_t> writes{0}, last{0};
};
inline std::unique_ptr<Window[]> windows{new Window[Windows]};

inline std::uint32_t Now() { // ms; never 0
#ifdef _WIN32
    return std::uint32_t(GetTickCount64()) | 1;
#else
    return std::uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count()) | 1;
#endif
}
/// Before the write.
inline void Note(std::uint64_t address, std::uint64_t size) {
    if (!size) {
        return;
    }
    const std::uint32_t now = Now();
    std::uint64_t first = address >> 16, last = (address + size - 1) >> 16;
    if (last - first >= Windows) {
        last = first + Windows - 1;
    }
    for (std::uint64_t w = first; w <= last; ++w) {
        auto& window = windows[w & (Windows - 1)];
        window.last.store(now, std::memory_order_relaxed);
        window.writes.fetch_add(1, std::memory_order_release);
    }
}
/// Changes with each such write into the windows of a small range; 0: there was none ever.
inline std::uint32_t Writes(std::uint64_t address, std::uint64_t size) {
    std::uint32_t sum = 0;
    for (std::uint64_t w = address >> 16; w <= (address + size - 1) >> 16; ++w) {
        sum += windows[w & (Windows - 1)].writes.load(std::memory_order_acquire);
    }
    return sum;
}
/// None for that long.
inline bool Quiet(std::uint64_t address, std::uint64_t size, std::uint32_t ms) {
    const std::uint32_t now = Now();
    for (std::uint64_t w = address >> 16; w <= (address + size - 1) >> 16; ++w) {
        const std::uint32_t last = windows[w & (Windows - 1)].last.load(std::memory_order_relaxed);
        if (last && std::int32_t(now - last) < std::int32_t(ms)) {
            return false;
        }
    }
    return true;
}
} // namespace Gow3Untracked
