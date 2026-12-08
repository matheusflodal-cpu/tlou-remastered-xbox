// SPDX-License-Identifier: GPL-2.0-or-later
// Host services for the upcoming UWP memory backend. The C boundary never
// propagates C++/WinRT exceptions into the clang-cl guest runtime.
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>
#include <cstdint>
#include <cstddef>
#include <cstring>

extern "C" int tlou_uwp_memory_snapshot(uint64_t* usage, uint64_t* limit) noexcept {
    if (!usage || !limit) return 0;
    *usage = *limit = 0;
    try {
        using winrt::Windows::System::MemoryManager;
        const auto used = MemoryManager::AppMemoryUsage();
        const auto maximum = MemoryManager::AppMemoryUsageLimit();
        if (!maximum) return 0;
        *usage = used;
        *limit = maximum;
        return 1;
    } catch (...) { return 0; }
}

extern "C" int tlou_uwp_pager_thread_init(void) noexcept {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        return 1;
    } catch (...) { return 0; }
}

extern "C" void tlou_uwp_pager_thread_uninit(void) noexcept {
    winrt::uninit_apartment();
}

// The caller owns the buffer. Do not create a swap file until the memory
// backend is initialized; confine it to the package's own LocalState.
extern "C" int tlou_uwp_swap_path(char* path, size_t capacity) noexcept {
    if (!path || !capacity) return 0;
    path[0] = '\0';
    try {
        const auto folder = winrt::Windows::Storage::ApplicationData::Current().LocalFolder();
        const auto name = winrt::to_string(folder.Path()) + "\\tlou-swap.bin";
        if (name.size() >= capacity) return 0;
        std::memcpy(path, name.c_str(), name.size() + 1);
        return 1;
    } catch (...) { return 0; }
}
