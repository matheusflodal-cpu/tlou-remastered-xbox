/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "guest.h"
#include <stdio.h>
static uint64_t host_callback(uint64_t a,uint64_t b,uint64_t c,uint64_t d,
                               uint64_t e,uint64_t f,uint64_t g,uint64_t h) {
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h;
}
int main(void) {
    /* Separate translation units, no LTO: actual ABI boundary, including
       stack-passed integer/floating arguments and a guest-to-host callback. */
    uint64_t (GUEST_ABI *volatile call_guest)(uint64_t,uint64_t,uint64_t,uint64_t,
                                             uint64_t,uint64_t,uint64_t,uint64_t)=guest_int;
    if (call_guest(1,2,3,4,5,6,7,8)!=204) {
        fputs("FAIL: Windows -> SysV integer ABI\n",stderr); return 1;
    }
    if (guest_float(1,2,3,4,5,6,7,8,9,10)!=385.0) {
        fputs("FAIL: Windows -> SysV floating ABI\n",stderr); return 2;
    }
    if (guest_callback(host_callback)!=137) {
        fputs("FAIL: SysV -> Windows callback ABI\n",stderr); return 3;
    }
    puts("PASS: desktop x64 clang-cl integer, floating and callback ABI");
    return 0;
}
