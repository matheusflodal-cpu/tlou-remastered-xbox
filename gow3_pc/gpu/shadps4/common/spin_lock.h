// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>

namespace Common {

/**
 * SpinLock class
 * a lock similar to mutex that forces a thread to spin wait instead calling the
 * supervisor. Should be used on short sequences of code.
 */
class SpinLock {
public:
    SpinLock() = default;

    SpinLock(const SpinLock&) = delete;
    SpinLock& operator=(const SpinLock&) = delete;

    SpinLock(SpinLock&&) = delete;
    SpinLock& operator=(SpinLock&&) = delete;

    void lock();
    void unlock();
    [[nodiscard]] bool try_lock();

private:
    std::atomic_flag lck = ATOMIC_FLAG_INIT;
};

#ifdef GOW3_UWP
/**
 * The same interface, but who waits sleeps. The app has six hardware threads: when the system takes the
 * holder of a spin lock off its core, five spinning threads keep every core busy and it does not come
 * back for a tenth of a second and more (whole frames of 100 to 230 ms, the threads' waiting time five
 * times the frame, 29 Dec 2026).
 */
class BlockingLock {
public:
    BlockingLock() = default;

    BlockingLock(const BlockingLock&) = delete;
    BlockingLock& operator=(const BlockingLock&) = delete;

    void lock();
    void unlock();
    [[nodiscard]] bool try_lock();

    /// Waits of all these locks so far, in nanoseconds; the longest since it was last taken.
    static inline std::atomic<unsigned long long> waits{0}, waited_ns{0}, longest_ns{0};

private:
    void* state = nullptr; ///< SRWLOCK
};
#endif

/// Sleeps while the `size` bytes at `address` are those at `seen`, until WakeAddress; may return early.
/// (libc++'s std::atomic::wait polls on Windows, sleeping half as long again as it has waited already.)
void WaitAddress(const volatile void* address, const void* seen, unsigned long long size);
void WakeAddress(const volatile void* address);

template <typename T>
void WaitWhile(const std::atomic<T>& value, T seen) {
#ifdef GOW3_UWP
    WaitAddress(&value, &seen, sizeof(T));
#else
    value.wait(seen, std::memory_order_seq_cst);
#endif
}

template <typename T>
void WakeWaiting(std::atomic<T>& value) {
#ifdef GOW3_UWP
    WakeAddress(&value);
#else
    value.notify_all();
#endif
}

} // namespace Common
