// SPDX-License-Identifier: GPL-2.0-or-later
#include <windows.h>
#include <memoryapi.h>
#include <cerrno>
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

extern "C" uintptr_t runtime_memory_resolve(const char*);
extern "C" uintptr_t runtime_thread_resolve(const char*);

static uintptr_t resolve_packaged_export(const char* name, int data) {
    if (data) return 0;
    const auto memory = runtime_memory_resolve(name);
    return memory ? memory : runtime_thread_resolve(name);
}

static void relocate_game_image(unsigned char* image, const TlouBootHeader& h,
        const std::vector<Segment>& segments, const std::vector<Reloc>& relocs,
        const char (*names)[128], const uint64_t* bindings, const uint64_t* kinds,
        void (*log)(const std::string&)) {
    constexpr size_t page = 4096;
    // Each unresolved symbol receives a distinct inaccessible address for this inspection.
    const size_t slots = static_cast<size_t>(h.imports) + 1;
    std::unique_ptr<void, decltype(&release_image)> guards(
        VirtualAllocFromApp(nullptr, slots * (32 + page), MEM_RESERVE, PAGE_NOACCESS), release_image);
    if (!guards) {
        log("Game relocations: FAILED reserving unresolved import addresses");
        return;
    }
    const auto data_base = reinterpret_cast<uintptr_t>(guards.get());
    const auto function_base = data_base + slots * page;
    // Put data slots first for page alignment, followed by 32-byte function slots.
    enum { host = 1, native = 2, missing = 4 };
    std::vector<unsigned> status(h.imports);
    log("Game relocations: START");
    for (size_t i = 0; i < relocs.size(); ++i) {
        const auto& r = relocs[i];
        uintptr_t value{};
        int resolved{};
        const char* error = tlou_boot_reloc_resolve(&r, reinterpret_cast<uintptr_t>(image),
            function_base, data_base, page, segments.data(), segments.size(), names, bindings, kinds,
            (h.capabilities & 1) != 0, resolve_packaged_export, &value, &resolved);
        if (error) {
            log("Game relocations: FAILED at index " + std::to_string(i) + ": " + error);
            return;
        }
        tlou_boot_reloc_write(image, &r, value);
        if (r.kind) {
            status[r.value] |= !resolved ? missing :
                resolve_packaged_export(names[r.value], r.kind == 2) ? host : native;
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
    std::unique_ptr<void, decltype(&release_image)> image(tlou_uwp_low_map(h.size, 3), release_image);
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
    relocate_game_image(static_cast<unsigned char*>(image.get()), h, segments, relocs, names.get(),
                        bindings.data(), kinds.data(), log);
}
