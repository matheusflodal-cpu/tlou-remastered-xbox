/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../gow3_pc/src/runtime_services.c"
#include "png-test.inc"
int main(void) {
    png_test(guest_png_parse);
    return 0;
}
