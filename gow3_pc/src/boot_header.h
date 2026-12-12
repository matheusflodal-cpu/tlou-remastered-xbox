/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared initial prepared-image header parser. Does not load game code.
 * G3PROBE1..5 use little-endian 64-bit values after their 8-byte magic.
 * Remaining module/segment/relocation tables are validated by the loader. */
#ifndef TLOU_BOOT_HEADER_H
#define TLOU_BOOT_HEADER_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    unsigned version;
    uint64_t size,entry,segments,relocs,imports,capabilities;
} TlouBootHeader;
typedef size_t (*TlouBootRead)(void *context,void *dest,size_t bytes);
enum { TLOU_BOOT_OK=0,TLOU_BOOT_TRUNCATED,TLOU_BOOT_MAGIC,
       TLOU_BOOT_CAPABILITIES,TLOU_BOOT_LIMITS };
static inline int tlou_boot_u64(TlouBootRead read,void *context,uint64_t *out) {
    unsigned char bytes[8];
    if(read(context,bytes,sizeof(bytes))!=sizeof(bytes)) return 0;
    uint64_t n=0;
    for(int i=7;i>=0;--i) n=(n<<8)|bytes[i];
    *out=n;
    return 1;
}
static inline int tlou_boot_header_read(TlouBootRead read,void *context,TlouBootHeader *out) {
    TlouBootHeader h={0,0,0,0,0,0,0};
    unsigned char magic[8];
    if(read(context,magic,sizeof(magic))!=sizeof(magic)) return TLOU_BOOT_TRUNCATED;
    if(memcmp(magic,"G3PROBE",7)||magic[7]<'1'||magic[7]>'5') return TLOU_BOOT_MAGIC;
    h.version=magic[7]-'0';
    if(!tlou_boot_u64(read,context,&h.size)||!tlou_boot_u64(read,context,&h.entry)||
       !tlou_boot_u64(read,context,&h.segments)||!tlou_boot_u64(read,context,&h.relocs)||
       !tlou_boot_u64(read,context,&h.imports)||
       (h.version>=2&&!tlou_boot_u64(read,context,&h.capabilities))) return TLOU_BOOT_TRUNCATED;
    if(h.capabilities&~UINT64_C(1)) return TLOU_BOOT_CAPABILITIES;
    if(!h.size||h.size>UINT64_C(512)*1024*1024||h.entry>=h.size||
       !h.segments||h.segments>64||h.relocs>1000000||h.imports>100000)
        return TLOU_BOOT_LIMITS;
    *out=h;
    return TLOU_BOOT_OK;
}
#endif
