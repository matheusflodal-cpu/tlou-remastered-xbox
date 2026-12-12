/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Offline address conversion, shared by runtime_services and the UWP probe.
 * Guest families are 2 and 28, independent of the host's AF_INET6.
 * ABI/error reference: shadPS4 547a7f54, src/core/libraries/net/{net.cpp,
 * net_types.h,net_error.h}. POSIX errors use the guest thread's errno. */
#include <stdio.h>
#include <string.h>
static _Thread_local int32_t net_errno;
static ABI int32_t *net_errno_loc(void) { return &net_errno; }

/* Both supported execution targets are little-endian x86-64. */
static ABI uint16_t net_htons(uint16_t v) { return __builtin_bswap16(v); }
static ABI uint16_t net_ntohs(uint16_t v) { return net_htons(v); }
static ABI uint32_t net_htonl(uint32_t v) { return __builtin_bswap32(v); }
static ABI uint32_t net_ntohl(uint32_t v) { return net_htonl(v); }
static ABI uint64_t net_htonll(uint64_t v) { return __builtin_bswap64(v); }

static int inet_v4_bytes(const char *s,unsigned char *out) {
    for (unsigned i=0;i<4;++i) {
        const char *first=s;
        unsigned v=0;
        while (*s>='0' && *s<='9') {
            if (s!=first && *first=='0') return 0;
            v=10*v+(unsigned)(*s++-'0');
            if (v>255) return 0;
        }
        if (s==first) return 0;
        out[i]=(unsigned char)v;
        if (i<3 && *s++!='.') return 0;
    }
    return !*s;
}
static int inet_v6_bytes(const char *s,unsigned char *out) {
    int used=0,gap=-1;
    if (*s==':') {
        if (s[1]!=':') return 0;
        gap=0;
        s+=2;
    }
    while (*s) {
        if (used>=16) return 0;
        const char *first=s;
        unsigned v=0;
        while (*s && *s!=':' && *s!='.') {
            if (s-first>=4) return 0;
            unsigned char c=(unsigned char)*s++;
            if (c>='0' && c<='9') v=v*16+c-'0';
            else if (c>='a' && c<='f') v=v*16+c-'a'+10;
            else if (c>='A' && c<='F') v=v*16+c-'A'+10;
            else return 0;
        }
        if (s==first) return 0;
        if (*s=='.') {
            if (used>12 || !inet_v4_bytes(first,out+used)) return 0;
            used+=4;
            break;
        }
        out[used++]=(unsigned char)(v>>8);
        out[used++]=(unsigned char)v;
        if (!*s) break;
        ++s;
        if (*s==':') {
            if (gap>=0) return 0;
            gap=used;
            ++s;
        } else if (!*s) return 0;
    }
    if (gap<0) return used==16;
    if (used>=16) return 0;
    memmove(out+gap+(16-used),out+gap,(size_t)(used-gap));
    memset(out+gap,0,(size_t)(16-used));
    return 1;
}
static int inet_parse(int af,const char *src,void *dst) {
    if (!src || !dst) return -14;
    if (af!=2 && af!=28) return -47;
    unsigned char raw[16];
    if (!(af==2 ? inet_v4_bytes(src,raw) : inet_v6_bytes(src,raw))) return 0;
    memcpy(dst,raw,af==2 ? 4 : 16);
    return 1;
}
static ABI int32_t net_pton(int af,const char *src,void *dst) {
    int r=inet_parse(af,src,dst);
    if (r>=0) return r;
    net_errno=-r;
    return (int32_t)(UINT32_C(0x80410100)|(uint32_t)net_errno);
}
static ABI int32_t posix_inet_pton(int af,const char *src,void *dst) {
    int r=inet_parse(af,src,dst);
    if (r>=0) return r;
    *runtime_errno()=-r;
    return -1;
}
static void inet_format_v4(const unsigned char *p,char *s) {
    snprintf(s,16,"%u.%u.%u.%u",(unsigned)p[0],(unsigned)p[1],(unsigned)p[2],(unsigned)p[3]);
}
static void inet_format_v6(const unsigned char *p,char *s) {
    unsigned words[8];
    int best=-1,len=1,zeros=0;
    for (int i=0;i<8;++i) {
        words[i]=((unsigned)p[2*i]<<8)|p[2*i+1];
        zeros=words[i] ? 0 : zeros+1;
        if (zeros>len) { best=i+1-zeros; len=zeros; }
    }
    /* Dotted tail for mapped and IPv4-compatible addresses. */
    if (best==0 && (len==6 || (len==5 && words[5]==0xffff))) {
        const char *prefix=len==6 ? "::" : "::ffff:";
        strcpy(s,prefix);
        inet_format_v4(p+12,s+strlen(prefix));
        return;
    }
    for (int i=0;i<8;) {
        if (i==best) {
            *s++=':'; *s++=':';
            i+=len;
        } else {
            if (i && (best<0 || i!=best+len)) *s++=':';
            s+=snprintf(s,5,"%x",words[i++]);
        }
    }
    *s=0;
}
static ABI const char *net_ntop(int af,const void *src,char *dst,uint32_t size) {
    if (!src || !dst) { net_errno=14; return NULL; }
    if (af!=2 && af!=28) { net_errno=47; return NULL; }
    char text[46];
    if (af==2) inet_format_v4(src,text);
    else inet_format_v6(src,text);
    size_t n=strlen(text)+1;
    if (n>size) { net_errno=28; return NULL; }
    memcpy(dst,text,n);
    return dst;
}
