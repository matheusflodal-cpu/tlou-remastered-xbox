/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_GUEST_FILE_H
#define TLOU_GUEST_FILE_H
#include "guest_clock.h"
#include <string.h>
#include <stddef.h>
typedef struct {
    uint32_t dev, ino;
    uint16_t mode, nlink;
    uint32_t uid, gid, rdev;
    GuestTimespec atime, mtime, ctime;
    int64_t size, blocks;
    uint32_t blksize, flags, gen;
    int32_t lspare;
    GuestTimespec birthtime;
} GuestStat;
_Static_assert(sizeof(GuestStat)==120,"FreeBSD stat layout");

_Static_assert(offsetof(GuestStat,size)==72 && offsetof(GuestStat,birthtime)==104,"guest stat fields");
/* Game mounts (including linked mod overlays) are read-only. Saves use other mounts. */
static inline int game_path(const char *p) {
    if (!p || !*p) return 0;
    if (*p!='/') return 1;
    return (!strncmp(p,"/app0",5) && (!p[5] || p[5]=='/')) ||
           (!strncmp(p,"/hostapp",8) && (!p[8] || p[8]=='/'));
}
#endif
