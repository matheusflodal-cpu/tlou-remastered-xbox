/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Synthetic G3PROBE5 metadata, no game code. Exercise the same parser,
 * registration, resolution and relocation writes used by game_image.cpp. */
typedef struct { const unsigned char *at; size_t left; } ModuleInput;
static size_t module_read(void *context,void *out,size_t n) {
    ModuleInput *in=context;
    if (in->left<n) return 0;
    memcpy(out,in->at,n);
    in->at+=n; in->left-=n;
    return n;
}
extern void test_image_relocations(unsigned char *,const TlouBootHeader *,const Segment *,
    const Reloc *,const char (*)[128],const uint64_t *,const uint64_t *);
static void module_test(void) {
    enum { COUNT=688, NSEG=6, NREL=8, BYTES=32768 };
    static unsigned char image[BYTES];
    static const struct {
        char magic[8];
        uint64_t header[6],meta[21],ranges[NSEG][3];
        char names[COUNT][128];
        uint64_t rel[NREL][4];
    } file={
        "G3PROBE5",{BYTES,24576,NSEG,NREL,COUNT,1},
        /* Deliberately reverse address order to verify link order. */
        {64,128,8,33,32,2, 28672,4096,28672,0,0,0,0, 24592,4080,24592,0,0,0,0, 0},
        /* Executable ranges come last. A data-first truncation loses both. */
        {{0,4096,6},{4096,4096,4},{12288,4096,6},{16384,4096,4},
         {24576,4096,5},{28672,4096,1}},
        /* Slot 0 is a local fixture choice for registration. The log gives
         * indices only for pending imports, including 669 and 673. */
        {[0]="p5EcQeEeJAE#libkernel",[669]="-YTW+qXc3CQ#libkernel",
         [297]="kUpgrXIrz7Q#libkernel",[298]="IuxnUuXk6Bg#libkernel",
         [673]="NWtTN10cJzE#libSceLibcInternalExt",[685]="Fjc4-n1+y2g#libkernel",
         [687]="f7KBOafysXo#libkernel"},
        {{512,1,297,0},{520,1,298,0},{528,1,673,0},{536,1,687,0},
         {544,1,0,0},{552,2,673,9},{560,1,669,0},{568,1,685,0}}
    };
    ModuleInput input={(const unsigned char *)&file,sizeof file};
    TlouBootHeader h={0};
    Segment segments[NSEG]={0};
    Reloc rel[NREL]={0};
    LinkedModule linked[16]={0};
    static char names[COUNT][128];
    uint64_t modules=0,tls[4]={0},proc=0,bindings[COUNT]={0},kinds[COUNT]={0};
    assert(tlou_boot_header_read(module_read,&input,&h)==TLOU_BOOT_OK);
    assert(!tlou_boot_tables_read(module_read,&input,&h,4096,segments,rel,names,
        linked,&modules,tls,&proc,bindings,kinds));
    assert(!input.left && modules==2 && proc==64);
    test_image_relocations(image,&h,segments,rel,(const char (*)[128])names,bindings,kinds);
    assert(!heap_stage && !runtime_application_heap_api());
    puts("PASS: C++ relocation inventory, host/native precedence and missing data at 673");
    uintptr_t slots[NREL]={0};
    for (size_t i=0;i<NREL;++i) {
        int resolved=0;
        uintptr_t address=0;
        assert(!tlou_boot_reloc_resolve(&rel[i],(uintptr_t)image,0x1000,0x2000,4096,
            segments,NSEG,(const char (*)[128])names,bindings,kinds,1,
            tlou_boot_packaged_export,&address,&resolved));
        if (i==5) {
            /* The same NID imported as data must keep its own data trap. */
            assert(!resolved && address==0x2000+4096*673+9);
        } else if (i==6) {
            /* Missing segment ABI remains on its original function trap. */
            assert(!resolved && address==0x1000+32*669);
        } else assert(resolved && address==require_function(names[rel[i].value]));
        /* Compare the PC helper with the actual C++ loader writes. */
        memcpy(&slots[i],image+rel[i].target,sizeof slots[i]);
        assert(slots[i]==address);
    }
    typedef int32_t (ABI *Info)(int32_t,GuestModuleInfo *);
    typedef int32_t (ABI *List)(int32_t *,uint64_t,uint64_t *);
    typedef int32_t (ABI *At)(uint64_t,int32_t,GuestModuleEx *);
    typedef void (ABI *Trace)(unsigned char *);
    Info info=(Info)slots[0];
    List list=(List)slots[1];
    Trace trace=(Trace)slots[2];
    At at=(At)slots[3];
    typedef int32_t (ABI *Match)(const GuestModuleEx *,uint64_t);
    Match match=(Match)slots[7];
    assert(!tlou_boot_packaged_export("Fjc4-n1+y2g#libScePosix",0));
    assert(!tlou_boot_packaged_export("f7KBOafysXo#libScePosix",0));
    assert(!tlou_boot_packaged_export("RpQJJVKTiFM#libkernel",0)); /* unwind */
    int32_t handles[2]={-1,-1};
    uint64_t n=42;
    assert((uint32_t)list(handles,2,&n)==0x80020003u && n==42);
    assert(tlou_boot_register_main(image,h.size,segments,h.segments,tls));
    assert((uint32_t)list(NULL,1,&n)==0x8002000eu);
    assert((uint32_t)list(handles,0,&n)==0x8002000cu && handles[0]==-1);
    assert(!list(handles,2,&n) && n==1 && !handles[0] && handles[1]==-1);
    const uintptr_t base=(uintptr_t)image;
    GuestModuleInfo basic={.size=351};
    assert((uint32_t)info(0,&basic)==0x80020016u);
    basic.size=352;
    assert((uint32_t)info(1,&basic)==0x80020003u);
    assert(!info(0,&basic) && !strcmp(basic.name,"eboot.bin"));
    assert(basic.segment_count==4 && basic.segments[0].address==base+24576);
    assert(basic.segments[0].prot==5 && basic.segments[1].prot==4);
    assert(basic.segments[2].prot==3 && basic.segments[3].prot==1);
    struct { GuestModuleEx ex; uint64_t guard; } out={{.size=424},UINT64_MAX};
    assert((uint32_t)at(base-1,1,&out.ex)==0x80020003u);
    assert((uint32_t)at(base+8192,1,&out.ex)==0x80020003u); /* gap */
    assert((uint32_t)at(base+BYTES,1,&out.ex)==0x80020003u);
    assert((uint32_t)at(base,3,&out.ex)==0x80020016u);
    assert((uint32_t)at(base,1,NULL)==0x8002000eu);
    out.ex.size=352;
    assert((uint32_t)at(base,1,&out.ex)==0x80020016u);
    out.ex.size=424;
    assert((uint32_t)at(base,0,&out.ex)==0x80020016u);
    assert((uint32_t)at(base,-1,&out.ex)==0x80020016u);
    assert((uint32_t)at(base,1,&out.ex)==0x80020003u);
    assert((uint32_t)at(base+BYTES-1,2,&out.ex)==0x80020003u);
    assert(!at(base+BYTES-1,1,&out.ex));
    assert(!at(base+16384,2,&out.ex)); /* outside the four reported slots */
    assert(out.guard==UINT64_MAX && !out.ex.id && out.ex.segment_count==4);
    assert(!memcmp(out.ex.segments,basic.segments,sizeof basic.segments));
    assert(out.ex.tls_index==1 && out.ex.tls_init==base+128 && out.ex.tls_filesz==8);
    assert(out.ex.tls_memsz==33 && out.ex.tls_align==32 && out.ex.tls_offset==64);
    assert(!out.ex.init && !out.ex.eh_frame);
    assert(out.ex.ref_count==1);
    for (uint64_t i=0;i<BYTES;i++) {
        int text=i>=24576;
        int data=i<8192 || (i>=12288 && i<20480);
        assert(match(&out.ex,base+i)==text);
        assert((uint32_t)at(base+i,1,&out.ex)==(text ? 0 : 0x80020003u));
        assert((uint32_t)at(base+i,2,&out.ex)==(data ? 0 : 0x80020003u));
    }
    assert(!match(&out.ex,base+BYTES) && !match(NULL,base));
    GuestModuleEx custom={.segment_count=UINT32_MAX};
    custom.segments[3]=(GuestSegmentInfo){UINT64_MAX-7,8,5};
    assert(match(&custom,UINT64_MAX) && !match(&custom,0));
    assert(!match(&custom,base+24576)); /* use the supplied record */
    custom.segment_count=3;
    assert(!match(&custom,UINT64_MAX));
    custom.segment_count=4;
    custom.segments[3].size=0;
    assert(!match(&custom,UINT64_MAX-7));
    assert(out.guard==UINT64_MAX);
    /* Both function pointers are read back from the relocated image. */
    initializer_test(image,&h,segments,linked,modules,slots[4],slots[2]);
    void **registered=runtime_application_heap_api();
    assert(registered && heap_stage==4);
    uint64_t trace_info[4]={32,UINT64_C(0xffffffff00000000),0,0};
    trace((unsigned char *)trace_info);
    assert(trace_info[0]==32 && !trace_info[1] && trace_info[2] && trace_info[3]);
    assert(runtime_application_heap_api()==registered && heap_stage==4);
    tls[0]=8192;
    assert(!tlou_boot_register_main(image,BYTES,segments,NSEG,tls));
    assert((uint32_t)at(base,1,&out.ex)==0x80020003u);
    tls[0]=128;
    assert(!tlou_boot_register_main(image,BYTES,segments,65,tls));
    segments[0].size=UINT64_MAX;
    assert(!tlou_boot_register_main(image,BYTES,segments,NSEG,tls));
    puts("PASS: prepared module queries, segment order, TLS, gaps and relocated import 673");
}
