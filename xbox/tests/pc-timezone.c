/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise the actual internal PC functions without linking unrelated GPU
 * exports. Section GC discards the rest of the kernel translation unit. */
#include "../../gow3_pc/src/runtime_kernel.c"
#include "timezone-test.inc"
int main(void) {
    GetWall early=(GetWall)runtime_time_resolve("n88vx3C5nW8#libkernel");
    assert(early);
    timezone_test(utc_to_localtime,localtime_to_utc,kernel_gettimezone,early);
    timezone_test(utc_to_localtime,localtime_to_utc,kernel_gettimezone,posix_gettimeofday);
    return 0;
}
