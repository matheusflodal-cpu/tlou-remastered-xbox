/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Read each directory once from its validated handle. Keep the guest's
 * entry indices stable across paging, seeks and subsequent host changes. */
typedef struct {
    Listing *list;
    size_t capacity,used,bytes;
} AppDirectory;
static int app_append(AppDirectory *d,const char *name,unsigned char type) {
    size_t n=strlen(name);
    if (n>255) return ENAMETOOLONG; /* Never manufacture a truncated alias. */
    if (!n) return EIO;
    if (strcmp(name,".") && strcmp(name,"..")) {
        if (name[n-1]=='.' || name[n-1]==' ' || device_component(name,n)) return 0;
        for (size_t i=0;i<n;i++)
            if ((unsigned char)name[i]<32 || strchr("/\\:*?\"<>|",name[i])) return 0;
    }
    Listing *l=d->list;
    if (l->count==UINT32_MAX || d->used>SIZE_MAX-n-1) return EOVERFLOW;
    if (l->count==d->capacity) {
        size_t cap=d->capacity ? 2*d->capacity : 32;
        size_t *offsets=realloc(l->offsets,cap*sizeof(*offsets));
        if (!offsets) return ENOMEM;
        l->offsets=offsets;
        unsigned char *types=realloc(l->types,cap);
        if (!types) return ENOMEM;
        l->types=types;
        d->capacity=cap;
    }
    if (d->bytes-d->used<n+1) {
        size_t cap=d->bytes ? d->bytes*2 : 512;
        if (cap<d->used+n+1) return EOVERFLOW;
        char *names=realloc(l->names,cap);
        if (!names) return ENOMEM;
        l->names=names;
        d->bytes=cap;
    }
    l->types[l->count]=type;
    l->offsets[l->count++]=d->used;
    memcpy(l->names+d->used,name,n+1);
    d->used+=n+1;
    return 0;
}
#ifdef TLOU_UWP
#include "directory_batch.h"
_Static_assert(offsetof(FILE_ID_BOTH_DIR_INFO,FileAttributes)==DIR_ATTRIBUTES &&
               offsetof(FILE_ID_BOTH_DIR_INFO,FileNameLength)==DIR_NAME_LENGTH &&
               offsetof(FILE_ID_BOTH_DIR_INFO,FileName)==DIR_NAME &&
               sizeof(wchar_t)==2,"Windows directory layout");
static int app_scan(HostFile h,AppDirectory *d) {
    uint64_t batch[1024]; /* SDK requires eight-byte alignment. */
    for (;;) {
        if (!GetFileInformationByHandleEx(h,FileIdBothDirectoryInfo,batch,sizeof(batch))) {
            if (GetLastError()==ERROR_NO_MORE_FILES) return 0;
            return windows_error();
        }
        size_t pos=0;
        for (;;) {
            DirectoryRecord r;
            int e=directory_record((const unsigned char *)batch+pos,sizeof(batch)-pos,&r);
            if (e) return e;
            if (!(r.attributes&FILE_ATTRIBUTE_REPARSE_POINT)) {
                wchar_t wide[255];
                char name[256];
                if (r.bytes>sizeof(wide)) return ENAMETOOLONG;
                memcpy(wide,r.name,r.bytes);
                int len=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide,(int)(r.bytes/2),
                                            name,255,NULL,NULL);
                if (!len) return GetLastError()==ERROR_INSUFFICIENT_BUFFER ? ENAMETOOLONG : EIO;
                name[len]=0;
                e=app_append(d,name,(r.attributes&FILE_ATTRIBUTE_DIRECTORY) ? 4 : 8);
                if (e) return e;
            }
            if (!r.next) break;
            pos+=r.next;
        }
    }
}
#else
#include <dirent.h>
static int app_scan(HostFile h,AppDirectory *d) {
    int fd=dup(h);
    if (fd<0) return errno;
    DIR *dir=fdopendir(fd);
    if (!dir) { int e=errno; close(fd); return e; }
    int error=0;
    while (!error) {
        errno=0;
        struct dirent *de=readdir(dir);
        if (!de) { error=errno; break; }
        unsigned char type=de->d_type;
        if (type==DT_UNKNOWN) {
            struct stat st;
            if (fstatat(h,de->d_name,&st,AT_SYMLINK_NOFOLLOW)) {
                if (errno==ENOENT) continue;
                error=errno;
                break;
            }
            type=S_ISDIR(st.st_mode) ? DT_DIR : S_ISREG(st.st_mode) ? DT_REG : DT_UNKNOWN;
        }
        if (type==DT_REG || type==DT_DIR)
            error=app_append(d,de->d_name,type==DT_DIR ? 4 : 8);
    }
    closedir(dir);
    return error;
}
#endif
static int app_directory(HostFile h,Listing **out) {
    AppDirectory d={.list=calloc(1,sizeof(Listing))};
    if (!d.list) return ENOMEM;
    int error=app_scan(h,&d);
    if (error) free_listing(d.list);
    else *out=d.list;
    return error;
}
