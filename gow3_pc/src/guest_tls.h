/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Static TCB/TLS layout and lazy linked-module TLS from the original TLOU
 * runtime_thread.c and runtime.c. Shared with the Xbox host bring-up. */
#ifndef TLOU_GUEST_TLS_H
#define TLOU_GUEST_TLS_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include "boot_tables.h"
#define TLOU_TLS_MODULES 8
typedef struct { const void *data; uint64_t filesz,memsz; } TlouTlsModule;

/* Keep the negative offset encoded in TLS accesses. Insert any padding
 * needed by the TCB's 64-bit words before the guest template. */
static inline size_t tlou_tcb_offset(size_t offset) {
    return (offset+7)&~(size_t)7;
}
static inline int tlou_tls_layout(uint64_t filesz,uint64_t memsz,uint64_t align,
                                  size_t *offset,size_t *allocation,size_t *alignment) {
    if(!align) align=16;
    if(filesz>memsz || memsz>1024*1024 || align>4096 || (align&(align-1))) return 0;
    *offset=(size_t)((memsz+align-1)&~(align-1));
    *alignment=align<64?64:(size_t)align;
    *allocation=(tlou_tcb_offset(*offset)+256+*alignment-1)&~(*alignment-1);
    return 1;
}
static inline uint64_t *tlou_tls_init(unsigned char *block,size_t offset,
        const void *data,size_t filesz,uint64_t *dtv,void *thread) {
    size_t tcb_offset=tlou_tcb_offset(offset);
    memset(block,0,tcb_offset+256);
    if(filesz) memcpy(block+(tcb_offset-offset),data,filesz);
    uint64_t *tcb=(uint64_t *)(block+tcb_offset);
    tcb[0]=(uintptr_t)tcb;
    tcb[1]=(uintptr_t)dtv;
    tcb[2]=(uintptr_t)thread;
    return tcb;
}
static inline int tlou_tls_module_set(TlouTlsModule modules[TLOU_TLS_MODULES],
        uint64_t module,const void *data,uint64_t filesz,uint64_t memsz) {
    if(module<2 || module>=TLOU_TLS_MODULES || !data || filesz>memsz || memsz>1024*1024) return 0;
    const TlouTlsModule entry={data,filesz,memsz};
    modules[module]=entry;
    return 1;
}
static inline void *tlou_tls_module_address(const TlouTlsModule modules[TLOU_TLS_MODULES],
        unsigned char *blocks[TLOU_TLS_MODULES],const uint64_t *index) {
    if(!index || index[0]<2 || index[0]>=TLOU_TLS_MODULES ||
       !modules[index[0]].data || index[1]>=modules[index[0]].memsz) return NULL;
    unsigned char **block=&blocks[index[0]];
    if(!*block) {
        *block=(unsigned char *)calloc(1,(size_t)modules[index[0]].memsz);
        if(!*block) return NULL;
        memcpy(*block,modules[index[0]].data,(size_t)modules[index[0]].filesz);
    }
    return *block+index[1];
}
/* Original Windows TCB instruction rewrite: do not change GS base. */
static inline uint64_t tlou_patch_tcb_loads(unsigned char *image,
        const Segment *segments,uint64_t count,uint32_t displacement) {
    static const unsigned char load[]={0x65,0x48,0x8b,0x04,0x25,0,0,0,0};
    uint64_t patched=0;
    for(uint64_t s=0;s<count;++s) {
        if(!(segments[s].flags&1)||segments[s].size<sizeof(load)) continue;
        unsigned char *at=image+segments[s].address,*end=at+segments[s].size-sizeof(load);
        for(;at<=end;++at)
            if(at[0]==0x65&&!memcmp(at,load,sizeof(load))) {
                memcpy(at+5,&displacement,4); ++patched; at+=sizeof(load)-1;
            }
    }
    return patched;
}
#endif
