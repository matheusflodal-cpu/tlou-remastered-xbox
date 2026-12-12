/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_GUEST_DIRECTORY_H
#define TLOU_GUEST_DIRECTORY_H
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
typedef struct { char *names; size_t count, *offsets; unsigned char *types; } Listing;
static void free_listing(Listing *l) { if (l) { free(l->names); free(l->offsets); free(l->types); free(l); } }

/* The guest cursor is an entry index. Never split a record between calls.
 * The destination may be unaligned, including the optional base pointer. */
static int64_t listing_read(const Listing *l,size_t *cursor,char *buffer,uint64_t size,int64_t *basep) {
    if (!l) return -EINVAL;
    if (!buffer) return -EFAULT;
    if (size<512 || size>INT32_MAX) return -EINVAL;
    if (basep) {
        int64_t base=(int64_t)*cursor;
        memcpy(basep,&base,sizeof(base));
    }
    size_t written=0;
    while (*cursor<l->count) {
        const char *name=l->names+l->offsets[*cursor];
        size_t n=strlen(name);
        if (n>255) n=255;
        uint16_t reclen=(uint16_t)((8+n+1+7)&~(size_t)7);
        if (reclen>size-written) break;
        char *p=buffer+written;
        memset(p,0,reclen);
        uint32_t ino=(uint32_t)*cursor+1;
        memcpy(p,&ino,4);
        memcpy(p+4,&reclen,2);
        p[6]=(char)l->types[*cursor];
        p[7]=(char)n;
        memcpy(p+8,name,n);
        written+=reclen;
        ++*cursor;
    }
    return (int64_t)written;
}
#endif
