/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Extracted from the TLOU original probe.c prepared-image loader.
 * Shared table parser, no allocations or game execution. Caller supplies
 * zero-initialized arrays sized from the previously validated header. */
#ifndef TLOU_BOOT_TABLES_H
#define TLOU_BOOT_TABLES_H
#include "boot_header.h"
typedef struct { uint64_t address, size, flags; } Segment;
typedef struct { uint64_t target, kind, value, addend; } Reloc;
typedef struct { uint64_t base, size, init, tls_address, tls_memsz, tls_filesz, tls_module; } LinkedModule;

static inline int tlou_boot_mapped(const Segment *segments,uint64_t count,uint64_t address,uint64_t bytes) {
    for(uint64_t i=0;i<count;++i)
        if(address>=segments[i].address && bytes<=segments[i].size &&
           address-segments[i].address<=segments[i].size-bytes) return 1;
    return 0;
}
/* Called on bounded segment records. The packaged loader maps X as RX
 * and W as RW. A zero-permission segment protects whole pages, including
 * its last partial page. Reject conflicting descriptions before copying
 * TLS templates or publishing the process parameter address. */
static inline int tlou_boot_readable(const Segment *segments,uint64_t count,
                                     uint64_t address,uint64_t bytes,size_t page_size) {
    if (!bytes) return 1;
    if (!page_size || bytes>UINT64_MAX-address ||
        !tlou_boot_mapped(segments,count,address,bytes)) return 0;
    uint64_t first=address/page_size, last=(address+bytes-1)/page_size;
    for (uint64_t i=0;i<count;++i) {
        const Segment *s=&segments[i];
        if (s->flags || !s->size) continue;
        if (s->address/page_size<=last && (s->address+s->size-1)/page_size>=first) return 0;
    }
    return 1;
}
/* Reject conflicting mappings at a call target. Later protection changes
 * must not silently turn code into a data page. */
static inline int tlou_boot_executable(const Segment *segments,uint64_t count,uint64_t address) {
    int found=0;
    for (uint64_t i=0;i<count;++i) {
        const Segment *s=&segments[i];
        if (address<s->address || address-s->address>=s->size) continue;
        if (!(s->flags&1)) return 0;
        found=1;
    }
    return found;
}
static inline uint64_t tlou_boot_next64(TlouBootRead read,void *context,int *truncated) {
    uint64_t value=0;
    if(!*truncated && !tlou_boot_u64(read,context,&value)) *truncated=1;
    return value;
}
static inline const char *tlou_boot_tables_read(TlouBootRead read,void *context,
    const TlouBootHeader *header,size_t page_size,Segment *segments,Reloc *relocs,
    char (*names)[128],LinkedModule modules[16],uint64_t *out_module_count,
    uint64_t main_tls[4],uint64_t *out_procparam,uint64_t *bindings,uint64_t *binding_kinds) {
    const TlouBootHeader boot=*header;
    const uint64_t size=boot.size,ns=boot.segments,nr=boot.relocs,import_count=boot.imports;
    const int multi=boot.version==5,linked=boot.version>=3;
    uint64_t module_count=0,procparam=0,nb=0;
    int truncated=0;
    if(!page_size || (page_size&(page_size-1))) return "invalid page size";
    if (multi) {
        /* G3PROBE5: procparam, eboot TLS, module table, bindings (link_modules.py). */
        procparam=tlou_boot_next64(read,context,&truncated);
        for (int i=0;i<4;++i) main_tls[i]=tlou_boot_next64(read,context,&truncated);
        module_count=tlou_boot_next64(read,context,&truncated);
        if (!module_count || module_count>16) return "invalid module count";
        for (uint64_t m=0;m<module_count;++m) {
            LinkedModule *x=&modules[m];
            x->base=tlou_boot_next64(read,context,&truncated); x->size=tlou_boot_next64(read,context,&truncated); x->init=tlou_boot_next64(read,context,&truncated); x->tls_address=tlou_boot_next64(read,context,&truncated);
            x->tls_memsz=tlou_boot_next64(read,context,&truncated); x->tls_filesz=tlou_boot_next64(read,context,&truncated); x->tls_module=tlou_boot_next64(read,context,&truncated);
        }
        nb=tlou_boot_next64(read,context,&truncated);
    } else if (linked) {
        LinkedModule *x=&modules[0];
        module_count=1;
        x->base=tlou_boot_next64(read,context,&truncated); x->size=tlou_boot_next64(read,context,&truncated); x->init=tlou_boot_next64(read,context,&truncated);
        x->tls_address=tlou_boot_next64(read,context,&truncated); x->tls_memsz=tlou_boot_next64(read,context,&truncated); x->tls_filesz=tlou_boot_next64(read,context,&truncated); x->tls_module=2; nb=tlou_boot_next64(read,context,&truncated);
        procparam=tlou_boot_next64(read,context,&truncated);
        if (boot.version==4) for (int i=0;i<4;++i) main_tls[i]=tlou_boot_next64(read,context,&truncated);
    }
    if (linked) {
        if (main_tls[1]>main_tls[2] || main_tls[2]>1024*1024 || main_tls[0]>size ||
            main_tls[1]>size-main_tls[0] || (main_tls[3] & (main_tls[3]-1)) || main_tls[3]>4096)
            return "invalid eboot TLS metadata";
        for (uint64_t m=0;m<module_count;++m) {
            LinkedModule *x=&modules[m];
            if (x->base>=size || !x->size || x->size>size-x->base || x->init<x->base || x->init-x->base>=x->size ||
                (x->tls_module && (x->tls_address>=size || x->tls_memsz>size-x->tls_address || x->tls_memsz>1024*1024 ||
                                   x->tls_filesz>x->tls_memsz || x->tls_module<2 || x->tls_module>7)))
                return "invalid linked module metadata";
            if (x->tls_module) {
                for (uint64_t prev=0;prev<m;++prev)
                    if (modules[prev].tls_module==x->tls_module) return "duplicate linked TLS module";
            }
        }
        if (nb>import_count) return "invalid binding count";
        for (uint64_t i=0;i<nb;++i) {
            uint64_t index=tlou_boot_next64(read,context,&truncated),address=tlou_boot_next64(read,context,&truncated),kind=tlou_boot_next64(read,context,&truncated);
            int inside=0;
            for (uint64_t m=0;m<module_count;++m)
                if (address>=modules[m].base && address-modules[m].base<modules[m].size) inside=1;
            if (index>=import_count || !inside || (kind!=1 && kind!=2) || bindings[index]) return "invalid native binding";
            bindings[index]=address; binding_kinds[index]=kind;
        }
    }
    for (uint64_t i = 0; i < ns; ++i) {
        segments[i].address = tlou_boot_next64(read,context,&truncated);
        segments[i].size = tlou_boot_next64(read,context,&truncated);
        segments[i].flags = tlou_boot_next64(read,context,&truncated);
        if (segments[i].address > size || segments[i].size > size - segments[i].address ||
            segments[i].address % page_size || segments[i].flags > 7) return "bad segment";
    }
    if (read(context,names,(size_t)import_count*128) != (size_t)import_count*128) return "truncated import names";
    for (uint64_t i = 0; i < import_count; ++i)
        if (!memchr(names[i], 0, 128)) return "unterminated import name";
    for (uint64_t i = 0; i < nr; ++i) {
        relocs[i].target = tlou_boot_next64(read,context,&truncated);
        relocs[i].kind = tlou_boot_next64(read,context,&truncated);
        relocs[i].value = tlou_boot_next64(read,context,&truncated);
        relocs[i].addend = tlou_boot_next64(read,context,&truncated);
        if (!tlou_boot_mapped(segments, ns, relocs[i].target, 8) || relocs[i].kind > 2 ||
            (relocs[i].kind && relocs[i].value >= import_count) ||
            (relocs[i].kind != 2 && relocs[i].addend) || relocs[i].addend >= page_size) return "bad relocation";
    }
    if (truncated) return "truncated boot tables";
    if (boot.version>=4 && !tlou_boot_readable(segments,ns,main_tls[0],main_tls[1],page_size))
        return "unreadable main TLS template";
    for (uint64_t m=0;m<module_count;++m) {
        const LinkedModule *x=&modules[m];
        if (!tlou_boot_executable(segments,ns,x->init)) return "module init is not executable";
        if (x->tls_module && !tlou_boot_mapped(segments,ns,x->tls_address,x->tls_memsz))
            return "unmapped module metadata";
        if (x->tls_module && !tlou_boot_readable(segments,ns,x->tls_address,x->tls_filesz,page_size))
            return "unreadable linked TLS template";
    }
    if (module_count && !tlou_boot_readable(segments,ns,procparam,64,page_size))
        return "unreadable procparam";
    for (uint64_t i=0;i<import_count;++i) {
        if (!bindings[i]) continue;
        if (!tlou_boot_mapped(segments,ns,bindings[i],1)) return "unmapped native export";
        if (binding_kinds[i]==1 && !tlou_boot_executable(segments,ns,bindings[i]))
            return "native function is not executable";
    }

    *out_module_count=module_count;
    *out_procparam=procparam;
    return NULL;
}
/* Exact initial fallback values used by the original loader; resolved
 * imports and native linked bindings override these in the caller. */
static inline uintptr_t tlou_boot_reloc_default(const Reloc *r,uintptr_t image,
    uintptr_t traps,uintptr_t data_traps,size_t page_size) {
    return r->kind==2 ? data_traps+page_size*r->value+r->addend :
           r->kind==1 ? traps+32*r->value : image+r->value;
}
static inline void tlou_boot_reloc_write(unsigned char *image,const Reloc *r,uintptr_t value) {
    uint64_t encoded=(uint64_t)value;
    memcpy(image+r->target,&encoded,sizeof(encoded));
}
/* Shared relocation resolution order: real HLE first, linked native export
 * second (when enabled), then the original unsupported-import trap.
 * A missing import must never become a successful stub. */
typedef uintptr_t (*TlouBootResolve)(const char *name,int is_data);
typedef enum {
    TLOU_RELOC_LOCAL=0, TLOU_RELOC_HOST=1, TLOU_RELOC_NATIVE=2, TLOU_RELOC_MISSING=4
} TlouRelocSource;
static inline const char *tlou_boot_reloc_source(const Reloc *r,
    uintptr_t image,uintptr_t traps,uintptr_t data_traps,size_t page_size,
    const Segment *segments,uint64_t ns,const char (*names)[128],
    const uint64_t *bindings,const uint64_t *binding_kinds,int native_libc,
    TlouBootResolve resolve,uintptr_t *out,TlouRelocSource *source) {
    *out=tlou_boot_reloc_default(r,image,traps,data_traps,page_size);
    *source=r->kind ? TLOU_RELOC_MISSING : TLOU_RELOC_LOCAL;
    if(!r->kind) return NULL;
    uintptr_t resolved=resolve(names[r->value],r->kind==2);
    if(resolved) {
        if(r->addend>UINTPTR_MAX-resolved) return "resolved import overflow";
        *out=resolved+r->addend;
        *source=TLOU_RELOC_HOST;
    } else if(native_libc && bindings[r->value]) {
        uint64_t address=bindings[r->value];
        if(binding_kinds[r->value]!=r->kind ||
           !tlou_boot_mapped(segments,ns,address,r->addend+1))
            return "native export kind/range mismatch";
        *out=image+address+r->addend;
        *source=TLOU_RELOC_NATIVE;
    }
    return NULL;
}

/* Preserve the PC probe's boolean API while reporting the actual choice to
 * the packaged inventory without a second resolver call. */
static inline const char *tlou_boot_reloc_resolve(const Reloc *r,
    uintptr_t image,uintptr_t traps,uintptr_t data_traps,size_t page_size,
    const Segment *segments,uint64_t ns,const char (*names)[128],
    const uint64_t *bindings,const uint64_t *binding_kinds,int native_libc,
    TlouBootResolve resolve,uintptr_t *out,int *resolved_import) {
    TlouRelocSource source;
    const char *error=tlou_boot_reloc_source(r,image,traps,data_traps,page_size,
        segments,ns,names,bindings,binding_kinds,native_libc,resolve,out,&source);
    *resolved_import=source==TLOU_RELOC_HOST || source==TLOU_RELOC_NATIVE;
    return error;
}

#endif
