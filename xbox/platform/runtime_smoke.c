/* SPDX-License-Identifier: GPL-2.0-or-later */
/* First original loader component and cross-ABI tests linked into the UWP host.
 * All arguments and guest functions are synthetic; no game data is involved. */
#include "cpu_check.h"
#include "guest.h"
#include <stddef.h>

int tlou_probe_cpu(char *missing, size_t capacity) {
    return cpu_missing_features(cpu_feature_words(), missing, capacity);
}
static uint64_t host_callback(uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                              uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h;
}
int tlou_probe_abi(void) {
    uint64_t (GUEST_ABI *volatile call_guest)(uint64_t,uint64_t,uint64_t,uint64_t,
                                             uint64_t,uint64_t,uint64_t,uint64_t)=guest_int;
    if (call_guest(1,2,3,4,5,6,7,8)!=204) return 1;
    if (guest_float(1,2,3,4,5,6,7,8,9,10)!=385.0) return 2;
    if (guest_callback(host_callback)!=137) return 3;
    return 0;
}
