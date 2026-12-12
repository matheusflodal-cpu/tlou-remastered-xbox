/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Only mutate entries below /temp0. Names on both sides of a rename must
 * pass the same component checks as open. Never delete a destination as
 * a workaround for a failed host rename. */
enum TempOp { TEMP_MKDIR, TEMP_RMDIR, TEMP_UNLINK, TEMP_RENAME };
typedef struct {
    char relative[PATH_BYTES];
    int directory_only,exists,directory;
#ifdef TLOU_UWP
    PinnedPath pinned;
#else
    int parent;
    const char *leaf;
#endif
} TempTarget;

static int temp_name(const char *path,TempTarget *t) {
    if (!path) return EFAULT;
    if (!temp_path(path)) return game_path(path) ? EROFS : ENOENT;
    if (temporary==INVALID_HOST) return ENOENT;
    int e=relative_path(path+6,t->relative,&t->directory_only);
    if (e) return e;
    if (!t->relative[0]) return EBUSY;
    /* Removing "dir/." must never remove dir itself. */
    size_t n=strlen(path);
    while (n && path[n-1]=='/') --n;
    if (n>=2 && path[n-1]=='.' && path[n-2]=='/') return EINVAL;
    return 0;
}
#ifdef TLOU_UWP
static void temp_release(TempTarget *t) { unpin_path(&t->pinned); }
static int temp_prepare(TempTarget *t) {
    int e=pin_path(&t->pinned,t->relative,1);
    if (e) return e;
    GuestStat meta;
    HostFile h;
    e=open_component(t->pinned.path,0,1,0,&h,&meta);
    if (e==ENOENT) return 0;
    if (e) return e;
    release_file(h);
    t->exists=1;
    t->directory=is_dir(&meta);
    return 0;
}
static int temp_apply(enum TempOp op,const TempTarget *a,const TempTarget *b) {
    const wchar_t *path=a->pinned.path;
    BOOL ok;
    switch (op) {
    case TEMP_MKDIR: ok=CreateDirectoryW(path,NULL); break;
    case TEMP_RMDIR: ok=RemoveDirectoryW(path); break;
    case TEMP_UNLINK: ok=DeleteFileW(path); break;
    case TEMP_RENAME: ok=MoveFileExW(path,b->pinned.path,MOVEFILE_REPLACE_EXISTING); break;
    default: return EINVAL;
    }
    return ok ? 0 : windows_error();
}
#else
static void temp_release(TempTarget *t) {
    if (t->leaf && t->parent!=temporary) close(t->parent);
}
static int temp_prepare(TempTarget *t) {
    /* Walk using openat and O_NOFOLLOW. Keep the parent descriptor until
     * the operation completes, even for a missing destination leaf. */
    char *slash=strrchr(t->relative,'/');
    if (slash) {
        *slash=0;
        GuestStat meta;
        int e=host_open(t->relative,1,0,&t->parent,&meta);
        if (e) return e;
        t->leaf=slash+1;
        if (!is_dir(&meta)) return ENOTDIR;
    } else {
        t->parent=temporary;
        t->leaf=t->relative;
    }
    struct stat st;
    if (fstatat(t->parent,t->leaf,&st,AT_SYMLINK_NOFOLLOW))
        return errno==ENOENT ? 0 : errno;
    t->exists=1;
    t->directory=S_ISDIR(st.st_mode);
    if (!t->directory && (!S_ISREG(st.st_mode) || st.st_nlink!=1)) return EACCES;
    return 0;
}
static int temp_apply(enum TempOp op,const TempTarget *a,const TempTarget *b) {
    int rc;
    switch (op) {
    case TEMP_MKDIR: rc=mkdirat(a->parent,a->leaf,0700); break;
    case TEMP_RMDIR: rc=unlinkat(a->parent,a->leaf,AT_REMOVEDIR); break;
    case TEMP_UNLINK: rc=unlinkat(a->parent,a->leaf,0); break;
    case TEMP_RENAME: rc=renameat(a->parent,a->leaf,b->parent,b->leaf); break;
    default: return EINVAL;
    }
    return rc ? errno : 0;
}
#endif
static int64_t temp_modify(enum TempOp op,const char *from,const char *to) {
    TempTarget a={0},b={0};
    rp_wait_lock(&guard);
    int e=temp_name(from,&a);
    if (!e && op==TEMP_RENAME) e=temp_name(to,&b);
    if (!e) e=temp_prepare(&a);
    if (!e && op==TEMP_MKDIR && a.exists) e=EEXIST;
    if (!e && op!=TEMP_MKDIR) {
        if (!a.exists) e=ENOENT;
        else if (!a.directory && (a.directory_only || op==TEMP_RMDIR)) e=ENOTDIR;
        else if (a.directory && op==TEMP_UNLINK) e=EISDIR;
    }
    if (!e && op==TEMP_RENAME) {
        e=temp_prepare(&b);
        if (!e && !a.directory && b.directory_only) e=ENOTDIR;
        if (!e && b.exists && a.directory!=b.directory) e=b.directory ? EISDIR : ENOTDIR;
    }
    if (!e) e=temp_apply(op,&a,&b);
    temp_release(&b);
    temp_release(&a);
    rp_wait_unlock(&guard);
    return -e;
}
static int64_t path_op(const char *path,int op,int mode) {
    (void)mode; /* The packaged temporary root is private to the app. */
    return temp_modify((enum TempOp)op,path,NULL);
}
static int64_t do_rename(const char *from,const char *to) {
    return temp_modify(TEMP_RENAME,from,to);
}
