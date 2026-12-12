// SPDX-License-Identifier: GPL-2.0-or-later
#include <windows.h>
#include <bcrypt.h>
#include <memoryapi.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
extern "C" {
#include "../../gow3_pc/src/red_zone.h"
}
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
#include "../../gow3_pc/src/boot_tables.h"

extern "C" void* tlou_uwp_low_map(size_t, int);

static size_t read_bytes(void* file, void* dst, size_t size) {
    return std::fread(dst, 1, size, static_cast<FILE*>(file));
}

static void release_image(void* image) {
    VirtualFree(image, 0, MEM_RELEASE);
}

extern "C" uintptr_t tlou_boot_packaged_export(const char*, int);
extern "C" void runtime_set_module_tls(uint64_t, const void*, uint64_t, uint64_t);
extern "C" void runtime_set_procparam(void*);

extern "C" int tlou_boot_register_main(unsigned char*,uint64_t,const Segment*,uint64_t,const uint64_t*);
extern "C" int tlou_app0_mount(const wchar_t*);
extern "C" uint64_t tlou_boot_clock_start(void);
extern "C" void tlou_boot_seed_canary(uint64_t);

using BootLog = void (*)(const std::string&);
using Mapping = std::unique_ptr<void, decltype(&release_image)>;
extern "C" uint64_t tlou_boot_patch_tcb(unsigned char*, const Segment*, size_t);
extern "C" void runtime_set_main_tls(const void*, uint64_t, uint64_t, uint64_t);
extern "C" int tlou_probe_cpu(char*, size_t);
extern "C" int tlou_boot_guarded_init(void*);
extern "C" void tlou_boot_missing_function(uint32_t);

// Diagnostic execution is terminal: guest callbacks and thread records can retain image pointers.
static BootLog boot_log;
extern "C" void tlou_boot_checkpoint(const char* message) {
    boot_log(message);
}
static const char (*import_names)[128];
static size_t import_count;
static uintptr_t data_guard;
extern "C" void tlou_boot_pending_import(uint32_t index) {
    if (index < import_count) boot_log(std::string("Module init: PENDING function ") + import_names[index]);
    std::_Exit(21);
}
extern "C" void tlou_boot_terminal_fault(DWORD code, uintptr_t ip, uintptr_t address) {
    boot_log("Module init: FAULT code=" + std::to_string(code) + " ip=" + std::to_string(ip) +
             " address=" + std::to_string(address));
    if (address >= data_guard && (address - data_guard) / 4096 < import_count)
        boot_log(std::string("Module init: PENDING data ") + import_names[(address - data_guard) / 4096]);
    std::_Exit(22);
}
static DWORD WINAPI first_initializer(void* entry) {
    const int result = tlou_boot_guarded_init(entry);
    boot_log("Game module 0 initializer returned " + std::to_string(result));
    std::_Exit(result == 0 ? 0 : 25);
}
static bool protect_region(void* base, size_t size, DWORD protection) {
    DWORD old{};
    return !size || VirtualProtectFromApp(base, size, protection, &old);
}

static bool relocate_game_image(unsigned char* image, const TlouBootHeader& h,
        const std::vector<Segment>& segments, const std::vector<Reloc>& relocs,
        const char (*names)[128], const uint64_t* bindings, const uint64_t* kinds,
        uintptr_t function_base, uintptr_t data_base, BootLog log) {
    constexpr size_t page = 4096;
    enum { host = 1, native = 2, missing = 4 };
    std::vector<unsigned> status(h.imports);
    log("Game relocations: START");
    for (size_t i = 0; i < relocs.size(); ++i) {
        const auto& r = relocs[i];
        uintptr_t value{};
        int resolved{};
        const char* error = tlou_boot_reloc_resolve(&r, reinterpret_cast<uintptr_t>(image),
            function_base, data_base, page, segments.data(), segments.size(), names, bindings, kinds,
            (h.capabilities & 1) != 0, tlou_boot_packaged_export, &value, &resolved);
        if (error) {
            log("Game relocations: FAILED at index " + std::to_string(i) + ": " + error);
            return false;
        }
        tlou_boot_reloc_write(image, &r, value);
        if (r.kind) {
            status[r.value] |= !resolved ? missing :
                tlou_boot_packaged_export(names[r.value], r.kind == 2) ? host : native;
        }
    }
    log("Game relocations applied: PASS, count=" + std::to_string(relocs.size()));
    size_t missing_count{}, host_count{}, native_count{}, mixed_count{}, unused{};
    std::string pending;
    for (size_t i = 0; i < status.size(); ++i) {
        if (status[i] & missing) {
            ++missing_count;
            pending += "Pending import [" + std::to_string(i) + "]: " + names[i] + "\r\n";
            if (pending.size() >= 4096) { log(pending); pending.clear(); }
        } else if (status[i] == host) ++host_count;
        else if (status[i] == native) ++native_count;
        else if (status[i]) ++mixed_count;
        else ++unused;
    }
    if (!pending.empty()) log(pending);
    log("Game import inventory: host=" + std::to_string(host_count) +
        " native=" + std::to_string(native_count) + " mixed=" + std::to_string(mixed_count) +
        " pending=" + std::to_string(missing_count) + " unreferenced=" + std::to_string(unused) +
        " (entry not called)");
    return true;
}

void inspect_game_image(const std::wstring& path, void (*log)(const std::string&)) {
    FILE* raw{};
    const auto open_error = _wfopen_s(&raw, path.c_str(), L"rb");
    if (open_error == ENOENT) {
        log("Game image: SKIPPED (place boot-linked.bin in LocalState)");
        return;
    }
    if (open_error || !raw) {
        log("Game image: FAILED opening file, errno " + std::to_string(open_error));
        return;
    }
    std::unique_ptr<FILE, decltype(&std::fclose)> file(raw, std::fclose);
    log("Game image: reading prepared header");
    TlouBootHeader h{};
    const int result = tlou_boot_header_read(read_bytes, raw, &h);
    if (result || h.version != 5) {
        log("Game image: FAILED (expected G3PROBE5 boot-linked.bin), header status " + std::to_string(result));
        return;
    }
    std::vector<Segment> segments(h.segments);
    std::vector<Reloc> relocs(h.relocs);
    const auto count = h.imports ? h.imports : 1;
    std::unique_ptr<char[][128]> names(new char[count][128]{});
    std::vector<uint64_t> bindings(count), kinds(count);
    LinkedModule modules[16]{};
    uint64_t module_count{}, tls[4]{}, procparam{};
    const char* error = tlou_boot_tables_read(read_bytes, raw, &h, 4096, segments.data(),
        relocs.data(), names.get(), modules, &module_count, tls, &procparam, bindings.data(), kinds.data());
    if (error) {
        log(std::string("Game image: FAILED tables: ") + error);
        return;
    }
    bool executable_entry = false;
    for (const auto& s : segments)
        if ((s.flags & 1) && h.entry >= s.address && h.entry - s.address < s.size)
            executable_entry = true;
    if (!executable_entry) {
        log("Game image: FAILED entry outside executable segments");
        return;
    }
    log("Game image tables: PASS, modules=" + std::to_string(module_count) +
        " imports=" + std::to_string(h.imports) + " relocations=" + std::to_string(h.relocs));
    const auto rz_path = std::filesystem::path(path).parent_path() / L"red-zone.bin";
    FILE* rz_raw{};
    const int rz_open = _wfopen_s(&rz_raw, rz_path.c_str(), L"rb");
    std::unique_ptr<RedZoneTable, decltype(&red_zone_free)> rz(nullptr, red_zone_free);
    if (!rz_open && rz_raw) {
        std::unique_ptr<FILE, decltype(&std::fclose)> table(rz_raw, std::fclose);
        if (std::fseek(rz_raw, 0, SEEK_END)) { log("Red zone: FAILED seek"); return; }
        const long n = std::ftell(rz_raw);
        if (n <= 0 || n > ((256L << 20) + 56) || std::fseek(rz_raw, 0, SEEK_SET)) {
            log("Red zone: FAILED file size"); return;
        }
        std::vector<unsigned char> bytes(n);
        if (read_bytes(rz_raw, bytes.data(), bytes.size()) == bytes.size())
            rz.reset(red_zone_load_bytes(bytes.data(), bytes.size()));
        if (!rz) { log("Red zone: FAILED parsing table"); return; }
    } else if (rz_open != ENOENT) { log("Red zone: FAILED opening table"); return; }
    const size_t rounded = (h.size + 4095) & ~size_t(4095);
    if (rz && (rz->rz_code_offset != rounded || rz->image_size != h.size)) {
        log("Red zone: FAILED image layout mismatch"); return;
    }
    Mapping image(tlou_uwp_low_map(rounded + (rz ? red_zone_code_size(rz.get()) : 0), 3), release_image);
    if (!image) {
        log("Game image: FAILED low-address allocation, bytes=" + std::to_string(h.size));
        return;
    }
    if (read_bytes(raw, image.get(), h.size) != h.size || std::fgetc(raw) != EOF || std::ferror(raw)) {
        log("Game image: FAILED payload read or size mismatch");
        return;
    }
    log("Game image mapped: PASS, bytes=" + std::to_string(h.size) +
        " entry offset=" + std::to_string(h.entry) + " (entry not called)");
    auto* base = static_cast<unsigned char*>(image.get());
    if (rz && !red_zone_matches(rz.get(), base, h.size)) {
        log("Red zone: FAILED image SHA-256 mismatch"); return;
    }
    Mapping data(VirtualAllocFromApp(nullptr, count * 4096, MEM_RESERVE, PAGE_NOACCESS), release_image);
    Mapping functions(tlou_uwp_low_map(count * 32, 3), release_image);
    if (!data || !functions) { log("Game relocations: FAILED import allocation"); return; }
    auto* thunks = static_cast<unsigned char*>(functions.get());
    const uintptr_t handler = reinterpret_cast<uintptr_t>(&tlou_boot_missing_function);
    for (uint32_t i = 0; i < h.imports; ++i) {
        // SysV tail call: first argument is the import index.
        auto* t = thunks + i * 32;
        t[0] = 0xbf; std::memcpy(t+1, &i, 4);
        t[5] = 0x48; t[6] = 0xb8; std::memcpy(t+7, &handler, 8);
        t[15] = 0xff; t[16] = 0xe0;
    }
    uint64_t seed{};
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&seed), sizeof(seed),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        log("Module init: FAILED generating stack guard"); return;
    }
    const auto app0 = std::filesystem::path(path).parent_path() / L"app0";
    const int mount_error = tlou_app0_mount(app0.c_str());
    if (mount_error) log("Guest /app0 unavailable, host errno " + std::to_string(mount_error));
    else log("Guest /app0 and /hostapp mounted read-only from LocalState/app0");
    tlou_boot_seed_canary(seed);
    const uint64_t hz = tlou_boot_clock_start();
    if (hz) log("Guest clock: measured TSC Hz=" + std::to_string(hz));
    else log("Guest clock: inconsistent samples, TSC imports remain unbound");
    if (!relocate_game_image(base, h, segments, relocs, names.get(), bindings.data(), kinds.data(),
            reinterpret_cast<uintptr_t>(thunks), reinterpret_cast<uintptr_t>(data.get()), log)) return;
    if (!rz) { log("Module init: SKIPPED (place matching red-zone.bin in LocalState)"); return; }
    char missing[256]{};
    if (!(h.capabilities & 1) || tlou_probe_cpu(missing, sizeof(missing))) {
        log(std::string("Module init: FAILED native capability or CPU check ") + missing); return;
    }
    const auto patched = tlou_boot_patch_tcb(base, segments.data(), segments.size());
    const auto report = red_zone_apply(rz.get(), base, base + rounded);
    log("Game red zone: applied=" + std::to_string(report.groups) + " skipped=" +
        std::to_string(report.skipped) + " TCB rewrites=" + std::to_string(patched));
    if (!rz->rz_applied || report.groups + report.skipped != rz->rz_groups) {
        log("Module init: STOP (incomplete red-zone coverage)"); return;
    }
    if (!protect_region(base, rounded, PAGE_NOACCESS) ||
        !protect_region(base + rounded, red_zone_code_size(rz.get()), PAGE_EXECUTE_READ) ||
        !protect_region(thunks, count * 32, PAGE_EXECUTE_READ)) {
        log("Module init: FAILED image/stub protections"); return;
    }
    bool init_executable = false;
    for (const auto& seg : segments) {
        const bool exec = (seg.flags & 1) != 0, write = (seg.flags & 2) != 0;
        const DWORD flags = exec ? PAGE_EXECUTE_READ : write ? PAGE_READWRITE :
                            (seg.flags & 4) ? PAGE_READONLY : PAGE_NOACCESS;
        if ((exec && write) || !protect_region(base + seg.address, seg.size, flags)) {
            log("Module init: FAILED segment permissions"); return;
        }
        if (exec && modules[0].init >= seg.address && modules[0].init - seg.address < seg.size)
            init_executable = true;
    }
    if (!init_executable || !FlushInstructionCache(GetCurrentProcess(), nullptr, 0)) {
        log("Module init: FAILED initializer address or instruction cache"); return;
    }
    if (tls[1] && !tlou_boot_mapped(segments.data(), segments.size(), tls[0], tls[1])) {
        log("Module init: FAILED unmapped main TLS template"); return;
    }
    if (!tlou_boot_register_main(base,h.size,segments.data(),segments.size(),tls)) {
        log("Module init: FAILED main module registration"); return;
    }
    log("Module init: registered prepared image as handle 0, segment records=" +
        std::to_string(segments.size()));
    runtime_set_procparam(base + procparam);
    for (size_t m = 0; m < module_count; ++m) {
        const auto& mod = modules[m];
        if (mod.tls_module) runtime_set_module_tls(mod.tls_module, base + mod.tls_address,
                                                   mod.tls_filesz, mod.tls_memsz);
    }
    runtime_set_main_tls(base + tls[0], tls[1], tls[2], tls[3]);
    boot_log = log; import_names = names.get(); import_count = h.imports;
    data_guard = reinterpret_cast<uintptr_t>(data.get());
    log("Game module 0 initializer: START offset=" + std::to_string(modules[0].init));
    HANDLE worker = CreateThread(nullptr, 4u << 20, first_initializer, base + modules[0].init, 0, nullptr);
    if (!worker) { log("Module init: FAILED creating thread"); std::_Exit(23); }
    const DWORD wait = WaitForSingleObject(worker, 10000);
    if (wait != WAIT_OBJECT_0) {
        log("Module init: STOP wait result=" + std::to_string(wait)); std::_Exit(24);
    }
    CloseHandle(worker);
    log("Module init: STOP (thread exited without returning through initializer)");
    std::_Exit(25);
}
