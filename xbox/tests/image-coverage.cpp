// SPDX-License-Identifier: GPL-2.0-or-later
// Only inert synthetic bytes. Neither the input nor the replacement is executed.
#include "../platform/image_coverage.h"
extern "C" {
#include "../../gow3_pc/src/cpu_check.h"
}
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#ifdef NDEBUG
#error Assertions must be enabled
#endif
static void put(unsigned char* p,uint64_t value,unsigned n) {
    for (unsigned i=0;i<n;++i) { p[i]=static_cast<unsigned char>(value); value>>=8; }
}
static void cpu_test() {
    char missing[128]{};
    const auto host=cpu_feature_words();
    const int n=cpu_missing_features(host,missing,sizeof missing);
    assert(n==cpu_missing_features(host,nullptr,0));
    std::printf("PC CPU features missing (%d): %s\n",n,missing);
    assert(cpu_missing_features({},missing,sizeof missing)==7);
    assert(!std::strcmp(missing,"SSE4.2, POPCNT, MOVBE, AVX, F16C, BMI1, LZCNT"));
    const CpuFeatureWords full{UINT32_MAX,UINT32_MAX,UINT32_MAX};
    assert(!cpu_missing_features(full,missing,sizeof missing) && !missing[0]);
    for (size_t i=1;i<sizeof missing;++i) {
        std::memset(missing,'!',sizeof missing);
        assert(cpu_missing_features({},missing,i)==7);
        assert(std::memchr(missing,0,i) && missing[i]=='!');
    }
}
int main() {
    cpu_test();
    constexpr size_t header=56,section=80,code=16,group=32;
    std::array<unsigned char,header+section+code+2*group> file{};
    std::array<unsigned char,64+code> image{};
    for (unsigned i=0;i<64;++i) image[i]=static_cast<unsigned char>(i);
    // SHA-256 of bytes 0..63, independent of the runtime implementation.
    const unsigned char digest[]={
        0xfd,0xea,0xb9,0xac,0xf3,0x71,0x03,0x62,0xbd,0x26,0x58,0xcd,0xc9,0xa2,0x9e,0x8f,
        0x9c,0x75,0x7f,0xcf,0x98,0x11,0x60,0x3a,0x8c,0x44,0x7c,0xd1,0xd9,0x15,0x11,0x08};
    auto p=file.data();
    std::memcpy(p,"G3RZTAB1",8);
    put(p+8,64,8);
    std::memcpy(p+16,digest,32);
    put(p+48,file.size()-header,8);
    p+=header;
    std::memcpy(p,"G3RZONE1",8);
    put(p+8,64,8);
    put(p+16,code,4);
    put(p+20,2,4);
    put(p+24,2*group,4);
    put(p+28,1,4);
    p+=section+code;
    for (unsigned i=0;i<2;++i) {
        auto g=p+i*group;
        unsigned site=i?5:40;
        put(g,site,8);
        put(g+8,8*i,4);
        put(g+12,6,4);
        put(g+16,1,2);
        put(g+18,1,2);
        put(g+20,site,8);
        put(g+28,1,2);
        g[30]=image[site];
        g[31]=0xee;
    }
    auto load=[&]() {
        return std::unique_ptr<RedZoneTable,decltype(&red_zone_free)>(
            red_zone_load_bytes(file.data(),file.size()),red_zone_free);
    };
    for (size_t n=0;n<file.size();++n) assert(!red_zone_load_bytes(file.data(),n));
    auto table=load();
    auto t=table.get();
    auto base=image.data();
    auto addr=reinterpret_cast<uintptr_t>(base);
    assert(t && red_zone_matches(t,base,64) && !red_zone_matches(t,base,63));
    image[5]^=1;
    assert(!red_zone_matches(t,base,64));
    auto report=red_zone_apply(t,base,base+64);
    assert(report.groups==1 && report.skipped==1 && image[40]==0xee && image[5]==4);
    assert(!complete_red_zone(t,report));
    assert(image_fault_site(t,addr,addr+72).empty());
    image[5]=5;
    image[40]=40;
    report=red_zone_apply(t,base,base+64);
    assert(complete_red_zone(t,report) && report.groups==2 && image[5]==0xee);
    assert(image_fault_site(t,addr,addr-1).empty());
    for (unsigned i=0;i<64;++i)
        assert(image_fault_site(t,addr,addr+i)==" image-offset="+std::to_string(i));
    for (unsigned i=0;i<=code;++i) {
        const char* expected=i<6?" red-zone-origin=40":i>=8 && i<14?" red-zone-origin=5":"";
        assert(image_fault_site(t,addr,addr+64+i)==expected);
    }
    // Site lookup depends on ordered, nonoverlapping replacement ranges.
    put(p+group+8,4,4);
    assert(!load());
    put(p+group+8,8,4);
    put(p+group,64,8);
    assert(!load());
    std::puts("PASS: CPU feature inventory, red-zone digest, partial coverage and original offsets");
}
