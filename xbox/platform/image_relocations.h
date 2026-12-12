// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
#include "../../gow3_pc/src/boot_tables.h"

extern "C" uintptr_t tlou_boot_packaged_export(const char*, int);
using BootLog = void (*)(const std::string&);

// The inventory describes a usable heap binding only if its eight bytes
// survive all writes, including local relocations omitted from the inventory.
// Run after boot_tables.h has bounded every target and name index.
static bool separate_heap_slots(const std::vector<Reloc>& records,const char (*names)[128]) {
    auto heap=[&](const Reloc& r) {
        return r.kind && (!std::strcmp(names[r.value],"NWtTN10cJzE#libSceLibcInternalExt") ||
                          !std::strcmp(names[r.value],"p5EcQeEeJAE#libkernel"));
    };
    std::vector<uint64_t> slots;
    for (const auto& r:records) if (heap(r)) slots.push_back(r.target);
    if (slots.empty()) return true;
    std::sort(slots.begin(),slots.end());
    for (size_t i=1;i<slots.size();++i)
        if (slots[i]-slots[i-1]<8) return false;
    for (const auto& r:records) {
        if (heap(r)) continue;
        auto it=std::lower_bound(slots.begin(),slots.end(),r.target>7?r.target-7:0);
        if (it!=slots.end() && *it<r.target+8) return false;
    }
    return true;
}

// Inputs must already have passed tlou_boot_tables_read. A relocation
// record describes a binding, never a call to the resolved function.
static bool relocate_game_image(unsigned char* image, const TlouBootHeader& h,
        const std::vector<Segment>& segments, const std::vector<Reloc>& relocs,
        const char (*names)[128], const uint64_t* bindings, const uint64_t* kinds,
        uintptr_t function_base, uintptr_t data_base, BootLog log) {
    constexpr size_t page = 4096;
    struct TraceCounts { size_t host{}, native{}, missing{}, data{}; };
    constexpr auto target = "NWtTN10cJzE#libSceLibcInternalExt";
    std::vector<TraceCounts> trace(h.imports);
    std::vector<unsigned> status(h.imports);
    log("Game relocations: START");
    if (!separate_heap_slots(relocs,names)) {
        log("Game relocations: FAILED overlapping heap relocation");
        return false;
    }
    for (size_t i = 0; i < relocs.size(); ++i) {
        const auto& r = relocs[i];
        uintptr_t value{};
        TlouRelocSource source{};
        const char* error = tlou_boot_reloc_source(&r, reinterpret_cast<uintptr_t>(image),
            function_base, data_base, page, segments.data(), segments.size(), names, bindings, kinds,
            (h.capabilities & 1) != 0, tlou_boot_packaged_export, &value, &source);
        if (error) {
            log("Game relocations: FAILED at index " + std::to_string(i) + ": " + error);
            return false;
        }
        tlou_boot_reloc_write(image, &r, value);
        if (r.kind) {
            status[r.value] |= source;
            if (std::strcmp(names[r.value],target)==0) {
                auto& counts=trace[r.value];
                if (r.kind==2) ++counts.data;
                else if (source==TLOU_RELOC_HOST) ++counts.host;
                else if (source==TLOU_RELOC_NATIVE) ++counts.native;
                else ++counts.missing;
            }
        }
    }
    log("Game relocations applied: PASS, count=" + std::to_string(relocs.size()));
    size_t missing_count{}, host_count{}, native_count{}, mixed_count{}, unused{};
    std::string pending;
    for (size_t i = 0; i < status.size(); ++i) {
        if (std::strcmp(names[i],target)==0) {
            const auto& counts=trace[i];
            log("Heap trace relocations [" + std::to_string(i) + "]: host-functions=" +
                std::to_string(counts.host) + " native-functions=" + std::to_string(counts.native) +
                " missing-functions=" + std::to_string(counts.missing) +
                " data=" + std::to_string(counts.data));
        }
        if (status[i] & TLOU_RELOC_MISSING) {
            ++missing_count;
            pending += "Pending import [" + std::to_string(i) + "]: " + names[i] + "\r\n";
            if (pending.size() >= 4096) { log(pending); pending.clear(); }
        } else if (status[i] == TLOU_RELOC_HOST) ++host_count;
        else if (status[i] == TLOU_RELOC_NATIVE) ++native_count;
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
