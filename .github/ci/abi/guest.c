/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "guest.h"
uint64_t GUEST_ABI guest_int(uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                             uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h;
}
double GUEST_ABI guest_float(double a,double b,double c,double d,double e,
                              double f,double g,double h,double i,double j) {
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h+9*i+10*j;
}
uint64_t GUEST_ABI guest_callback(HostCallback callback) {
    return callback(8,7,6,5,4,3,2,1)+17;
}
