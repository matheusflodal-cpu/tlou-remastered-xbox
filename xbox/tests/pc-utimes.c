/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../gow3_pc/src/runtime_file.c"
#include "guest_errno.inc"
#include <assert.h>
#ifdef NDEBUG
#error Assertions must be enabled
#endif
#include "utimes-test.inc"
static int mount_times(const char *root) { return runtime_file_mount("/temp0",root); }
static void unmount_times(void) { runtime_file_unmount("/temp0"); }
int main(void) {
    utimes_test(sce_utimes,mount_times,unmount_times,sce_stat);
    return 0;
}
