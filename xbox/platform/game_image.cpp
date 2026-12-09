// SPDX-License-Identifier: GPL-2.0-or-later
#include <windows.h>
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
}
