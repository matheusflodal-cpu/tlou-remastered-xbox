// SPDX-License-Identifier: GPL-2.0-or-later
// A core of its own for the draw recording thread, which limits the frame rate: the last of the app's
// cores with its second hardware thread idle, the other threads on the other cores. The idea and the way
// (CPU sets) are KytyPS5's for the Xbox (https://github.com/Cosmo/KytyPS5, Devran Cosmo Uenal, GPL-2.0),
// 1 to 2 FPS there. It also takes a core from the game's own threads, so whether it pays is measured here
// while the game runs: turns of 20 seconds with and without, and the better one stays.
// GOW3_OWN_CORE=1: always, 2: measured while playing, otherwise not (the default).
#pragma once

#if defined(_WIN32) && defined(GOW3_UWP)

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>
#include <windows.h>

namespace Gow3OwnCore {

struct State {
    using SetDefault = BOOL(WINAPI*)(HANDLE, const ULONG*, ULONG);
    using SetThread = BOOL(WINAPI*)(HANDLE, const ULONG*, ULONG);
    std::mutex mutex;
    HANDLE thread = nullptr;
    SetDefault set_default = nullptr;
    SetThread set_thread = nullptr;
    std::vector<ULONG> own, others;
    bool on = false, decided = false;
    int window = 0, turn = 0;       ///< 5 second windows of this turn, turns of this pair
    double sum = 0.0;               ///< frame rates of this turn's windows after the first
    int count = 0;
    double pair[2]{};               ///< this pair's turns: without, with
    double gain = 0.0, seen[2]{};
    int pairs = 0, better = 0;
};

inline State& Get() {
    static State state;
    return state;
}

inline bool Apply(State& state, bool on) {
    const HANDLE process = GetCurrentProcess();
    if (on) {
        if (!state.set_default(process, state.others.data(), static_cast<ULONG>(state.others.size()))) {
            return false;
        }
        if (!state.set_thread(state.thread, state.own.data(), static_cast<ULONG>(state.own.size()))) {
            state.set_default(process, nullptr, 0);
            return false;
        }
    } else {
        state.set_thread(state.thread, nullptr, 0);
        state.set_default(process, nullptr, 0);
    }
    state.on = on;
    return true;
}

/// Called once by the draw recording thread.
inline void Start() {
    State& state = Get();
    std::scoped_lock lock{state.mutex};
    const char* env = std::getenv("GOW3_OWN_CORE");
    const HMODULE kernel = GetModuleHandleW(L"kernelbase.dll");
    using GetSets = BOOL(WINAPI*)(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
    const auto get_sets = reinterpret_cast<GetSets>(
        reinterpret_cast<void*>(kernel ? GetProcAddress(kernel, "GetSystemCpuSetInformation") : nullptr));
    state.set_default = reinterpret_cast<State::SetDefault>(
        reinterpret_cast<void*>(kernel ? GetProcAddress(kernel, "SetProcessDefaultCpuSets") : nullptr));
    state.set_thread = reinterpret_cast<State::SetThread>(
        reinterpret_cast<void*>(kernel ? GetProcAddress(kernel, "SetThreadSelectedCpuSets") : nullptr));
    if (state.thread || !get_sets || !state.set_default || !state.set_thread) {
        std::printf("Own core: not available on this system\n");
        state.decided = true;
        return;
    }
    ULONG size = 0;
    get_sets(nullptr, 0, &size, GetCurrentProcess(), 0);
    std::vector<std::uint8_t> buffer(size);
    if (!size || !get_sets(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data()), size, &size,
                           GetCurrentProcess(), 0)) {
        state.decided = true;
        return;
    }
    struct Set {
        ULONG id;
        int core, processor;
    };
    std::vector<Set> all, app;
    for (ULONG at = 0; at + sizeof(ULONG) * 2 <= size;) {
        const auto* entry = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(&buffer[at]);
        if (!entry->Size) {
            break;
        }
        at += entry->Size;
        if (entry->Type != CpuSetInformation) {
            continue;
        }
        const Set set{entry->CpuSet.Id, entry->CpuSet.CoreIndex, entry->CpuSet.LogicalProcessorIndex};
        all.push_back(set);
        if (entry->CpuSet.AllocatedToTargetProcess) {
            app.push_back(set);
        }
    }
    std::printf("Own core: the system shows %zu hardware threads, the app's own are", all.size());
    for (const Set& set : app) {
        std::printf(" %d (core %d)", set.processor, set.core);
    }
    std::printf("%s\n", app.empty() ? " none" : "");
    std::vector<int> cores;
    for (const Set& set : app) {
        if (std::ranges::find(cores, set.core) == cores.end()) {
            cores.push_back(set.core);
        }
    }
    state.decided = true;
    // Measured on a Series S, 29 Dec 2026: 24.1 FPS with, 26.5 without. Only when asked for.
    if (cores.size() < 3 || !env || env[0] == '0') {
        std::printf("Own core: not used\n");
        return;
    }
    const int last = std::ranges::max(cores);
    for (const Set& set : app) {
        (set.core == last ? state.own : state.others).push_back(set.id);
    }
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &state.thread, 0,
                         FALSE, DUPLICATE_SAME_ACCESS)) {
        state.thread = nullptr;
        return;
    }
    if (!Apply(state, true)) {
        std::printf("Own core: refused by the system (error %lu)\n", GetLastError());
        return;
    }
    if (env && env[0] == '1') {
        std::printf("Own core: core %d for the draw recording thread, always\n", last);
        return;
    }
    Apply(state, false);
    state.decided = false;
    std::printf("Own core: core %d for the draw recording thread, measured while playing\n", last);
}

/// Every 5 seconds with the frame rate and the draws of a frame: takes turns and compares them.
inline void Window(double fps, double draws) {
    State& state = Get();
    std::scoped_lock lock{state.mutex};
    if (state.decided || !state.thread) {
        return;
    }
    if (draws < 300.0 || fps < 5.0 || fps > 58.0) { // a menu, a loading screen: this pair starts over
        state.window = state.count = state.turn = 0;
        state.sum = 0.0;
        return;
    }
    // The first window of a turn is part of the turn before.
    if (state.window++ > 0) {
        state.sum += fps;
        ++state.count;
    }
    if (state.window < 4) {
        return;
    }
    state.pair[state.on ? 1 : 0] = state.sum / state.count;
    state.window = state.count = 0;
    state.sum = 0.0;
    if (++state.turn == 1) {
        Apply(state, !state.on);
        return;
    }
    // Two turns make a pair; the next one starts as this one ended, so that a scene that gets heavier or
    // lighter helps neither side.
    state.turn = 0;
    ++state.pairs;
    state.gain += state.pair[1] - state.pair[0];
    state.better += state.pair[1] > state.pair[0];
    state.seen[0] += state.pair[0];
    state.seen[1] += state.pair[1];
    std::printf("Own core: pair %d: %.1f FPS with, %.1f without; so far %.2f with, %.2f without\n", state.pairs,
                state.pair[1], state.pair[0], state.seen[1] / state.pairs, state.seen[0] / state.pairs);
    if (state.pairs == 12) {
        const bool keep = state.gain > 0.0 && state.better >= 7;
        Apply(state, keep);
        state.decided = true;
        std::printf("Own core: %s from now on (better in %d of %d pairs, %+.2f FPS)\n", keep ? "kept" : "not used",
                    state.better, state.pairs, state.gain / state.pairs);
    }
}

} // namespace Gow3OwnCore

#endif
