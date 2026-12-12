/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The PC loader models the entire prepared image as one static module.
 * Publish the snapshot before launching any guest threads. Retain all
 * ranges for address lookup even when the guest ABI can report only four. */
#include "guest_tls.h"
#define MODULE_ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
enum { MODULE_MAX_RANGES=64, MODULE_INFO_SLOTS=4 };
typedef struct { uint64_t address; uint32_t size; int32_t prot; } GuestSegmentInfo;
typedef struct {
    uint64_t size;
    char name[256];
    GuestSegmentInfo segments[MODULE_INFO_SLOTS];
    uint32_t segment_count;
    uint8_t fingerprint[20];
} GuestModuleInfo;
_Static_assert(sizeof(GuestModuleInfo)==352,"OrbisKernelModuleInfo layout");
_Static_assert(offsetof(GuestModuleInfo,segments)==264,"module segments offset");
/* Extended address lookup uses a distinct record, not GuestModuleInfo.
 * ABI reference: shadPS4 547a7f54 src/core/kernel/dynlib.h, OrbisKernelModuleInfoEx.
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
    uint32_t segment_count,ref_count;
} GuestModuleEx;
_Static_assert(sizeof(GuestModuleEx)==424,"extended module ABI");
_Static_assert(offsetof(GuestModuleEx,tls_init)==272,"module TLS template offset");
_Static_assert(offsetof(GuestModuleEx,segments)==352,"extended segments offset");
_Static_assert(offsetof(GuestModuleEx,segment_count)==416,"extended segment count");
_Static_assert(offsetof(GuestModuleEx,ref_count)==420,"extended reference count");
static struct {
    GuestSegmentInfo ranges[MODULE_MAX_RANGES];
    uint32_t count;
    GuestModuleInfo info;
    GuestModuleEx extended;
} main_image;

static int register_main_ranges(unsigned char *base,const uint64_t (*segments)[3],uint64_t count,
                                const void *initial,uint64_t filesz,uint64_t memsz,uint64_t align) {
    size_t offset_tls,allocation,alignment;
    memset(&main_image,0,sizeof(main_image));
    if (!base || !segments || !count || count>MODULE_MAX_RANGES ||
        !tlou_tls_layout(filesz,memsz,align,&offset_tls,&allocation,&alignment)) return 0;
    int template_found=!filesz;
    uintptr_t start=(uintptr_t)base;
    for (uint64_t i=0;i<count;++i) {
        uint64_t offset=segments[i][0], size=segments[i][1], flags=segments[i][2];
        if (!size) continue;
        if (flags>7 || size>UINT32_MAX || offset>UINTPTR_MAX-start ||
            size>UINTPTR_MAX-start-offset) {
            memset(&main_image,0,sizeof(main_image));
            return 0;
        }
        GuestSegmentInfo *s=&main_image.ranges[main_image.count++];
        s->address=start+offset;
        s->size=(uint32_t)size;
        if ((uintptr_t)initial>=s->address && filesz<=size &&
            (uintptr_t)initial-s->address<=size-filesz) template_found=1;
        /* ELF X/W/R (1/2/4) to guest CPU R/W/X (1/2/4). */
        s->prot=(flags&4 ? 1 : 0)|(flags&2 ? 2 : 0)|(flags&1 ? 4 : 0);
    }
    if (!main_image.count || !template_found) {
        memset(&main_image,0,sizeof(main_image));
        return 0;
    }
    GuestModuleInfo *info=&main_image.info;
    info->size=sizeof(*info);
    memcpy(info->name,"eboot.bin",sizeof("eboot.bin"));
    for (int exec=1;exec>=0;--exec) {
        for (uint32_t i=0;i<main_image.count && info->segment_count<MODULE_INFO_SLOTS;++i) {
            const GuestSegmentInfo *s=&main_image.ranges[i];
            if (!!(s->prot&4)==exec) info->segments[info->segment_count++]=*s;
        }
    }
    GuestModuleEx *ex=&main_image.extended;
    ex->size=sizeof(*ex);
    memcpy(ex->name,info->name,sizeof(ex->name));
    memcpy(ex->segments,info->segments,sizeof(ex->segments));
    ex->segment_count=info->segment_count;
    ex->ref_count=1; /* One static image, no dynamic references. */
    if (memsz) {
        ex->tls_index=1;
        if (filesz) ex->tls_init=(uintptr_t)initial;
        ex->tls_filesz=(uint32_t)filesz;
        ex->tls_memsz=(uint32_t)memsz;
        ex->tls_offset=(uint32_t)offset_tls;
        ex->tls_align=align ? (uint32_t)align : 16;
    }
    return 1;
}
void runtime_set_main_module(unsigned char *base,const uint64_t (*segments)[3],uint64_t count) {
    const void *initial;
    uint64_t filesz,memsz,align;
    runtime_get_main_tls(&initial,&filesz,&memsz,&align);
    register_main_ranges(base,segments,count,initial,filesz,memsz,align);
}

/* shadPS4 547a7f54 process.cpp and dynlib.cpp use selector 1 for text,
 * 2 for data. The prepared format retains ELF permissions, not section
 * names. Classify non-executable readable or writable ranges as data. */
static ABI int32_t module_info_from_addr(uint64_t address,int32_t flags,GuestModuleEx *out) {
    if (!out) return MODULE_ERR(14);
    if (out->size!=sizeof(*out)) return MODULE_ERR(22);
    if (flags!=1 && flags!=2) return MODULE_ERR(22);
    for (uint32_t i=0;i<main_image.count;i++) {
        const GuestSegmentInfo *s=&main_image.ranges[i];
        if (!s->prot || ((s->prot&4) ? 1 : 2)!=flags) continue;
        if (address>=s->address && address-s->address<s->size) {
            memcpy(out,&main_image.extended,sizeof(*out));
            return 0;
        }
    }
    return MODULE_ERR(3);
}

/* Unlike the address lookup, the predicate consumes the supplied record.
 * The count is guest-provided. Subtraction avoids wrapping the range end. */
static ABI int32_t elf_phdr_match_addr(const GuestModuleEx *info,uint64_t address) {
    if (!info) return 0;
    for (uint32_t i=0;i<MODULE_INFO_SLOTS && i<info->segment_count;i++) {
        const GuestSegmentInfo *s=&info->segments[i];
        if ((s->prot&4) && address>=s->address && address-s->address<s->size) return 1;
    }
    return 0;
}
static ABI int32_t module_list(int32_t *handles,uint64_t capacity,uint64_t *count) {
    if (!handles || !count) return MODULE_ERR(14);
    if (!main_image.count) return MODULE_ERR(3);
    if (!capacity) return MODULE_ERR(12);
    handles[0]=0;
    *count=1;
    return 0;
}
static ABI int32_t module_info(int32_t handle,GuestModuleInfo *info) {
    if (!info) return MODULE_ERR(14);
    if (info->size!=sizeof(*info)) return MODULE_ERR(22);
    if (handle || !main_image.count) return MODULE_ERR(3);
    memcpy(info,&main_image.info,sizeof(*info));
    return 0;
}
#undef MODULE_ERR
