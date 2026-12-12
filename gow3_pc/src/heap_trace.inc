/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sceLibcHeapGetTraceInfo: preserve size (+0) and flag (+8).
 * The shadPS4 HLE reference (2042f90d, libc_internal_memory.cpp)
 * clears getSegmentInfo (+12) only and supplies the two pointers.
 * Tracing is inactive. The guest still receives persistent, writable
 * storage for the mask and 64 table entries, shared across calls. */
_Static_assert(sizeof(void *) == 8, "heap trace requires 64-bit pointers");
static uint64_t heap_trace_mask, heap_trace_table[64];
static ABI void heap_trace_info(unsigned char *info) {
    if (!info) return;
    uint32_t zero=0; void *mask=&heap_trace_mask, *table=heap_trace_table;
    memcpy(info+12,&zero,4);
    memcpy(info+16,&mask,8); memcpy(info+24,&table,8);
}
