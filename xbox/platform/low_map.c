/* SPDX-License-Identifier: GPL-2.0-or-later */
/* UWP implementation of the original loader's low-address allocation contract.
 * The desktop runtime retains its original allocator. Guest image, stacks and
 * trampolines belong below USER_MIN and must fit in PS4's 40-bit pointers. */
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#define LOW_MIN UINT64_C(0x0800000000)
#define USER_MIN UINT64_C(0x1000000000)
#define PAGE UINT64_C(16384)
#define GRAN UINT64_C(65536)
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
static SRWLOCK low_lock = SRWLOCK_INIT;
static uintptr_t low_next = LOW_MIN;

void *tlou_uwp_low_map(size_t size, int prot) {
    if (!size || size > USER_MIN - LOW_MIN || (prot & ~7) ||
        ((prot & PROT_WRITE) && (prot & PROT_EXEC))) return NULL;
    size = (size + PAGE - 1) & ~(PAGE - 1);
    DWORD protection = (prot & PROT_EXEC) ? PAGE_EXECUTE_READ :
        (prot & PROT_WRITE) ? PAGE_READWRITE :
        (prot & PROT_READ) ? PAGE_READONLY : PAGE_NOACCESS;
    AcquireSRWLockExclusive(&low_lock);
    void *result = NULL;
    while (low_next <= USER_MIN && size <= USER_MIN - low_next) {
        uintptr_t at = low_next;
        /* Round the next reservation to 64 KiB, leaving at least one
         * unmapped granularity-sized guard gap after the current mapping. */
        low_next = ((at + size + GRAN - 1) & ~(GRAN - 1)) + GRAN;
        result = VirtualAllocFromApp((void *)at, size, MEM_RESERVE | MEM_COMMIT, protection);
        if (result) {
            if ((uintptr_t)result == at) break;
            VirtualFree(result, 0, MEM_RELEASE);
            result = NULL;
            break;
        }
        /* Collisions may be skipped. Other failures (e.g. commit limit)
         * must return promptly instead of walking the entire guest window. */
        if (GetLastError() != ERROR_INVALID_ADDRESS) break;
    }
    ReleaseSRWLockExclusive(&low_lock);
    return result;
}
