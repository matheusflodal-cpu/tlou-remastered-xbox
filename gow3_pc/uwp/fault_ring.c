#ifdef GOW3_UWP
#include "fault_ring.h"
#include "uwp_platform.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ENTRIES 4096u
typedef struct { uint64_t next, pad[7]; RingEntry entries[ENTRIES]; } Ring;
static Ring *ring;
void uwp_log_flush(void); /* uwp_entry.c */

static void on_abort(int signal_number) {
    (void)signal_number;
    void *frames[24];
    const USHORT count = CaptureStackBackTrace(0, 24, frames, NULL);
    printf("UWP: abort() called, thread %lu, from", GetCurrentThreadId());
    for (USHORT i = 0; i < count; ++i) {
        HMODULE module = NULL; char name[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)frames[i], &module);
        if (module) GetModuleFileNameA(module, name, sizeof(name));
        const char *base = strrchr(name, '\\');
        printf(" %s+0x%llx", base ? base + 1 : name, (unsigned long long)((uintptr_t)frames[i] - (uintptr_t)module));
    }
    puts("");
    fault_ring_note("abort", 0);
    uwp_log_flush();
}

void fault_ring_open(void) {
    signal(SIGABRT, on_abort);
    const char *dir = getenv("GOW3_GPU_USER_DIR");
    if (!dir) return;
    char path[600]; wchar_t wide[600];
    snprintf(path, sizeof(path), "%s\\faults.bin", dir);
    for (char *c = path; *c; ++c) if (*c == '/') *c = '\\';
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 600)) return;
    HANDLE file = CreateFile2(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, OPEN_ALWAYS, NULL);
    if (file == INVALID_HANDLE_VALUE) { printf("Flight recorder: no file, error %lu\n", GetLastError()); return; }
    HANDLE section = CreateFileMapping2(file, NULL, 0, PAGE_READWRITE, 0, sizeof(Ring), NULL, NULL, 0);
    Ring *view = section ? MapViewOfFile3(section, GetCurrentProcess(), NULL, 0, sizeof(Ring), 0, PAGE_READWRITE, NULL, 0) : NULL;
    if (!view) { printf("Flight recorder: not mapped, error %lu\n", GetLastError()); return; }
    if (view->next) {
        static const char *const states[] = {"NOT FINISHED", "committed", "gpu", "other", "note"};
        const uint64_t end = view->next, count = end < 48 ? end : 48;
        printf("Flight recorder: the previous run saw %llu events; the last ones:\n", (unsigned long long)end);
        const uint64_t last = view->entries[(end - 1) % ENTRIES].tick;
        for (uint64_t i = end - count; i < end; ++i) {
            const RingEntry *e = &view->entries[i % ENTRIES];
            if (e->state == RING_NOTE) { printf("  -%llu ms thread %u: %.20s %#llx rsp %#llx\n", (unsigned long long)(last - e->tick), e->thread, e->note, (unsigned long long)e->address, (unsigned long long)e->rsp); continue; }
            printf("  -%llu ms thread %u: %08x access %u at %#llx, rip %#llx (runtime+%#llx), rsp %#llx (stack %#llx-%#llx, %u KiB below), %s\n",
                   (unsigned long long)(last - e->tick), e->thread, e->code, e->access, (unsigned long long)e->address,
                   (unsigned long long)e->rip, (unsigned long long)(e->rip - (uintptr_t)gow3_uwp_self_module()), (unsigned long long)e->rsp,
                   (unsigned long long)e->limit, (unsigned long long)e->base, e->below, states[e->state > 4 ? 3 : e->state]);
        }
        /* Exceptions whose handler never returned, by thread: the crash is one of them. */
        for (uint64_t i = end > ENTRIES ? end - ENTRIES : 0; i + count < end; ++i) {
            const RingEntry *e = &view->entries[i % ENTRIES];
            if (e->state == RING_ENTERED) printf("  unfinished, -%llu ms thread %u: %08x at %#llx, rip %#llx, rsp %#llx\n",
                (unsigned long long)(last - e->tick), e->thread, e->code, (unsigned long long)e->address, (unsigned long long)e->rip, (unsigned long long)e->rsp);
        }
    }
    memset(view, 0, sizeof(*view));
    ring = view;
}
static RingEntry *take(void) {
    RingEntry *e = &ring->entries[__atomic_fetch_add(&ring->next, 1, __ATOMIC_RELAXED) % ENTRIES];
    memset(e, 0, sizeof(*e));
    e->tick = GetTickCount64(); e->thread = GetCurrentThreadId();
    return e;
}
RingEntry *fault_ring_enter(const EXCEPTION_POINTERS *info) {
    static RingEntry none;
    if (!ring) return &none;
    RingEntry *e = take();
    const EXCEPTION_RECORD *r = info->ExceptionRecord;
    const NT_TIB *tib = (const NT_TIB *)NtCurrentTeb();
    e->rip = info->ContextRecord->Rip; e->rsp = info->ContextRecord->Rsp; e->code = r->ExceptionCode;
    e->limit = (uintptr_t)tib->StackLimit; e->base = (uintptr_t)tib->StackBase;
    if (r->NumberParameters >= 2) { e->access = (uint8_t)r->ExceptionInformation[0]; e->address = r->ExceptionInformation[1]; }
    MEMORY_BASIC_INFORMATION m;
    uintptr_t at = (uintptr_t)e->rsp & ~(uintptr_t)4095;
    while (e->below < 256 && VirtualQuery((void *)at, &m, sizeof(m)) && m.State == MEM_COMMIT) { e->below += 16; at -= 16384; }
    return e;
}
void fault_ring_note(const char *what, uint64_t value) {
    if (!ring) return;
    RingEntry *e = take();
    e->state = RING_NOTE; e->address = value; e->rsp = (uintptr_t)__builtin_frame_address(0);
    strncpy(e->note, what, sizeof(e->note));
}
#endif
