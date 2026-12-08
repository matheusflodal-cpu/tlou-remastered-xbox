// SPDX-License-Identifier: GPL-2.0-or-later
// MSVC-only scoped SEH bridge for the memory diagnostic. Build #19's
// clang-cl C functions emitted no exception handler in their x64 unwind
// metadata; keep the guest runtime unchanged and compile this bridge with
// native MSVC SEH. No C++ objects requiring destruction in __try functions.
#include <windows.h>
#include <stdint.h>

extern "C" int runtime_memory_handle_commit_fault(uintptr_t address, int access);

static LONG fault_filter(EXCEPTION_POINTERS* exception, uintptr_t start,
                         volatile unsigned* faults) {
    const EXCEPTION_RECORD* record = exception->ExceptionRecord;
    if (record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
        record->NumberParameters < 2 || *faults >= 1)
        return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at = static_cast<uintptr_t>(record->ExceptionInformation[1]);
    const ULONG_PTR access = record->ExceptionInformation[0];
    if (at < start || at - start >= 16384 || (access != 0 && access != 1))
        return EXCEPTION_CONTINUE_SEARCH;
    if (!runtime_memory_handle_commit_fault(at, static_cast<int>(access)))
        return EXCEPTION_CONTINUE_SEARCH;
    ++*faults;
    return EXCEPTION_CONTINUE_EXECUTION;
}

extern "C" __declspec(noinline) int smoke_fault_store(void* base, uint32_t value) {
    volatile unsigned faults = 0;
    __try {
        *static_cast<volatile uint32_t*>(base) = value;
    } __except(fault_filter(GetExceptionInformation(), reinterpret_cast<uintptr_t>(base), &faults)) {
        return 0;
    }
    return faults == 1;
}

extern "C" __declspec(noinline) int smoke_fault_load(void* base, uint32_t* value) {
    volatile unsigned faults = 0;
    __try {
        *value = *static_cast<volatile uint32_t*>(base);
    } __except(fault_filter(GetExceptionInformation(), reinterpret_cast<uintptr_t>(base), &faults)) {
        return 0;
    }
    return faults == 1;
}
