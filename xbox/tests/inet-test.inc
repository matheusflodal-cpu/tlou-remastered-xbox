/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Compare local conversions with Linux libc. Never create sockets. */
#include <arpa/inet.h>
#include <pthread.h>
#include <assert.h>
#ifdef NDEBUG
#error Assertions must be enabled
#endif
typedef int32_t (ABI *InetParse)(int,const char *,void *);
typedef const char *(ABI *InetPrint)(int,const void *,char *,uint32_t);
typedef int32_t *(ABI *NetError)(void);
typedef uint16_t (ABI *Swap16)(uint16_t);
typedef uint32_t (ABI *Swap32)(uint32_t);
typedef uint64_t (ABI *Swap64)(uint64_t);
typedef struct {
    InetParse parse,posix;
    InetPrint print;
    NetError error;
    Swap16 to16,from16;
    Swap32 to32,from32;
    Swap64 to64,from64;
} InetApi;

static void check_literal(const InetApi *api,int af,const char *s) {
    unsigned char expected[18],actual[18];
    memset(expected,0x5a,sizeof expected);
    int ok=inet_pton(af==2 ? AF_INET : AF_INET6,s,expected+1);
    assert(ok==0 || ok==1);
    for (int posix=0;posix<=1;++posix) {
        memset(actual,0x5a,sizeof actual);
        InetParse parse=posix ? api->posix : api->parse;
        assert(parse(af,s,actual+1)==ok);
        assert(!memcmp(expected,actual,sizeof actual));
    }
}
static void check_address(const InetApi *api,int af,const unsigned char *bytes) {
    char expected[46],actual[48];
    assert(inet_ntop(af==2 ? AF_INET : AF_INET6,bytes,expected,sizeof expected));
    size_t len=strlen(expected);
    memset(actual,'!',sizeof actual);
    assert(!api->print(af,bytes,actual+1,(uint32_t)len));
    assert(*api->error()==28);
    for (size_t i=0;i<sizeof actual;++i) assert(actual[i]=='!');
    assert(api->print(af,bytes,actual+1,(uint32_t)len+1)==actual+1);
    assert(actual[0]=='!' && !strcmp(expected,actual+1) && actual[len+2]=='!');
    check_literal(api,af,expected);
}
static void *inet_worker(void *arg) {
    const InetApi *api=arg;
    unsigned char raw[16];
    assert(!*api->error());
    assert((uint32_t)api->parse(2,NULL,raw)==0x8041010e && *api->error()==14);
    assert(api->posix(10,"::1",raw)==-1 && *runtime_errno()==47);
    assert(*api->error()==14);
    return arg;
}
static void inet_test(InetApi api) {
    unsigned char raw[17]={0};
    int saved=*runtime_errno();
    *runtime_errno()=7;
    assert(!*api.error());
    assert((uint32_t)api.parse(10,"::1",raw)==0x8041012f && *api.error()==47);
    assert(api.posix(2,"127.0.0.1",NULL)==-1 && *runtime_errno()==14);
    assert(!api.print(28,NULL,(char *)raw,sizeof raw) && *api.error()==14);
    assert(!api.print(10,raw,(char *)raw,sizeof raw) && *api.error()==47);
    pthread_t worker;
    void *ret=NULL;
    assert(!pthread_create(&worker,NULL,inet_worker,&api));
    assert(!pthread_join(worker,&ret) && ret==&api);
    assert(*api.error()==47 && *runtime_errno()==14);
    const char *cases[]={"","0","1.2.3","127.0.0.1","0.0.0.0","255.255.255.255","001.2.3.4",
        "256.0.0.0","1.2.3.4.","1.2.3.4:80"," 1.2.3.4","+1.2.3.4","1.2.3.4\n",
        ":","::",":::","::1","::1:","1::","1:::2","1::2::3","::FFFF:192.0.2.1",
        "::127.0.0.1","::1.02.3.4","2001:db8::dead:BEEF","fe80::1%lo","fffff::",
        "1:2:3:4:5:6:7:8","1:2:3:4:5:6:7:8:","1:2:3:4:5:6:7:8::","1:2:3:4:5:6:7",
        "1:2:3:4:5:6:7:8:9","1:2:3:4:5:6:1.2.3.4","1:2:3:4:5:6:7:1.2.3.4"};
    for (size_t i=0;i<sizeof cases/sizeof *cases;++i) {
        check_literal(&api,2,cases[i]);
        check_literal(&api,28,cases[i]);
    }
    assert(*api.error()==47 && *runtime_errno()==14);
    for (unsigned i=0;i<=65535;++i) {
        assert(api.to16(i)==htons(i) && api.from16(i)==ntohs(i));
        uint32_t v=i*UINT32_C(2654435761);
        uint64_t wide=((uint64_t)v<<32)|i;
        assert(api.to32(v)==htonl(v) && api.from32(v)==ntohl(v));
        uint64_t reversed=((uint64_t)htonl(i)<<32)|htonl(v);
        assert(api.to64(wide)==reversed && api.from64(reversed)==wide);
        memcpy(raw+1,&v,4);
        check_address(&api,2,raw+1);
        for (int k=0;k<8;++k) {
            v=v*1664525u+1013904223u;
            uint16_t word=(i&(1u<<k)) ? (uint16_t)(v>>16) : 0;
            memcpy(raw+1+k*2,&word,2);
        }
        check_address(&api,28,raw+1);
    }
    assert(api.parse(28,"::ffff:192.0.2.255",raw)==1);
    check_address(&api,28,raw);
    *api.error()=0;
    *runtime_errno()=saved;
    puts("PASS: IPv4/IPv6 vs libc, 131073 round trips, byte order, buffer bounds and thread-local errors");
}
