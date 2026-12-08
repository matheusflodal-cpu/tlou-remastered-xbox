/* SPDX-License-Identifier: GPL-2.0-or-later
 * Synthetic host/guest ABI test; no game data or upstream implementation. */
#pragma once
#include <stdint.h>
#if !defined(__clang__) || !defined(_WIN64) || !defined(__x86_64__)
#error This test requires x64 Windows clang-cl.
#endif
#define GUEST_ABI __attribute__((sysv_abi))
typedef uint64_t (*HostCallback)(uint64_t, uint64_t, uint64_t, uint64_t,
                                 uint64_t, uint64_t, uint64_t, uint64_t);
uint64_t GUEST_ABI guest_int(uint64_t, uint64_t, uint64_t, uint64_t,
                             uint64_t, uint64_t, uint64_t, uint64_t);
double GUEST_ABI guest_float(double, double, double, double, double,
                              double, double, double, double, double);
uint64_t GUEST_ABI guest_callback(HostCallback);
