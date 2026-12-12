// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
extern "C" {
#include "../../gow3_pc/src/red_zone.h"
}

// A counted group whose original bytes changed was never protected.
static inline bool complete_red_zone(const RedZoneTable* table,const RedZoneReport& report) {
    return table && table->rz_applied && !report.skipped &&
           report.groups==table->rz_groups && table->rz_applied_count==report.groups;
}
static inline std::string image_fault_site(const RedZoneTable* table,uintptr_t base,uintptr_t ip) {
    if (!table) return {};
    if (ip>=base && ip-base<table->image_size)
        return " image-offset="+std::to_string(ip-base);
    uint64_t site{};
    if (red_zone_site_of_stub(table,ip,&site) && site<table->image_size)
        return " red-zone-origin="+std::to_string(site);
    return {};
}
