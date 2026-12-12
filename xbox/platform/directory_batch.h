/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_DIRECTORY_BATCH_H
#define TLOU_DIRECTORY_BATCH_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
/* FILE_ID_BOTH_DIR_INFO offsets, checked against the SDK in app0_directory.inc.
 * Isolate the byte decoder so Linux can exercise truncated and chained records.
 * GetFileInformationByHandleEx supplies buffer capacity, not a byte count. */
enum { DIR_ATTRIBUTES=56, DIR_NAME_LENGTH=60, DIR_NAME=104 };
typedef struct {
    uint32_t next,attributes,bytes;
    const unsigned char *name;
} DirectoryRecord;
static inline int directory_record(const unsigned char *p,size_t available,DirectoryRecord *r) {
    if (available<DIR_NAME) return EIO;
    memcpy(&r->next,p,4);
    memcpy(&r->attributes,p+DIR_ATTRIBUTES,4);
    memcpy(&r->bytes,p+DIR_NAME_LENGTH,4);
    if (r->next && ((r->next&7) || r->next<DIR_NAME || r->next>available-DIR_NAME)) return EIO;
    size_t span=r->next ? r->next : available;
    if (!r->bytes || (r->bytes&1) || r->bytes>span-DIR_NAME) return EIO;
    r->name=p+DIR_NAME;
    for (size_t i=0;i<r->bytes;i+=2)
        if (!r->name[i] && !r->name[i+1]) return EIO;
    return 0;
}
#endif
