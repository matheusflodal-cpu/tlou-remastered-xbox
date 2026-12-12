/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "main_module.inc"
/* Extended address lookup uses a distinct record, not GuestModuleInfo.
 * ABI reference: shadPS4 src/core/module.h, OrbisKernelModuleInfoEx.
 * G3PROBE5 carries no EH frame records, fingerprint or main init/fini
 * addresses. Do not substitute the linked libc initializer for main init. */
typedef struct {
    uint64_t size;
    char name[256];
    int32_t id;
    uint32_t tls_index;
    uint64_t tls_init;
    uint32_t tls_filesz,tls_memsz,tls_offset,tls_align;
    uint64_t init,fini,reserved[2],eh_header,eh_frame;
    uint32_t eh_header_size,eh_frame_size;
    GuestSegmentInfo segments[MODULE_INFO_SLOTS];
    uint32_t segment_count;
} GuestModuleEx;
_Static_assert(sizeof(GuestModuleEx)==424,"extended module ABI");
_Static_assert(offsetof(GuestModuleEx,tls_init)==272,"module TLS template offset");
_Static_assert(offsetof(GuestModuleEx,segments)==352,"extended segments offset");
static GuestModuleEx main_extended;

int tlou_boot_register_main(unsigned char *base,uint64_t size,const Segment *segments,
                            uint64_t count,const uint64_t tls[4]) {
    uint64_t rows[MODULE_MAX_RANGES][3];
    size_t offset,allocation,alignment;
    runtime_set_main_module(NULL,NULL,0);
    memset(&main_extended,0,sizeof(main_extended));
    if (!base || !size || !segments || !count || count>MODULE_MAX_RANGES || !tls ||
        size>UINTPTR_MAX-(uintptr_t)base) return 0;
    for (uint64_t i=0;i<count;++i) {
        const Segment *s=&segments[i];
        if (s->address>size || s->size>size-s->address) return 0;
        rows[i][0]=s->address;
        rows[i][1]=s->size;
        rows[i][2]=s->flags;
    }
    if (!tlou_tls_layout(tls[1],tls[2],tls[3],&offset,&allocation,&alignment) ||
        tls[0]>size || (tls[1] && !tlou_boot_mapped(segments,count,tls[0],tls[1]))) return 0;
    runtime_set_main_module(base,rows,count);
    if (!main_image.count) return 0;
    main_extended.size=sizeof(main_extended);
    memcpy(main_extended.name,main_image.info.name,sizeof(main_extended.name));
    memcpy(main_extended.segments,main_image.info.segments,sizeof(main_extended.segments));
    main_extended.segment_count=main_image.info.segment_count;
    if (tls[2]) {
        main_extended.tls_index=1;
        if (tls[1]) main_extended.tls_init=(uintptr_t)base+tls[0];
        main_extended.tls_filesz=(uint32_t)tls[1];
        main_extended.tls_memsz=(uint32_t)tls[2];
        main_extended.tls_offset=(uint32_t)offset;
        main_extended.tls_align=tls[3] ? (uint32_t)tls[3] : 16;
    }
    return 1;
}
static ABI int32_t packaged_module_at(uint64_t address,int32_t flags,GuestModuleEx *info) {
    if (!info) return (int32_t)UINT32_C(0x8002000e);
    if (flags<0 || flags>=3 || info->size!=sizeof(*info)) return (int32_t)UINT32_C(0x80020016);
    for (uint32_t i=0;i<main_image.count;++i) {
        const GuestSegmentInfo *s=&main_image.ranges[i];
        if (address>=s->address && address-s->address<s->size) {
            memcpy(info,&main_extended,sizeof(*info));
            return 0;
        }
    }
    return (int32_t)UINT32_C(0x80020003);
}
