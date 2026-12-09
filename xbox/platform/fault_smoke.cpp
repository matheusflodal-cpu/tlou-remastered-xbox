// SPDX-License-Identifier: GPL-2.0-or-later
// MSVC-only scoped SEH bridge for the memory diagnostic. Build #19's
// clang-cl C functions emitted no exception handler in their x64 unwind
// metadata; keep the guest runtime unchanged and compile this bridge with
// native MSVC SEH. No C++ objects requiring destruction in __try functions.
#include <windows.h>
#include <stdint.h>

extern "C" int runtime_memory_handle_commit_fault(uintptr_t address, int access);
extern "C" int runtime_memory_handle_commit_fault_at(uintptr_t address, int access, int guest_code);
extern "C" uint32_t tlou_smoke_guest_store(void* address, uint32_t value);

static LONG fault_filter(EXCEPTION_POINTERS* exception, uintptr_t start,
                         volatile unsigned* faults, bool guest = false) {
    const EXCEPTION_RECORD* record = exception->ExceptionRecord;
    if (record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
        record->NumberParameters < 2 || *faults >= 1)
        return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at = static_cast<uintptr_t>(record->ExceptionInformation[1]);
    const ULONG_PTR access = record->ExceptionInformation[0];
    if (at < start || at - start >= 16384 || (access != 0 && access != 1))
        return EXCEPTION_CONTINUE_SEARCH;
    if (!(guest ? runtime_memory_handle_commit_fault_at(at, static_cast<int>(access), 1)
                : runtime_memory_handle_commit_fault(at, static_cast<int>(access))))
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

extern "C" __declspec(noinline) int smoke_fault_guest(void* base, uint32_t value) {
    volatile unsigned faults = 0;
    uint32_t result = 0;
    __try {
        result = tlou_smoke_guest_store(base, value);
    } __except(fault_filter(GetExceptionInformation(), reinterpret_cast<uintptr_t>(base), &faults, true)) {
        return 0;
    }
    return faults == 1 && result == value + 91u;
}

extern "C" int tlou_boot_call_init(void*);
extern "C" void tlou_boot_terminal_fault(DWORD, uintptr_t, uintptr_t);
static LONG boot_fault(EXCEPTION_POINTERS* info) {
    const auto* r = info->ExceptionRecord;
    const uintptr_t address = r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
        r->NumberParameters >= 2 ? r->ExceptionInformation[1] : 0;
    tlou_boot_terminal_fault(r->ExceptionCode, reinterpret_cast<uintptr_t>(r->ExceptionAddress), address);
    return EXCEPTION_EXECUTE_HANDLER;
}
extern "C" int tlou_boot_guarded_init(void* entry) {
    __try { return tlou_boot_call_init(entry); }
    __except(boot_fault(GetExceptionInformation())) { return -1; }
}
