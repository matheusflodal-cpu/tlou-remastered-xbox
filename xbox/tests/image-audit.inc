// SPDX-License-Identifier: GPL-2.0-or-later
// Linux-only static audit. No mapping, relocation writes or guest calls.
// The input stream stays at the payload boundary after the tables are read.
#include <cstdio>
#include <fstream>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

extern "C" uint64_t tlou_boot_clock_start(void);
namespace {
struct AuditCounts {
    unsigned functions{}, data{}, sources{};
};
static size_t audit_read(void* context,void* dest,size_t size) {
    return std::fread(dest,1,size,static_cast<FILE*>(context));
}
static int audit_failure(const char* reason) {
    std::fprintf(stderr,"Static audit rejected: %s\n",reason);
    return 2;
}
}

extern "C" int audit_v57(const char* log_path,const char* image_path) {
    constexpr auto trace="NWtTN10cJzE#libSceLibcInternalExt";
    constexpr auto registration="p5EcQeEeJAE#libkernel";
    auto close_file=[](FILE* handle) { std::fclose(handle); };
    std::unique_ptr<FILE,decltype(close_file)> file(std::fopen(image_path,"rb"),close_file);
    if (!file) return audit_failure("cannot open prepared image");
    FILE* f=file.get();
    struct stat st{};
    TlouBootHeader h{};
    if (fstat(fileno(f),&st) || !S_ISREG(st.st_mode) ||
        tlou_boot_header_read(audit_read,f,&h)!=TLOU_BOOT_OK || h.version!=5 ||
        h.imports!=718 || h.relocs!=75960 || !(h.capabilities&1))
        return audit_failure("expected native-capable v57 G3PROBE5 tables");
    std::vector<Segment> ranges(h.segments);
    std::vector<Reloc> records(h.relocs);
    std::unique_ptr<char[][128]> names(new char[h.imports][128]{});
    std::vector<uint64_t> bindings(h.imports),kinds(h.imports);
    LinkedModule modules[16]{};
    uint64_t count{},tls[4]{},proc{};
    const char* error=tlou_boot_tables_read(audit_read,f,&h,4096,ranges.data(),records.data(),
        names.get(),modules,&count,tls,&proc,bindings.data(),kinds.data());
    if (error) return audit_failure(error);
    const auto end=ftello(f);
    if (end<0 || end>st.st_size || uint64_t(st.st_size-end)!=h.size)
        return audit_failure("payload length mismatch");
    if (count!=2 || !tlou_boot_executable(ranges.data(),h.segments,h.entry) ||
        (tls[1] && !tlou_boot_mapped(ranges.data(),h.segments,tls[0],tls[1])))
        return audit_failure("invalid module, entry or TLS layout");

    std::ifstream baseline(log_path);
    std::string line;
    std::vector<bool> pending(h.imports);
    unsigned seen=0, layouts=0, images=0, starts=0;
    while (std::getline(baseline,line)) {
        if (!line.empty() && line.back()=='\r') line.pop_back();
        unsigned long long a,b,c;
        unsigned i;
        char name[128];
        if (std::sscanf(line.c_str(),"Pending import [%u]: %127s",&i,name)==2) {
            if (i>=h.imports || pending[i] || std::strcmp(name,names[i]))
                return audit_failure("pending index or scoped NID mismatch");
            pending[i]=true;
            ++seen;
        } else if (std::sscanf(line.c_str(),"Game image tables: PASS, modules=%llu imports=%llu relocations=%llu",&a,&b,&c)==3) {
            if (a!=count || b!=h.imports || c!=h.relocs) return audit_failure("table counts differ");
            ++layouts;
        } else if (std::sscanf(line.c_str(),"Game image mapped: PASS, bytes=%llu entry offset=%llu",&a,&b)==2) {
            if (a!=h.size || b!=h.entry) return audit_failure("image layout differs");
            ++images;
        } else if (std::sscanf(line.c_str(),"Game module 0 initializer: START offset=%llu",&a)==1) {
            if (a!=modules[0].init) return audit_failure("first initializer differs");
            ++starts;
        }
    }
    if (!baseline.eof() || seen!=553 || layouts!=1 || images!=1 || starts!=1 ||
        !pending[673] || std::strcmp(names[673],trace)) return audit_failure("incomplete v57 baseline");
    size_t reg=h.imports;
    for (size_t i=0;i<h.imports;++i) {
        if (i!=673 && !std::strcmp(names[i],trace)) return audit_failure("duplicate heap trace name");
        if (std::strcmp(names[i],registration)) continue;
        if (reg!=h.imports) return audit_failure("duplicate heap registration name");
        reg=i;
    }
    if (reg==h.imports) return audit_failure("missing heap registration");
    if (!separate_heap_slots(records,names.get())) return audit_failure("overlapping heap relocation");
    const bool calibrated=tlou_boot_clock_start()!=0;
    std::vector<AuditCounts> usage(h.imports);
    for (const auto& r:records) {
        if (!r.kind) continue;
        // Only the binding source is consumed. No addresses are dereferenced.
        uintptr_t ignored{};
        TlouRelocSource source{};
        error=tlou_boot_reloc_source(&r,0,0,0,4096,ranges.data(),h.segments,
            names.get(),bindings.data(),kinds.data(),1,tlou_boot_packaged_export,&ignored,&source);
        if (error) return audit_failure(error);
        auto& u=usage[r.value];
        u.sources|=source;
        if (r.kind==1) ++u.functions; else ++u.data;
    }
    for (size_t i:{reg,size_t(673)}) {
        auto u=usage[i];
        if (!u.functions || u.data || u.sources!=TLOU_RELOC_HOST)
            return audit_failure("heap imports must resolve exclusively to host functions");
    }
    unsigned host=0,native=0,mixed=0,missing=0,unused=0,previously_pending_bound=0;
    for (size_t i=0;i<h.imports;++i) {
        auto s=usage[i].sources;
        if (!s) ++unused;
        else if (s&TLOU_RELOC_MISSING) ++missing;
        else if (s==TLOU_RELOC_HOST) ++host;
        else if (s==TLOU_RELOC_NATIVE) ++native;
        else ++mixed;
        if (pending[i] && s && !(s&TLOU_RELOC_MISSING)) ++previously_pending_bound;
    }
    if (unused) return audit_failure("v57 inventory has no unreferenced imports");
    std::printf("Static PC audit only, no payload validation or guest execution. TSC calibrated=%d\n",calibrated);
    std::printf("Host=%u native=%u mixed=%u pending=%u previously-pending-bound=%u/553\n",
                host,native,mixed,missing,previously_pending_bound);
    for (size_t i:{reg,size_t(673),size_t(669),size_t(450),size_t(704)}) {
        auto u=usage[i];
        const char* origin=(u.sources&TLOU_RELOC_MISSING)?"pending":
            u.sources==TLOU_RELOC_HOST?"host":u.sources==TLOU_RELOC_NATIVE?"native":"mixed";
        std::printf("Static [%zu] functions=%u data=%u source=%s\n",i,u.functions,u.data,origin);
    }
    return 0;
}
