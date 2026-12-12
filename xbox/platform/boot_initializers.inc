/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared by the guarded Windows worker and the Linux ABI test. */
#include <stdio.h>
#include "boot_initializers.h"

/* Keep all linked initializers inside the existing exception boundary.
 * The main executable's entry is deliberately absent from the plan. */
int tlou_boot_call_init(void *context) {
    typedef int (ABI *Init)(uint64_t,void*,void*);
    const TlouInitPlan *plan=context;
    if (!plan || !plan->count || plan->count>16) return -1;
    for (uint64_t i=0;i<plan->count;++i)
        if (!plan->targets[i].entry) return -1;
    char line[128];
    for (unsigned i=0;i<plan->count;++i) {
        snprintf(line,sizeof line,"Game module %u initializer: START offset=%llu",
                 i,(unsigned long long)plan->targets[i].offset);
        tlou_boot_checkpoint(line);
        if (!i) {
            tlou_boot_checkpoint("Module init: attaching guest thread");
            runtime_thread_attach_main();
        }
        tlou_boot_checkpoint("Module init: calling guest initializer");
        int result=((Init)plan->targets[i].entry)(0,NULL,NULL);
        snprintf(line,sizeof line,"Game module %u initializer returned %d",i,result);
        tlou_boot_checkpoint(line);
        if (result) return result;
    }
    tlou_boot_checkpoint("Module init: all linked initializers returned 0 (entry not called)");
    return 0;
}
