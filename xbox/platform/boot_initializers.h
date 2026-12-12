/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_BOOT_INITIALIZERS_H
#define TLOU_BOOT_INITIALIZERS_H
#include "../../gow3_pc/src/boot_tables.h"

/* The parent retains this plan and the mapped image until the terminal
 * worker exits. Keep the targets in link order, not address order. */
typedef struct {
    uint64_t count;
    struct { uint64_t offset; void *entry; } targets[16];
} TlouInitPlan;

static inline int tlou_boot_plan(TlouInitPlan *plan,unsigned char *image,uint64_t size,
        const Segment *segments,uint64_t ns,const LinkedModule *modules,uint64_t count) {
    plan->count=0;
    if (!image || !segments || !modules || !count || count>16) return 0;
    for (uint64_t i=0;i<count;++i) {
        uint64_t offset=modules[i].init;
        if (offset>=size || !tlou_boot_executable(segments,ns,offset)) return 0;
        plan->targets[i].offset=offset;
        plan->targets[i].entry=image+offset;
    }
    plan->count=count;
    return 1;
}
#endif
