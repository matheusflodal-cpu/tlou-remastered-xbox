/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Read-only app0 and separate writable temp0 for the probe. Share guest stat,
 * mount aliases and both ABI error conventions with runtime_file.c. Only
 * the loader supplies a root. Never resolve a guest path from the host cwd. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_file.h"
#include "guest_utimes.h"
#include "guest_directory.h"
#include "rwlock_rp.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
enum { PATH_BYTES=1024, FILE_LIMIT=1024, HOST_SET_TIMES=1<<27 };

#ifdef TLOU_UWP
#include <wchar.h>
typedef HANDLE HostFile;
#define INVALID_HOST INVALID_HANDLE_VALUE
static wchar_t app_root[PATH_BYTES],temp_root[PATH_BYTES];
static HostFile mounted=INVALID_HOST,temporary=INVALID_HOST;
static void release_file(HostFile h) { CloseHandle(h); }
static int windows_error(void) {
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return ENOENT;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: return EACCES;
    case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: return EEXIST;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return ENOSPC;
    case ERROR_DIR_NOT_EMPTY: return ENOTEMPTY;
    case ERROR_NOT_SAME_DEVICE: return EXDEV;
    case ERROR_DIRECTORY: return ENOTDIR;
    case ERROR_INVALID_NAME: return EINVAL;
    case ERROR_FILENAME_EXCED_RANGE: return ENAMETOOLONG;
    case ERROR_TOO_MANY_OPEN_FILES: return EMFILE;
    default: return EIO;
    }
}
static GuestTimespec guest_time(LARGE_INTEGER t) {
    return (GuestTimespec){t.QuadPart/10000000-INT64_C(11644473600),
                           (t.QuadPart%10000000)*100};
}
static int host_info(HostFile h,int temp,GuestStat *s) {
    FILE_BASIC_INFO b;
    FILE_STANDARD_INFO f;
    int error=0;
    if (GetFileType(h)!=FILE_TYPE_DISK) error=EACCES;
    else if (!GetFileInformationByHandleEx(h,FileBasicInfo,&b,sizeof(b)) ||
             !GetFileInformationByHandleEx(h,FileStandardInfo,&f,sizeof(f))) error=windows_error();
    else if (b.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) error=EACCES;
    else if (temp && !f.Directory && f.NumberOfLinks>1) error=EACCES;
    if (error) return error;
    *s=(GuestStat){.mode=f.Directory ? 0040555 : 0100444,.nlink=(uint16_t)f.NumberOfLinks,
        .size=f.EndOfFile.QuadPart,.blocks=f.AllocationSize.QuadPart/512,.blksize=4096,
        .atime=guest_time(b.LastAccessTime),.mtime=guest_time(b.LastWriteTime),
        .ctime=guest_time(b.ChangeTime),.birthtime=guest_time(b.CreationTime)};
    if (temp) s->mode|=0200;
    return 0;
}
/* Pin each parent without delete sharing. Never truncate in CreateFile2:
 * check the opened handle for aliases before changing any bytes. */
static int open_component(const wchar_t *path,int directory,int temp,int flags,HostFile *out,GuestStat *s) {
    CREATEFILE2_EXTENDED_PARAMETERS p={0};
    p.dwSize=sizeof(p);
    p.dwFileFlags=FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS;
    DWORD access=GENERIC_READ;
    if (temp && (flags&3)) access|=GENERIC_WRITE;
    if (temp && (flags&HOST_SET_TIMES)) access|=FILE_WRITE_ATTRIBUTES;
    DWORD creation=OPEN_EXISTING;
    if (temp && (flags&0x200)) creation=(flags&0x800) ? CREATE_NEW : OPEN_ALWAYS;
    DWORD share=FILE_SHARE_READ;
    if (temp) share|=FILE_SHARE_WRITE;
    /* Keep directory ancestors pinned. Open temporary leaves may be
     * renamed or unlinked without invalidating outstanding guest reads. */
    if (temp && !directory) share|=FILE_SHARE_DELETE;
    HANDLE h=CreateFile2(path,access,share,creation,&p);
    if (h==INVALID_HANDLE_VALUE) return windows_error();
    int error=host_info(h,temp,s);
    if (!error && directory && !(s->mode&0040000)) error=ENOTDIR;
    if (error) { CloseHandle(h); return error; }
    *out=h;
    return 0;
}
typedef struct {
    wchar_t path[PATH_BYTES*2+1];
    HostFile parents[PATH_BYTES/2];
    unsigned count;
} PinnedPath;
static void unpin_path(PinnedPath *p) {
    while (p->count) release_file(p->parents[--p->count]);
}
/* Input is the validated, slash-normalized path relative to a mounted
 * root. Hold all checked ancestors until the final operation completes. */
static int pin_path(PinnedPath *p,char *relative,int temp) {
    const wchar_t *root=temp ? temp_root : app_root;
    size_t n=wcslen(root);
    memcpy(p->path,root,(n+1)*sizeof(*root));
    p->count=0;
    while (*relative) {
        char *slash=strchr(relative,'/');
        if (slash) *slash=0;
        p->path[n++]=L'\\';
        int len=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,relative,-1,p->path+n,
                                    (int)(sizeof(p->path)/sizeof(*p->path)-n));
        if (!len) return EINVAL;
        n+=(size_t)len-1;
        if (!slash) break;
        GuestStat stat;
        int e=open_component(p->path,1,temp,0,&p->parents[p->count],&stat);
        if (e) return e;
        ++p->count;
        relative=slash+1;
    }
    return 0;
}
static int host_open(char *relative,int temp,int flags,HostFile *out,GuestStat *s) {
    PinnedPath p;
    int error=pin_path(&p,relative,temp);
    if (!error) error=open_component(p.path,0,temp,flags,out,s);
    unpin_path(&p);
    return error;
}
static int64_t host_at(HostFile h,void *buf,uint32_t size,int64_t off) {
    LARGE_INTEGER pos;
    pos.QuadPart=off;
    DWORD n=0;
    if (!SetFilePointerEx(h,pos,NULL,FILE_BEGIN) || !ReadFile(h,buf,size,&n,NULL))
        return -windows_error();
    return n;
}
#else
#include <fcntl.h>
#include <unistd.h>
typedef int HostFile;
#define INVALID_HOST (-1)
static HostFile mounted=INVALID_HOST,temporary=INVALID_HOST;
static void release_file(HostFile h) { close(h); }
static int host_info(HostFile h,int temp,GuestStat *s) {
    struct stat st;
    if (fstat(h,&st)) return errno;
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return EACCES;
    if (temp && S_ISREG(st.st_mode) && st.st_nlink>1) return EACCES;
    *s=(GuestStat){.dev=(uint32_t)st.st_dev,.ino=(uint32_t)st.st_ino,
        .mode=(uint16_t)(temp ? st.st_mode : st.st_mode & ~0222),.nlink=(uint16_t)st.st_nlink,
        .size=st.st_size,.blocks=st.st_blocks,.blksize=(uint32_t)st.st_blksize,
        .atime={st.st_atim.tv_sec,st.st_atim.tv_nsec},
        .mtime={st.st_mtim.tv_sec,st.st_mtim.tv_nsec},
        .ctime={st.st_ctim.tv_sec,st.st_ctim.tv_nsec}};
    s->birthtime=s->ctime;
    return 0;
}
static int host_open(char *relative,int temp,int flags,HostFile *out,GuestStat *s) {
    int root=temp ? temporary : mounted;
    int dir=root;
    for (;;) {
        char *slash=strchr(relative,'/');
        if (slash) *slash=0;
        int mode=O_RDONLY;
        if (temp && !slash) {
            if (flags&3) mode=O_RDWR;
            if (flags&0x200) mode|=O_CREAT|((flags&0x800) ? O_EXCL : 0);
        }
        int h=openat(dir,*relative ? relative : ".",mode|O_CLOEXEC|O_NOFOLLOW|
                     O_NONBLOCK|(slash ? O_DIRECTORY : 0),0600);
        int e=errno;
        if (dir!=root) close(dir);
        if (h<0) return e;
        if (!slash) {
            e=host_info(h,temp,s);
            if (e) { close(h); return e; }
            *out=h;
            return 0;
        }
        dir=h;
        relative=slash+1;
    }
}
static int64_t host_at(HostFile h,void *buf,uint32_t size,int64_t off) {
    ssize_t n=pread(h,buf,size,off);
    return n<0 ? -errno : n;
}
#endif

typedef struct { int used,temp,flags; HostFile h; GuestStat stat; int64_t pos; Listing *dir; size_t cursor; } AppFile;
static AppFile files[FILE_LIMIT];
static RpWaitMutex guard=RP_MUTEX_INIT;
/* Configuration precedes worker creation. A failed mount must not retain
 * the previous title's root. A null root explicitly detaches the mount. */
#ifdef TLOU_UWP
typedef wchar_t HostChar;
#else
typedef char HostChar;
#endif
static int mount_root(const HostChar *path,int temp) {
    for (int i=3;i<FILE_LIMIT;i++) if (files[i].used) return EBUSY;
    HostFile *dest=temp ? &temporary : &mounted;
    if (*dest!=INVALID_HOST) release_file(*dest);
    *dest=INVALID_HOST;
    if (!path) return 0;
#ifdef TLOU_UWP
    wchar_t *root=temp ? temp_root : app_root;
    size_t n=wcslen(path);
    if (n>=PATH_BYTES) return ENAMETOOLONG;
    memcpy(root,path,(n+1)*sizeof(*root));
    GuestStat s;
    return open_component(root,1,temp,0,dest,&s);
#else
    *dest=open(path,O_DIRECTORY|O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    return *dest<0 ? errno : 0;
#endif
}
int tlou_app0_mount(const HostChar *path) { return mount_root(path,0); }
int tlou_temp0_mount(const HostChar *path) { return mount_root(path,1); }
static int temp_path(const char *p) {
    return p && !strncmp(p,"/temp0",6) && (!p[6] || p[6]=='/');
}
/* A DOS device name can bypass ordinary path interpretation on Windows.
 * Apply the same filtering on both hosts before opening any component. */
static int device_component(const char *part,size_t len) {
    char stem[8]={0};
    size_t n=0;
    while (n<len && part[n]!='.' && part[n]!=' ') {
        if (n>=sizeof(stem)-1) return 0;
        unsigned char c=(unsigned char)part[n];
        stem[n++]=(char)(c>='a' && c<='z' ? c-'a'+'A' : c);
    }
    if (!strcmp(stem,"CON") || !strcmp(stem,"PRN") || !strcmp(stem,"AUX") ||
        !strcmp(stem,"NUL") || !strcmp(stem,"CONIN$") || !strcmp(stem,"CONOUT$")) return 1;
    if (strncmp(stem,"COM",3) && strncmp(stem,"LPT",3)) return 0;
    if (n==4 && stem[3]>='0' && stem[3]<='9') return 1;
    return n==5 && (unsigned char)stem[3]==0xc2 && ((unsigned char)stem[4]==0xb9 ||
           (unsigned char)stem[4]==0xb2 || (unsigned char)stem[4]==0xb3);
}
static int relative_path(const char *p,char rel[PATH_BYTES],int *directory_only) {
    size_t n=0;
    while (*p) {
        if (*p=='/') { ++p; continue; }
        const char *start=p;
        while (*p && *p!='/') {
            if ((unsigned char)*p<32 || strchr("\\:*?\"<>|",*p)) return EACCES;
            if (p-start>=PATH_BYTES-1) return ENAMETOOLONG;
            ++p;
        }
        size_t len=(size_t)(p-start);
        if (len==1 && *start=='.') continue;
        if (p[-1]=='.' || p[-1]==' ' || device_component(start,len)) return EACCES;
        if (n+len+(n!=0)>=PATH_BYTES) return ENAMETOOLONG;
        if (n) rel[n++]='/';
        memcpy(rel+n,start,len);
        n+=len;
    }
    rel[n]=0;
    *directory_only=!n || p[-1]=='/' || (p[-1]=='.' && p[-2]=='/');
    return 0;
}
static int lookup(const char *p,int flags,HostFile *h,GuestStat *s) {
    if (!p) return EFAULT;
    int temp=temp_path(p);
    if (temp) {
        if (temporary==INVALID_HOST) return ENOENT;
        p+=6;
    } else {
        if (!game_path(p) || mounted==INVALID_HOST) return ENOENT;
        if (*p=='/') p+=p[1]=='a' ? 5 : 8;
    }
    char rel[PATH_BYTES];
    int directory_only;
    int e=relative_path(p,rel,&directory_only);
    if (e) return e;
    if (temp && (flags&(3|0x200|0x400)) && (directory_only || (flags&0x20000))) return EISDIR;
    int error=host_open(rel,temp,flags,h,s);
    if (!error && directory_only && (s->mode&0170000)!=0040000) {
        release_file(*h);
        return ENOTDIR;
    }
    return error;
}
static AppFile *descriptor(int fd) {
    return fd>=3 && fd<FILE_LIMIT && files[fd].used ? &files[fd] : NULL;
}
static int is_dir(const GuestStat *s) { return (s->mode&0170000)==0040000; }
#include "app0_directory.inc"
static void app_file_release(AppFile *f) {
    release_file(f->h);
    free_listing(f->dir);
    *f=(AppFile){0};
}
#include "temp0.inc"
#include "temp_paths.inc"
static int64_t do_open(const char *p,int flags,int mode) {
    (void)mode;
    int temp=temp_path(p);
    if (!temp && (flags&(3|8|0x200|0x400|0x800))) return -EROFS;
    if ((flags&3)==3 || (flags&~(3|4|8|0x80|0x200|0x400|0x800|0x20000))) return -EINVAL;
    if ((flags&0x400) && !(flags&3)) return -EINVAL;
    AppFile f={.used=1,.temp=temp,.flags=flags};
    /* Reserve capacity before create/truncate. A failed open on a full
     * table must not modify the file. Serialize with other file operations. */
    rp_wait_lock(&guard);
    int fd=3;
    while (fd<FILE_LIMIT && files[fd].used) ++fd;
    if (fd==FILE_LIMIT) { rp_wait_unlock(&guard); return -EMFILE; }
    int e=lookup(p,flags,&f.h,&f.stat);
    if (!e) {
        if (is_dir(&f.stat)) e=(flags&3) ? EISDIR : app_directory(f.h,&f.dir);
        else if (flags&0x20000) e=ENOTDIR;
        else if (flags&0x400) e=host_resize(f.h,0);
        if (e) app_file_release(&f);
        else files[fd]=f;
    }
    rp_wait_unlock(&guard);
    return e ? -e : fd;
}
static int64_t do_close(int fd) {
    rp_wait_lock(&guard);
    AppFile *f=descriptor(fd);
    if (f) app_file_release(f);
    rp_wait_unlock(&guard);
    return f ? 0 : -EBADF;
}
static int64_t do_fstat(int fd,GuestStat *s) {
    if (!s) return -EFAULT;
    rp_wait_lock(&guard);
    AppFile *f=descriptor(fd);
    int e=f ? refresh_file(f) : EBADF;
    if (!e) *s=f->stat;
    rp_wait_unlock(&guard);
    return -e;
}
static int64_t do_stat(const char *p,GuestStat *s) {
    if (!s) return -EFAULT;
    HostFile h;
    int e=lookup(p,0,&h,s);
    if (!e) release_file(h);
    return -e;
}
static int64_t do_lseek(int fd,int64_t offset,int whence) {
    rp_wait_lock(&guard);
    AppFile *f=descriptor(fd);
    int64_t r=-EBADF;
    if (f && f->dir) {
        if (whence || offset<0) r=-EINVAL;
        else { f->cursor=(size_t)offset; r=offset; }
    } else if (f) {
        int e=whence==2 ? refresh_file(f) : 0;
        int64_t base=whence==2 ? f->stat.size : whence==1 ? f->pos : 0;
        if (e) r=-e;
        else if (whence<0 || whence>2 || offset < -base) r=-EINVAL;
        else if (offset>INT64_MAX-base) r=-EOVERFLOW;
        else r=f->pos=base+offset;
    }
    rp_wait_unlock(&guard);
    return r;
}
/* Each read uses an explicit host offset. The lock serializes close and
 * cursor changes, including the Win32 seek/read pair. */
static int64_t transfer(int fd,void *buf,uint64_t size,int64_t off,int advance) {
    rp_wait_lock(&guard);
    AppFile *f=descriptor(fd);
    int64_t r=-EBADF;
    if (f && f->dir) r=-EISDIR;
    else if (f && (f->flags&3)==1) r=-EBADF;
    else if (f) {
        int e=refresh_file(f);
        if (advance) off=f->pos;
        if (e) r=-e;
        else if (off<0 || size>INT64_MAX) r=-EINVAL;
        else if (size && !buf) r=-EFAULT;
        else if (!size || off>=f->stat.size) r=0;
        else {
            uint32_t count=(uint32_t)(size>0x7ffff000 ? 0x7ffff000 : size);
            if (count>f->stat.size-off) count=(uint32_t)(f->stat.size-off);
            r=host_at(f->h,buf,count,off);
            if (advance && r>0) f->pos+=r;
        }
    }
    rp_wait_unlock(&guard);
    return r;
}
static int64_t do_read(int fd,void *buf,uint64_t n) { return transfer(fd,buf,n,0,1); }
static int64_t do_pread(int fd,void *buf,uint64_t n,int64_t off) { return transfer(fd,buf,n,off,0); }
static int64_t do_getdents(int fd,char *buffer,uint64_t n,int64_t *base) {
    rp_wait_lock(&guard);
    AppFile *f=descriptor(fd);
    int64_t result=f ? listing_read(f->dir,&f->cursor,buffer,n,base) : -EBADF;
    rp_wait_unlock(&guard);
    return result;
}
#include "file_read_abi.inc"
static int64_t do_utimes(const char *p,const GuestTimeval *times) {
    if (!p) return -EFAULT;
    if (!temp_path(p)) return game_path(p) ? -EROFS : -ENOENT;
    GuestFileTimes update;
    int e=guest_file_times(times,&update);
    if (e) return -e;
    rp_wait_lock(&guard);
    TempTarget target={0};
    e=temp_name(p,&target);
    if (!e) {
        GuestStat s;
        HostFile h;
        e=host_open(target.relative,1,HOST_SET_TIMES,&h,&s);
        if (!e) {
            if (target.directory_only && !is_dir(&s)) e=ENOTDIR;
            else if (!guest_set_times(h,&update)) {
#ifdef TLOU_UWP
                e=windows_error();
#else
                e=errno;
#endif
            }
            release_file(h);
        }
    }
    rp_wait_unlock(&guard);
    return -e;
}
#include "file_write_abi.inc"
uintptr_t tlou_app0_import(const char *name) {
    if (!strcmp(name,"0Cq8ipKr9n0#libkernel")) return (uintptr_t)sce_utimes;
    if (!strcmp(name,"52NcYU9+lEo#libkernel")) return (uintptr_t)sce_rename;
    if (!strcmp(name,"AUXVxWeJU-A#libkernel")) return (uintptr_t)sce_unlink;
    if (!strcmp(name,"1-LFLmRFxxM#libkernel")) return (uintptr_t)sce_mkdir;
    if (!strcmp(name,"naInUjYt3so#libkernel")) return (uintptr_t)sce_rmdir;
    if (!strcmp(name,"4wSze92BhLI#libkernel")) return (uintptr_t)sce_write;
    if (!strcmp(name,"nKWi-N2HBV4#libkernel")) return (uintptr_t)sce_pwrite;
    if (!strcmp(name,"VW3TVZiM4-E#libkernel")) return (uintptr_t)sce_ftruncate;
    if (!strcmp(name,"WlyEA-sLDf0#libkernel")) return (uintptr_t)sce_truncate;
    if (!strcmp(name,"fTx66l5iWIA#libkernel")) return (uintptr_t)sce_fsync;
    if (!strcmp(name,"juWbTNM+8hw#libScePosix")) return (uintptr_t)posix_fsync;
    if (!strcmp(name,"FN4gaPmuFV8#libScePosix") ||
        !strcmp(name,"FxVZqBAA7ks#libkernel")) return (uintptr_t)posix_write;
    if (!strcmp(name,"taRWhTJFTgE#libkernel")) return (uintptr_t)sce_getdents;
    if (!strcmp(name,"1G3lF1Gg1k8#libkernel")) return (uintptr_t)sce_open;
    if (!strcmp(name,"UK2Tl2DWUns#libkernel")) return (uintptr_t)sce_close;
    if (!strcmp(name,"Cg4srZ6TKbU#libkernel")) return (uintptr_t)sce_read;
    if (!strcmp(name,"eV9wAD2riIA#libkernel")) return (uintptr_t)sce_stat;
    if (!strcmp(name,"kBwCPsYX-m4#libkernel")) return (uintptr_t)sce_fstat;
    if (!strcmp(name,"+r3rMFwItV4#libkernel")) return (uintptr_t)sce_pread;
    if (!strcmp(name,"oib76F-12fk#libkernel")) return (uintptr_t)sce_lseek;
    if (!strcmp(name,"wuCroIGjt2g#libScePosix")) return (uintptr_t)posix_open;
    if (!strcmp(name,"bY-PO6JhzhQ#libScePosix")) return (uintptr_t)posix_close;
    if (!strcmp(name,"Oy6IpwgtYOk#libScePosix")) return (uintptr_t)posix_lseek;
    if (!strcmp(name,"AqBioC2vF3I#libScePosix") ||
        !strcmp(name,"DRuBt2pvICk#libkernel")) return (uintptr_t)posix_read;
    return 0;
}
