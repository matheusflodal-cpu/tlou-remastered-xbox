/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Linux x86-64, run from repository root:
 * cc -std=gnu11 -Igow3_pc -Igow3_pc/src -ffunction-sections -fdata-sections \
 *   xbox/tests/heap-trace.c gow3_pc/src/runtime.c -Wl,--gc-sections -o /tmp/heap-trace
 * /tmp/heap-trace
 * runtime.c supplies the PC symbol table. Only this translation unit uses
 * the UWP startup resolver. No guest binary or Windows SDK required. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "boot_tables.h"
#ifdef NDEBUG
#error "This test requires assertions"
#endif
#define TLOU_UWP 1
static void tlou_boot_checkpoint(const char *message) {
    fprintf(stderr, "Unexpected checkpoint: %s\n", message);
    abort();
}
#include "startup_imports.inc"

typedef void (ABI *TraceInfo)(unsigned char *);
int main(void) {
    const char *nid = "NWtTN10cJzE#libSceLibcInternalExt";
    const char *symbol = runtime_symbol(nid);
    assert(symbol && !strcmp(symbol, "sceLibcHeapGetTraceInfo"));
    assert(!startup_import(nid, 1));
    assert(!startup_import("NWtTN10cJzE#libSceLibcInternal", 0));
    assert(!startup_import("NWtTN10cJzF#libSceLibcInternalExt", 0));
    /* Use the production relocation helpers on a small synthetic image. */
    static const char names[674][128] = {[673] = "NWtTN10cJzE#libSceLibcInternalExt"};
    static const uint64_t empty[674] = {0};
    unsigned char image[16] = {0};
    Reloc r = {.target = 4, .kind = 2, .value = 673};
    uintptr_t value, slot;
    int resolved;
    assert(!tlou_boot_reloc_resolve(&r, (uintptr_t)image, 0x1000, 0x10000, 4096,
        NULL, 0, names, empty, empty, 1, startup_import, &value, &resolved));
    assert(!resolved && value == 0x10000 + 4096 * 673);
    r.kind = 1;
    assert(!tlou_boot_reloc_resolve(&r, (uintptr_t)image, 0x1000, 0x10000, 4096,
        NULL, 0, names, empty, empty, 1, startup_import, &value, &resolved));
    assert(resolved && value == startup_import(nid, 0));
    tlou_boot_reloc_write(image, &r, value);
    memcpy(&slot, image + r.target, sizeof slot);
    assert(slot == value);
    TraceInfo volatile get = (TraceInfo)slot;
    assert(get);
    get(NULL);
    /* Unaligned output with guard bytes and caller-owned size and flag. */
    unsigned char raw[34], *info = raw + 1;
    uint64_t size = 32, observed;
    uint32_t flag, segment;
    uint64_t *mask = NULL, *table = NULL;
    for (int pass = 0; pass < 2; ++pass) {
        memset(raw, 0xa5, sizeof raw);
        memcpy(info, &size, 8);
        uint32_t input = pass ? UINT32_C(0x80550201) : 0;
        memcpy(info + 8, &input, 4);
        get(info);
        assert(raw[0] == 0xa5 && raw[33] == 0xa5);
        memcpy(&observed, info, 8);
        memcpy(&flag, info + 8, 4);
        memcpy(&segment, info + 12, 4);
        assert(observed == size && flag == input && segment == 0);
        uint64_t *m, *t;
        memcpy(&m, info + 16, 8);
        memcpy(&t, info + 24, 8);
        assert(m && t && m != t);
        if (!pass) {
            mask = m;
            table = t;
            assert(!*mask);
            for (int i = 0; i < 64; ++i) assert(!table[i]);
            *mask = 7;
            table[63] = 99;
        } else {
            assert(m == mask && t == table);
            assert(*m == 7 && t[63] == 99);
            *m = t[63] = 0;
        }
    }
    puts("PASS: heap trace NID, function scope, layout and storage lifetime");
    return 0;
}
