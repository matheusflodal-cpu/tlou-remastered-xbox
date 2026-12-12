/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Two synthetic linked modules. No payload or guest instructions. */
#include <assert.h>
#include <stdio.h>
#include "boot_tables.h"
#ifdef NDEBUG
#error Assertions must be enabled
#endif
typedef struct { const unsigned char *p; size_t left; } Source;
static size_t take(void *context,void *out,size_t n) {
    Source *in=context;
    if (n>in->left) return 0;
    memcpy(out,in->p,n);
    in->p+=n;
    in->left-=n;
    return n;
}
static const char *parse(uint64_t first,uint64_t second,uint64_t flags,size_t bytes) {
    const TlouBootHeader h={.version=5,.size=24576,.entry=0,.segments=6,.capabilities=1};
    const uint64_t words[]={
        4096,0,0,0,0,2,
        8192,8192,first,0,0,0,0,
        16384,8192,second,0,0,0,0,
        0,
        0,4096,5, 4096,4096,6,
        8192,4096,5, 12288,4096,6,
        16384,4095,flags, 20480,4096,4
    };
    Source in={(const unsigned char *)words,bytes<sizeof words?bytes:sizeof words};
    Segment ranges[6]={0};
    LinkedModule modules[16]={0};
    uint64_t count=0,proc=0,tls[4]={0},binding=0,kind=0;
    Reloc rel={0};
    char names[1][128]={0};
    const char *error=tlou_boot_tables_read(take,&in,&h,4096,ranges,&rel,names,
        modules,&count,tls,&proc,&binding,&kind);
    if (error) assert(!count && !proc);
    else assert(!in.left && count==2 && proc==4096 &&
                modules[0].init==first && modules[1].init==second);
    return error;
}
int main(void) {
    Segment overlapping[]={{0,8192,5},{4096,4096,4}};
    assert(tlou_boot_executable(overlapping,2,4095));
    assert(!tlou_boot_executable(overlapping,2,4096));
    assert(!tlou_boot_executable(overlapping,2,UINT64_MAX));
    assert(!parse(8192,16384,5,SIZE_MAX));
    assert(!parse(12287,20478,1,SIZE_MAX));
    assert(parse(8192,20480,5,SIZE_MAX));
    assert(parse(12288,16384,5,SIZE_MAX));
    assert(parse(8192,20479,5,SIZE_MAX));
    assert(parse(8192,8192,5,SIZE_MAX));
    for (unsigned flags=0;flags<=7;++flags) {
        const char *error=parse(8192,16384,flags,SIZE_MAX);
        assert(!!error==!(flags&1));
    }
    for (size_t n=0;n<(6+14+1+18)*8;++n) assert(parse(8192,16384,5,n));
    for (uint64_t i=0;i<8192;++i) {
        assert(!!parse(8192+i,16384,5,SIZE_MAX)==(i>=4096));
        assert(!!parse(8192,16384+i,5,SIZE_MAX)==(i>=4095));
    }
    puts("PASS: both linked initializer ranges, 16384 addresses, 312 truncated tables");
    return 0;
}
