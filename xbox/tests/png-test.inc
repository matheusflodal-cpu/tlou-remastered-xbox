/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Build original one-pixel PNG streams with zlib as an independent CRC
 * and compression implementation. The packaged reader does not link zlib. */
#include <assert.h>
#include <sys/mman.h>
#include <unistd.h>
#include <zlib.h>
#ifdef NDEBUG
#error Assertions must be enabled
#endif
typedef int32_t (ABI *PngParser)(const GuestPngInput *,GuestPngInfo *);
static void png_test_word(unsigned char *p,uint32_t value) {
    for (int i=3;i>=0;--i) { p[i]=(unsigned char)value; value>>=8; }
}
static size_t png_test_chunk(unsigned char *p,const char *tag,const unsigned char *data,unsigned n) {
    png_test_word(p,n);
    memcpy(p+4,tag,4);
    if (n) memcpy(p+8,data,n);
    png_test_word(p+8+n,(uint32_t)crc32(0,p+4,4+n));
    return 12+n;
}
static size_t png_test_build(unsigned char *p,unsigned type,unsigned depth,unsigned flags,size_t *header) {
    const unsigned char sig[]={137,80,78,71,13,10,26,10};
    unsigned char ihdr[13]={0,0,0,1,0,0,0,1,(unsigned char)depth,(unsigned char)type,0,0,flags&1};
    const unsigned char zeros[9]={0};
    memcpy(p,sig,8);
    size_t n=8+png_test_chunk(p+8,"IHDR",ihdr,13);
    n+=png_test_chunk(p+n,"tEXt",(const unsigned char *)"key\0test",8);
    if (type==3) n+=png_test_chunk(p+n,"PLTE",zeros,3);
    if (flags&2) n+=png_test_chunk(p+n,"tRNS",zeros,type==3 ? 1 : type==0 ? 2 : 6);
    *header=n+8;
    unsigned channels=type==6 ? 4 : type==4 ? 2 : type==2 ? 3 : 1;
    unsigned char compressed[64];
    uLongf len=sizeof compressed;
    assert(compress(compressed,&len,zeros,1+(channels*depth+7)/8)==Z_OK);
    n+=png_test_chunk(p+n,"IDAT",compressed,(unsigned)len);
    return n+png_test_chunk(p+n,"IEND",NULL,0);
}
static void png_bad(PngParser parse,const unsigned char *p,size_t n) {
    GuestPngInfo out,before;
    memset(&before,0x5a,sizeof before);
    out=before;
    assert((uint32_t)parse(&(GuestPngInput){p,(uint32_t)n,0},&out)==0x80690010u);
    assert(!memcmp(&out,&before,sizeof out));
}
static void png_test(PngParser parse) {
    const struct { unsigned type,color; } formats[]={
        {0,2},{2,3},{3,4},{4,18},{6,19}
    };
    unsigned char bytes[256];
    long page=sysconf(_SC_PAGESIZE);
    assert(page>=(long)sizeof bytes);
    unsigned char *map=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(map!=MAP_FAILED && !mprotect(map+page,page,PROT_NONE));
    size_t header=0;
    unsigned valid=0,truncated=0;
    GuestPngInfo out;
    assert((uint32_t)parse(NULL,&out)==0x80690003u);
    assert((uint32_t)parse(&(GuestPngInput){0},&out)==0x80690001u);
    assert((uint32_t)parse(&(GuestPngInput){bytes,8,0},NULL)==0x80690001u);
    for (unsigned i=0;i<sizeof formats/sizeof *formats;++i) {
        unsigned type=formats[i].type;
        for (unsigned depth=1;depth<=16;depth*=2) {
            for (unsigned flags=0;flags<4;++flags) {
                size_t n=png_test_build(bytes,type,depth,flags,&header);
                if ((type==3 && depth==16) || (type!=0 && type!=3 && depth<8) ||
                    (type>=4 && (flags&2))) {
                    png_bad(parse,bytes,n);
                    continue;
                }
                ++valid;
                for (size_t k=0;k<header;++k) {
                    unsigned char *end=map+page-k;
                    memcpy(end,bytes,k);
                    png_bad(parse,end,k);
                    ++truncated;
                }
                const GuestPngInfo expected={1,1,formats[i].color,depth,flags};
                for (size_t k=header;k<=n;++k) {
                    unsigned char *end=map+page-k;
                    memcpy(end,bytes,k);
                    struct { uint64_t left; GuestPngInfo info; uint64_t right; } result={0};
                    result.left=result.right=UINT64_MAX;
                    assert(!parse(&(GuestPngInput){end,(uint32_t)k,0},&result.info));
                    assert(result.left==UINT64_MAX && result.right==UINT64_MAX);
                    assert(!memcmp(&result.info,&expected,sizeof expected));
                }
            }
        }
    }
    assert(valid==52);
    assert(!munmap(map,2*page));
    size_t n=png_test_build(bytes,3,1,2,&header);
    bytes[0]^=1; png_bad(parse,bytes,n); bytes[0]^=1;
    bytes[29]^=1; png_bad(parse,bytes,n); bytes[29]^=1;
    png_test_word(bytes+8,UINT32_MAX); png_bad(parse,bytes,n);
    n=png_test_build(bytes,3,1,2,&header);
    /* Remove PLTE, leaving a tRNS with no palette. */
    memmove(bytes+53,bytes+68,n-68);
    png_bad(parse,bytes,n-15);
    n=png_test_build(bytes,2,8,0,&header);
    unsigned char ihdr[13]={0,0,1,65,0,0,0,73,8,2,0,0,0};
    png_test_chunk(bytes+8,"IHDR",ihdr,13);
    assert(!parse(&(GuestPngInput){bytes,(uint32_t)header,0},&out));
    assert(out.width==321 && out.height==73);
    for (unsigned i=0;i<13;++i) {
        unsigned char saved=ihdr[i];
        if (i==0 || i==4) ihdr[i]=128;
        else if (i==8 || i==9 || i>=10) ihdr[i]=7;
        else continue;
        png_test_chunk(bytes+8,"IHDR",ihdr,13);
        png_bad(parse,bytes,n);
        ihdr[i]=saved;
    }
    printf("PASS: 208 PNG header, %u real zlib streams, %u guard-page truncations and invalid metadata\n",
           valid,truncated);
}
