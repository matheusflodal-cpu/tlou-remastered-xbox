/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The PC loader models the entire prepared image as one static module.
 * Publish the snapshot before launching any guest threads. Retain all
 * ranges for address lookup even when the guest ABI can report only four. */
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
static struct {
    GuestSegmentInfo ranges[MODULE_MAX_RANGES];
    uint32_t count;
    GuestModuleInfo info;
} main_image;

void runtime_set_main_module(unsigned char *base,const uint64_t (*segments)[3],uint64_t count) {
    memset(&main_image,0,sizeof(main_image));
    if (!base || !segments || count>MODULE_MAX_RANGES) return;
    uintptr_t start=(uintptr_t)base;
    for (uint64_t i=0;i<count;++i) {
        uint64_t offset=segments[i][0], size=segments[i][1], flags=segments[i][2];
        if (!size) continue;
        if (flags>7 || size>UINT32_MAX || offset>UINTPTR_MAX-start ||
            size>UINTPTR_MAX-start-offset) {
            memset(&main_image,0,sizeof(main_image));
            return;
        }
        GuestSegmentInfo *s=&main_image.ranges[main_image.count++];
        s->address=start+offset;
        s->size=(uint32_t)size;
        /* ELF X/W/R (1/2/4) to guest CPU R/W/X (1/2/4). */
        s->prot=(flags&4 ? 1 : 0)|(flags&2 ? 2 : 0)|(flags&1 ? 4 : 0);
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
