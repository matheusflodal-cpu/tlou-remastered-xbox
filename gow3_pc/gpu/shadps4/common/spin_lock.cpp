// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/spin_lock.h"

#ifdef GOW3_UWP
#include <windows.h>
#endif

#if _MSC_VER
#include <intrin.h>
#if _M_AMD64
#define __x86_64__ 1
#endif
#if _M_ARM64
#define __aarch64__ 1
#endif
#else
#if __x86_64__
#include <xmmintrin.h>
#endif
#endif

namespace {

void ThreadPause() {
#if __x86_64__
    _mm_pause();
#elif __aarch64__ && _MSC_VER
    __yield();
#elif __aarch64__
    asm("yield");
#endif
}

} // Anonymous namespace

namespace Common {

void SpinLock::lock() {
    while (lck.test_and_set(std::memory_order_acquire)) {
        ThreadPause();
    }
}

void SpinLock::unlock() {
    lck.clear(std::memory_order_release);
}

bool SpinLock::try_lock() {
    if (lck.test_and_set(std::memory_order_acquire)) {
        return false;
    }
    return true;
}

#ifdef GOW3_UWP
static_assert(sizeof(SRWLOCK) == sizeof(void*));

void BlockingLock::lock() {
    auto* srw = reinterpret_cast<PSRWLOCK>(&state);
    if (TryAcquireSRWLockExclusive(srw)) {
        return;
    }
    static const long long frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER start, end;
    QueryPerformanceCounter(&start);
    AcquireSRWLockExclusive(srw);
    QueryPerformanceCounter(&end);
    const auto ns = static_cast<unsigned long long>(double(end.QuadPart - start.QuadPart) * 1e9 / double(frequency));
    waits.fetch_add(1, std::memory_order_relaxed);
    waited_ns.fetch_add(ns, std::memory_order_relaxed);
    auto longest = longest_ns.load(std::memory_order_relaxed);
    while (ns > longest && !longest_ns.compare_exchange_weak(longest, ns, std::memory_order_relaxed)) {
    }
}

void BlockingLock::unlock() {
    ReleaseSRWLockExclusive(reinterpret_cast<PSRWLOCK>(&state));
}

bool BlockingLock::try_lock() {
    return TryAcquireSRWLockExclusive(reinterpret_cast<PSRWLOCK>(&state)) != 0;
}

namespace {
struct AddressWaits {
    using WaitFn = BOOL(WINAPI*)(volatile VOID*, PVOID, SIZE_T, DWORD);
    using WakeFn = void(WINAPI*)(PVOID);
    WaitFn wait = nullptr;
    WakeFn wake = nullptr;
    AddressWaits() {
        if (const HMODULE kernel = GetModuleHandleW(L"kernelbase.dll")) {
            wait = reinterpret_cast<WaitFn>(reinterpret_cast<void*>(GetProcAddress(kernel, "WaitOnAddress")));
            wake = reinterpret_cast<WakeFn>(reinterpret_cast<void*>(GetProcAddress(kernel, "WakeByAddressAll")));
        }
    }
};
const AddressWaits& Waits() {
    static const AddressWaits waits;
    return waits;
}
} // namespace

void WaitAddress(const volatile void* address, const void* seen, unsigned long long size) {
    // (A second at most, so that a wake-up that got lost is no freeze.)
    if (const auto& w = Waits(); w.wait && w.wake) {
        w.wait(const_cast<volatile void*>(address), const_cast<void*>(seen), size, 1000);
    } else {
        Sleep(1);
    }
}

void WakeAddress(const volatile void* address) {
    if (const auto& w = Waits(); w.wake) {
        w.wake(const_cast<void*>(address));
    }
}
#else
void WaitAddress(const volatile void*, const void*, unsigned long long) {}
void WakeAddress(const volatile void*) {}
#endif

} // namespace Common
