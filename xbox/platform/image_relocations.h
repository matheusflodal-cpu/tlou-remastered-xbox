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
static bool heap_import(const Reloc& r,const char (*names)[128]) {
    return r.kind && (!std::strcmp(names[r.value],"NWtTN10cJzE#libSceLibcInternalExt") ||
                      !std::strcmp(names[r.value],"p5EcQeEeJAE#libkernel"));
}

// Check the final bytes while the image is still readable, after both
// patch passes. Never call a pointer taken from the image.
static bool intact_heap_functions(const unsigned char* image,const std::vector<Reloc>& records,
                                  const char (*names)[128],BootLog log) {
    size_t checked=0;
    for (const auto& r:records) {
        if (r.kind!=1 || !heap_import(r,names)) continue;
        uintptr_t actual{};
        std::memcpy(&actual,image+r.target,sizeof actual);
        const auto expected=tlou_boot_packaged_export(names[r.value],0);
        if (!expected || actual!=expected) {
            log("Module init: STOP changed heap function ["+std::to_string(r.value)+
                "] at offset="+std::to_string(r.target));
            return false;
        }
        ++checked;
    }
    log("Heap function slots after patches: verified="+std::to_string(checked));
    return true;
}

// The pre-patch mapping is writable even for slots that will become
// inaccessible. Check both pages of a straddling pointer before any write.
static const char* heap_slot_error(const std::vector<Segment>& segments,
        const std::vector<Reloc>& records,const char (*names)[128]) {
    std::vector<uint64_t> slots;
    for (const auto& r:records) if (heap_import(r,names)) {
        if (!tlou_boot_readable(segments.data(),segments.size(),r.target,8,4096))
            return "unreadable heap relocation";
        slots.push_back(r.target);
    }
    if (slots.empty()) return nullptr;
    std::sort(slots.begin(),slots.end());
    for (size_t i=1;i<slots.size();++i)
        if (slots[i]-slots[i-1]<8) return "overlapping heap relocation";
    for (const auto& r:records) {
        if (heap_import(r,names)) continue;
        auto it=std::lower_bound(slots.begin(),slots.end(),r.target>7?r.target-7:0);
        if (it!=slots.end() && *it<r.target+8) return "overlapping heap relocation";
    }
    return nullptr;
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
    if (const char* error=heap_slot_error(segments,relocs,names)) {
        log(std::string("Game relocations: FAILED ")+error);
        return false;
    }
    // Resolve once and defer all writes until even the last record is valid.
    std::vector<uintptr_t> values(relocs.size());
    for (size_t i = 0; i < relocs.size(); ++i) {
        const auto& r = relocs[i];
        auto& value=values[i];
        TlouRelocSource source{};
        const char* error = tlou_boot_reloc_source(&r, reinterpret_cast<uintptr_t>(image),
            function_base, data_base, page, segments.data(), segments.size(), names, bindings, kinds,
            (h.capabilities & 1) != 0, tlou_boot_packaged_export, &value, &source);
        if (error) {
            log("Game relocations: FAILED at index " + std::to_string(i) + ": " + error);
            return false;
        }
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
    for (size_t i=0;i<relocs.size();++i)
        tlou_boot_reloc_write(image,&relocs[i],values[i]);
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
