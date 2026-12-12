/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_CLOCK_CALIBRATION_H
#define TLOU_CLOCK_CALIBRATION_H
#include <stdint.h>
/* Split whole seconds first. Multiplying the raw performance counter by
 * 1e9 overflows after about half an hour on a 10 MHz host. The caller
 * validates hz and ensures that even the fractional product fits. */
static inline uint64_t tlou_clock_ticks_ns(uint64_t ticks,uint64_t hz) {
    return ticks/hz*1000000000+(ticks%hz)*1000000000/hz;
}
static inline uint64_t tlou_clock_select_hz(uint64_t samples[3]) {
    for (unsigned i=0;i<2;++i) for (unsigned j=i+1;j<3;++j)
        if (samples[i]>samples[j]) {
            uint64_t tmp=samples[i]; samples[i]=samples[j]; samples[j]=tmp;
        }
    uint64_t median=samples[1];
    return (median-samples[0]<=median/50 || samples[2]-median<=median/50) ? median : 0;
}
#endif
