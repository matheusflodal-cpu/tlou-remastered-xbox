/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Compare observable host timestamps and guest readback, not just return codes. */
#include "guest_utimes.h"
typedef int32_t (ABI *ChangeTimes)(const char *,const GuestTimeval *);
#define TIME_ERROR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
static void utimes_test(ChangeTimes change,int (*mount_test)(const char *),void (*unmount_test)(void),
                        int64_t (ABI *query)(const char *,GuestStat *)) {
    char root[]="/tmp/tlou-times-XXXXXX",file[160],dir[160],alias[160],linkpath[160],other[160];
    assert(mkdtemp(root));
    snprintf(dir,sizeof dir,"%s/sub",root);
    snprintf(file,sizeof file,"%s/sub/file",root);
    snprintf(alias,sizeof alias,"%s/alias",root);
    snprintf(linkpath,sizeof linkpath,"%s/symlink",root);
    snprintf(other,sizeof other,"%s/hard",root);
    assert(!mkdir(dir,0700));
    int fd=open(file,O_CREAT|O_EXCL|O_RDWR,0600);
    assert(fd>=0 && write(fd,"keep",4)==4);
    assert(!mount_test(root));
    const char *name="/temp0/sub/file";
    const GuestTimeval times[2]={{946684800,123456},{1600000000,654321}};
    int64_t ticks;
    assert(!guest_file_ticks((GuestTimeval){0,1},&ticks) && ticks==INT64_C(116444736000000010));
    assert(!guest_file_ticks((GuestTimeval){-1,999999},&ticks) && ticks==INT64_C(116444735999999990));
    assert(guest_file_ticks((GuestTimeval){-INT64_C(11644473600),0},&ticks)==EOVERFLOW);
    assert(guest_file_ticks((GuestTimeval){INT64_MIN,0},&ticks)==EOVERFLOW);
    assert(guest_file_ticks((GuestTimeval){INT64_MAX,999999},&ticks)==EOVERFLOW);
    assert(change(NULL,times)==TIME_ERROR(14));
    assert(change("/app0/sub/file",times)==TIME_ERROR(30));
    assert(change("/hostapp/sub/file",times)==TIME_ERROR(30));
    assert(change("sub/file",times)==TIME_ERROR(30));
    assert(change("/temp0/missing",times)==TIME_ERROR(2));
    assert(change("/temp0/sub/../sub/file",times)==TIME_ERROR(13));
    assert(change("/temp0/sub/file/",times)==TIME_ERROR(20));
    assert(!change(name,times));
    GuestStat guest;
    assert(!query(name,&guest) && guest.atime.sec==times[0].sec && guest.atime.nsec==123456000);
    assert(guest.mtime.sec==times[1].sec && guest.mtime.nsec==654321000);
    GuestTimeval invalid[2]={times[0],times[1]};
    invalid[0].sec=1;
    invalid[1].usec=1000000;
    assert(change(name,invalid)==TIME_ERROR(22));
    invalid[1].usec=-1;
    assert(change(name,invalid)==TIME_ERROR(22));
    invalid[1]=(GuestTimeval){INT64_MAX,0};
    assert(change(name,invalid)==TIME_ERROR(84));
    assert(!symlink(dir,alias) && !symlink(file,linkpath));
    assert(change("/temp0/alias/file",NULL)<0 && change("/temp0/symlink",NULL)<0);
    assert(!link(file,other));
    assert(change("/temp0/hard",NULL)==TIME_ERROR(13));
    assert(!unlink(other) && !unlink(linkpath) && !unlink(alias));
    struct stat st;
    assert(!fstat(fd,&st) && st.st_size==4 && lseek(fd,0,SEEK_CUR)==4);
    assert(st.st_atim.tv_sec==times[0].sec && st.st_atim.tv_nsec==123456000);
    assert(st.st_mtim.tv_sec==times[1].sec && st.st_mtim.tv_nsec==654321000);
    assert(!change("/temp0/sub",times));
    assert(!stat(dir,&st) && st.st_mtim.tv_sec==times[1].sec && st.st_mtim.tv_nsec==654321000);
    time_t before=time(NULL);
    assert(!change(name,NULL) && !fstat(fd,&st));
    assert(st.st_mtim.tv_sec>=before-1 && st.st_mtim.tv_sec<=time(NULL)+1);
    assert(st.st_atim.tv_sec==st.st_mtim.tv_sec);
    char data[4];
    assert(pread(fd,data,4,0)==4 && !memcmp(data,"keep",4));
    unmount_test();
    assert(!close(fd) && !unlink(file) && !rmdir(dir) && !rmdir(root));
    puts("PASS: import 74 changes real file and directory timestamps, rejects aliases and invalid pairs");
}
#undef TIME_ERROR
