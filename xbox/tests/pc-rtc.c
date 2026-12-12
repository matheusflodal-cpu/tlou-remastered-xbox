/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_clock.h"
#include "rtc-live-test.inc"
#include "rtc-text-test.inc"
int main(void) {
    assert(!runtime_rtc_resolve("zO9UL3qIINQ#libSceRtc"));
    assert(!runtime_rtc_resolve("ZPD1YOKI+Kw#libkernel"));
    assert(!runtime_rtc_resolve("18B2NS1y9UU#libc"));
    rtc_live_test(runtime_rtc_resolve);
    rtc_text_test(runtime_rtc_resolve);
    return 0;
}
