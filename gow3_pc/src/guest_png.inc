/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Header-only PNG reader for both runtime resolvers. ABI, color values and
 * errors cross-checked against shadPS4 547a7f54, src/core/libraries/libpng/
 * pngdec.h, pngdec_error.h and pngdec.cpp. Chunk rules: W3C PNG 3, sec. 11.
 * Like png_read_info, stop at the first IDAT header. Pixel decoding and
 * validation of the compressed stream are separate operations. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    const unsigned char *bytes;
    uint32_t length,reserved;
} GuestPngInput;
typedef struct {
    uint32_t width,height;
    uint16_t color,depth;
    uint32_t flags;
} GuestPngInfo;
_Static_assert(sizeof(GuestPngInput)==16 && offsetof(GuestPngInput,length)==8,"PNG input ABI");
_Static_assert(sizeof(GuestPngInfo)==16 && offsetof(GuestPngInfo,color)==8 &&
               offsetof(GuestPngInfo,flags)==12,"PNG output ABI");

static uint32_t guest_png_word(const unsigned char *p) {
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}
static uint32_t guest_png_crc(const unsigned char *p,size_t n) {
    uint32_t crc=UINT32_MAX;
    while (n--) {
        crc^=*p++;
        for (int bit=0;bit<8;++bit)
            crc=(crc>>1)^((crc&1) ? UINT32_C(0xedb88320) : 0);
    }
    return ~crc;
}
static uint16_t guest_png_color(unsigned type,unsigned depth) {
    if (depth!=1 && depth!=2 && depth!=4 && depth!=8 && depth!=16) return 0;
    switch (type) {
        case 0: return 2;
        case 2: return depth>=8 ? 3 : 0;
        case 3: return depth<=8 ? 4 : 0;
        case 4: return depth>=8 ? 18 : 0;
        case 6: return depth>=8 ? 19 : 0;
        default: return 0;
    }
}
static ABI int32_t guest_png_parse(const GuestPngInput *param,GuestPngInfo *out) {
    const int32_t bad=(int32_t)UINT32_C(0x80690010);
    static const unsigned char signature[]={137,80,78,71,13,10,26,10};
    if (!param) return (int32_t)UINT32_C(0x80690003);
    if (!param->bytes || !out) return (int32_t)UINT32_C(0x80690001);
    const unsigned char *p=param->bytes;
    size_t left=param->length;
    if (left<8 || memcmp(p,signature,8)) return bad;
    p+=8; left-=8;
    GuestPngInfo info={0};
    unsigned palette=0;
    while (left>=8) {
        uint32_t n=guest_png_word(p);
        const unsigned char *tag=p+4,*data=p+8;
        if (n>INT32_MAX) return bad;
        for (unsigned i=0;i<4;++i)
            if ((tag[i]<'A'||tag[i]>'Z') && (tag[i]<'a'||tag[i]>'z')) return bad;
        if (tag[2]&32) return bad;
        if (!memcmp(tag,"IDAT",4)) {
            if (!info.color || (info.color==4 && !palette)) return bad;
            memcpy(out,&info,sizeof info);
            return 0;
        }
        if (left<12 || n>left-12 || guest_png_crc(tag,4+n)!=guest_png_word(data+n)) return bad;
        if (!info.color) {
            if (memcmp(tag,"IHDR",4) || n!=13) return bad;
            info.width=guest_png_word(data);
            info.height=guest_png_word(data+4);
            info.depth=data[8];
            info.color=guest_png_color(data[9],info.depth);
            if (!info.width || info.width>INT32_MAX || !info.height || info.height>INT32_MAX ||
                !info.color || data[10] || data[11] || data[12]>1) return bad;
            info.flags=data[12];
        } else if (!memcmp(tag,"PLTE",4)) {
            if (palette || (info.flags&2) || info.color==2 || info.color==18 ||
                !n || n>768 || n%3) return bad;
            palette=n/3;
            if (info.color==4 && palette>(1u<<info.depth)) return bad;
        } else if (!memcmp(tag,"tRNS",4)) {
            if (info.flags&2) return bad;
            if (info.color==4) {
                if (!n || n>palette) return bad;
            } else {
                if (!((info.color==2 && n==2) || (info.color==3 && n==6))) return bad;
                for (unsigned i=0;i<n;i+=2)
                    if (((unsigned)data[i]*256+data[i+1])>=(1u<<info.depth)) return bad;
            }
            info.flags|=2;
        } else if (!(tag[0]&32)) {
            /* Reject duplicate IHDR, premature IEND and unknown critical chunks. */
            return bad;
        }
        p+=12+n; left-=12+n;
    }
    return bad;
}
