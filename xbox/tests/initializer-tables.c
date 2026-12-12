/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Two synthetic linked modules. No payload or guest instructions. */
#include <assert.h>
#include <stdio.h>
#include "guest_tls.h"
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
static void static_tls_layout(void) {
    _Alignas(4096) unsigned char block[12288];
    const unsigned char seed[]={0xa1,0xb2,0xc3};
    uint64_t dtv[3]={0};
    unsigned cases=0;
    for (size_t a=0;a<=4096;a=a?2*a:1) {
        for (size_t size=0;size<=129;++size) {
            size_t offset,allocation,alignment;
            const size_t used=size<sizeof seed?size:sizeof seed;
            const size_t guest_align=a?a:16;
            assert(tlou_tls_layout(used,size,a,&offset,&allocation,&alignment));
            assert(offset==(size+guest_align-1)/guest_align*guest_align);
            assert(allocation<sizeof block && !(allocation%alignment));
            memset(block,0x5a,allocation+1);
            uint64_t *tcb=tlou_tls_init(block,offset,seed,used,dtv,block);
            assert(!((uintptr_t)tcb%8) && tcb[0]==(uintptr_t)tcb);
            assert(tcb[1]==(uintptr_t)dtv && tcb[2]==(uintptr_t)block && !tcb[3]);
            unsigned char *data=(unsigned char *)tcb-offset;
            assert(data>=block && !((uintptr_t)data%guest_align));
            assert((unsigned char *)tcb+256<=block+allocation && block[allocation]==0x5a);
            assert(!memcmp(data,seed,used));
            for (size_t i=used;i<offset;++i) assert(!data[i]);
            ++cases;
        }
    }
    printf("PASS: %u static TLS layouts preserve negative offsets and aligned control words\n",cases);
}
static const char *read_templates(uint64_t access,uint64_t main_size,uint64_t linked_size,
                                  uint64_t proc_offset) {
    const TlouBootHeader h={.version=5,.size=12288,.segments=3,.capabilities=1};
    const uint64_t words[]={
        proc_offset,4160,main_size,5,1,1,
        4096,8192,8192,4224,16,linked_size,2,
        0, 0,4096,6, 4096,4096,access, 8192,4096,5
    };
    Source in={(const unsigned char *)words,sizeof words};
    Segment ranges[3]={0};
    LinkedModule modules[16]={0};
    uint64_t count=0,proc=0,tls[4]={0},binding=0,kind=0;
    Reloc rel={0};
    char names[1][128]={0};
    const char *error=tlou_boot_tables_read(take,&in,&h,4096,ranges,&rel,names,
        modules,&count,tls,&proc,&binding,&kind);
    if (error) assert(!count && !proc);
    else assert(count==1 && proc==proc_offset && !in.left);
    return error;
}
static void template_permissions(void) {
    assert(!read_templates(6,3,4,4096));
    assert(!read_templates(0,0,0,64)); /* Zero-fill uses no template bytes. */
    assert(!strcmp(read_templates(0,3,0,64),"unreadable main TLS template"));
    assert(!strcmp(read_templates(0,0,4,64),"unreadable linked TLS template"));
    assert(!strcmp(read_templates(0,0,0,4096),"unreadable procparam"));
    Segment conflict[]={{0,12288,4},{4096,1,0}};
    assert(tlou_boot_readable(conflict,2,4088,8,4096));
    assert(!tlou_boot_readable(conflict,2,4088,9,4096));
    assert(!tlou_boot_readable(conflict,2,8191,1,4096));
    assert(tlou_boot_readable(conflict,2,8192,1,4096));
    assert(!tlou_boot_readable(conflict,2,UINT64_MAX-1,4,4096));
    puts("PASS: inaccessible main/linked TLS, process parameters and conflicting page permissions");
}
int main(void) {
    static_tls_layout();
    template_permissions();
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
