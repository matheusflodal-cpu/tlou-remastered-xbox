/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "main_module.inc"

/* G3PROBE5 supplies TLS offsets before the host installs thread state. */
int tlou_boot_register_main(unsigned char *base,uint64_t size,const Segment *segments,
                            uint64_t count,const uint64_t tls[4]) {
    uint64_t rows[MODULE_MAX_RANGES][3];
    memset(&main_image,0,sizeof(main_image));
    if (!base || !size || !segments || !count || count>MODULE_MAX_RANGES || !tls ||
        size>UINTPTR_MAX-(uintptr_t)base || tls[0]>size) return 0;
    for (uint64_t i=0;i<count;++i) {
        const Segment *s=&segments[i];
        if (s->address>size || s->size>size-s->address) return 0;
        rows[i][0]=s->address;
        rows[i][1]=s->size;
        rows[i][2]=s->flags;
    }
    return register_main_ranges(base,rows,count,base+tls[0],tls[1],tls[2],tls[3]);
}
