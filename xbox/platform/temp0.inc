/* SPDX-License-Identifier: GPL-2.0-or-later */
/* /temp0 only. Caller holds guard for the complete seek, I/O and cursor
 * update, including writes at EOF through independent guest descriptors. */
static int refresh_file(AppFile *f) {
    return f->temp ? host_info(f->h,1,&f->stat) : 0;
}
static int host_resize(HostFile h,int64_t length) {
#ifdef TLOU_UWP
    LARGE_INTEGER end;
    end.QuadPart=length;
    if (!SetFilePointerEx(h,end,NULL,FILE_BEGIN) || !SetEndOfFile(h)) return windows_error();
#else
    if (ftruncate(h,length)) return errno;
#endif
    return 0;
}
static int host_flush(HostFile h) {
#ifdef TLOU_UWP
    return FlushFileBuffers(h) ? 0 : windows_error();
#else
    return fsync(h) ? errno : 0;
#endif
}
static int64_t host_put(HostFile h,const void *buf,uint32_t n,int64_t off) {
#ifdef TLOU_UWP
    LARGE_INTEGER pos;
    pos.QuadPart=off;
    DWORD done=0;
    if (!SetFilePointerEx(h,pos,NULL,FILE_BEGIN) || !WriteFile(h,buf,n,&done,NULL))
        return -windows_error();
    return done;
#else
    ssize_t done=pwrite(h,buf,n,off);
    return done<0 ? -errno : done;
#endif
}
static int write_access(AppFile *f) {
    if (!f || !f->temp || !(f->flags&3)) return EBADF;
    if (f->dir) return EISDIR;
    return refresh_file(f);
}
static int64_t do_fsync(int fd) {
    rp_wait_lock(&guard);
    AppFile *f=descriptor(fd);
    int e=write_access(f);
    if (!e) e=host_flush(f->h);
    rp_wait_unlock(&guard);
    return -e;
}
static int64_t do_ftruncate(int fd,int64_t length) {
    if (length<0) return -EINVAL;
    rp_wait_lock(&guard);
    AppFile *f=descriptor(fd);
    int e=write_access(f);
    if (!e) e=host_resize(f->h,length);
    rp_wait_unlock(&guard);
    return -e;
}
static int64_t do_truncate(const char *p,int64_t length) {
    if (!p) return -EFAULT;
    if (!temp_path(p)) return game_path(p) ? -EROFS : -ENOENT;
    if (length<0) return -EINVAL;
    rp_wait_lock(&guard);
    GuestStat st;
    HostFile h;
    int e=lookup(p,1,&h,&st);
    if (!e) {
        e=is_dir(&st) ? EISDIR : host_resize(h,length);
        release_file(h);
    }
    rp_wait_unlock(&guard);
    return -e;
}
static int64_t store_bytes(int fd,const void *buf,uint64_t size,int64_t off,int advance) {
    if (size>INT64_MAX || off<0) return -EINVAL;
    if (size && !buf) return -EFAULT;
    uint32_t n=(uint32_t)(size>0x7ffff000 ? 0x7ffff000 : size);
    if (fd==1 || fd==2) {
        if (!advance) return -ESPIPE;
        FILE *stream=fd==1 ? stdout : stderr;
#ifdef TLOU_UWP
        if (_fileno(stream)<0) return -EBADF;
#endif
        if (!n) return 0;
        errno=0;
        size_t done=fwrite(buf,1,n,stream);
        if (!done) return errno ? -errno : -EIO;
        if (fflush(stream)) return errno ? -errno : -EIO;
        return (int64_t)done;
    }
    rp_wait_lock(&guard);
    AppFile *f=descriptor(fd);
    int e=write_access(f);
    int64_t result=-e;
    if (!e && n) {
        if (advance) off=(f->flags&8) ? f->stat.size : f->pos;
        if (off>INT64_MAX-n) result=-EFBIG;
        else result=host_put(f->h,buf,n,off);
        if (result>0) {
            if (advance) f->pos=off+result;
            if ((f->flags&0x80) && (e=host_flush(f->h))) result=-e;
        }
    }
    rp_wait_unlock(&guard);
    return result;
}
static int64_t do_write(int fd,const void *buf,uint64_t size) {
    return store_bytes(fd,buf,size,0,1);
}
static int64_t do_pwrite(int fd,const void *buf,uint64_t size,int64_t off) {
    return store_bytes(fd,buf,size,off,0);
}
