/* SPDX-License-Identifier: GPL-2.0-or-later */
/* No title assets. Compare actual disk I/O through the packaged resolver
 * with the desktop runtime on the same sparse file. */
#include "guest_file.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
int tlou_app0_mount(const char *);
typedef int64_t (ABI *FileOpen)(const char *,int,int);
typedef int64_t (ABI *FileClose)(int);
typedef int64_t (ABI *FileRead)(int,void *,uint64_t);
typedef int64_t (ABI *FilePread)(int,void *,uint64_t,int64_t);
typedef int64_t (ABI *FileSeek)(int,int64_t,int);
typedef int64_t (ABI *FileStat)(const char *,GuestStat *);
typedef int64_t (ABI *FileFstat)(int,GuestStat *);
#define FERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define FFN(type,name) ((type)require_function(name))
typedef struct { FilePread at; int fd; int64_t offset; } AppReader;
static void *app0_reader(void *arg) {
    AppReader *r=arg;
    for (int i=0;i<128;i++) {
        char data[4];
        assert(r->at(r->fd,data,4,r->offset)==4 && !memcmp(data,"tail",4));
    }
    return NULL;
}
static void app0_test(void) {
    FileOpen kopen=FFN(FileOpen,"1G3lF1Gg1k8#libkernel");
    FileClose kclose=FFN(FileClose,"UK2Tl2DWUns#libkernel");
    FileRead kread=FFN(FileRead,"Cg4srZ6TKbU#libkernel");
    FilePread kat=FFN(FilePread,"+r3rMFwItV4#libkernel");
    FileSeek kseek=FFN(FileSeek,"oib76F-12fk#libkernel");
    FileStat kstat=FFN(FileStat,"eV9wAD2riIA#libkernel");
    FileFstat kfstat=FFN(FileFstat,"kBwCPsYX-m4#libkernel");
    FileOpen popen_guest=FFN(FileOpen,"wuCroIGjt2g#libScePosix");
    FileClose pclose_guest=FFN(FileClose,"bY-PO6JhzhQ#libScePosix");
    FileRead pread_guest=FFN(FileRead,"AqBioC2vF3I#libScePosix");
    FileRead internal=FFN(FileRead,"DRuBt2pvICk#libkernel");
    FileSeek pseek=FFN(FileSeek,"Oy6IpwgtYOk#libScePosix");
    assert(!tlou_boot_packaged_export("1G3lF1Gg1k8#libScePosix",0));
    assert(!tlou_boot_packaged_export("4wSze92BhLI#libkernel",0));
    char root[]="/tmp/tlou-files-XXXXXX",path[128],sub[128],link[128],alias[128];
    assert(mkdtemp(root));
    snprintf(sub,sizeof sub,"%s/test",root);
    snprintf(path,sizeof path,"%s/test/file",root);
    snprintf(link,sizeof link,"%s/link",root);
    snprintf(alias,sizeof alias,"%s/alias",root);
    assert(!mkdir(sub,0700));
    int host=open(path,O_CREAT|O_EXCL|O_RDWR,0600);
    int64_t far_offset=(INT64_C(1)<<32)+33;
    assert(host>=0 && write(host,"abcdefgh",8)==8 && pwrite(host,"tail",4,far_offset)==4);
    assert(!close(host) && !symlink("test/file",link) && !symlink("test",alias));
    const char *name="/app0/test/file";
    assert(kopen(name,0,0)==FERR(2));
    assert(!tlou_app0_mount(root) && !runtime_file_mount("/app0",root));
    int pc=(int)runtime_file_open(name,0,0);
    int a=(int)kopen(name,0,0),b=(int)popen_guest("/hostapp/test/file",0,0);
    assert(pc>=3 && a>=3 && b>=3 && a!=b);
    assert(tlou_app0_mount(NULL)==EBUSY);
    struct { GuestStat s; uint64_t guard; } out={.guard=UINT64_MAX};
    GuestStat reference;
    assert(!runtime_file_fstat(pc,&reference) && !kfstat(a,&out.s));
    assert(out.s.size==far_offset+4 && out.s.size==reference.size && out.s.ino==reference.ino);
    assert(out.s.mtime.sec==reference.mtime.sec && out.s.blocks==reference.blocks);
    assert(out.guard==UINT64_MAX && !(out.s.mode&0222));
    assert(!kstat("./test//file",&out.s) && out.s.size==reference.size);
    assert(!kstat("/app0",&out.s) && S_ISDIR(out.s.mode));
    assert(kopen("/app0/test",0,0)==FERR(21) && kopen(name,0x20000,0)==FERR(20));
    char x[9]={0},y[9]={0};
    assert(runtime_file_read(pc,x,3)==3 && kread(a,y,3)==3 && !memcmp(x,y,3));
    assert(runtime_file_pread(pc,x,8,far_offset)==4 && kat(a,y,8,far_offset)==4);
    assert(!memcmp(y,"tail",4) && !memcmp(x,y,4));
    assert(kseek(a,0,1)==3 && runtime_file_lseek(pc,0,1)==3);
    assert(kread(a,y,3)==3 && !memcmp(y,"def",3));
    assert(pread_guest(b,y,2)==2 && !memcmp(y,"ab",2));
    assert(pseek(b,-4,2)==far_offset && internal(b,y,8)==4 && !memcmp(y,"tail",4));
    assert(kread(b,y,1)==0 && kread(a,NULL,0)==0);
    assert(kread(a,NULL,1)==FERR(14) && kat(a,y,1,-1)==FERR(22));
    assert(kseek(a,INT64_MIN,1)==FERR(22) && kseek(a,INT64_MAX,2)==FERR(84));
    assert(kseek(a,0,1)==6 && kseek(a,0,3)==FERR(22));
    AppReader reader={kat,a,far_offset};
    pthread_t worker;
    assert(!pthread_create(&worker,NULL,app0_reader,&reader));
    for (int i=0;i<128;i++) {
        assert(kseek(a,0,0)==0 && kread(a,y,8)==8 && !memcmp(y,"abcdefgh",8));
    }
    assert(!pthread_join(worker,NULL) && kseek(a,0,1)==8);
    assert(!runtime_file_close(pc) && !pclose_guest(b) && !kclose(a));
    *runtime_errno()=17;
    assert(kclose(a)==FERR(9) && *runtime_errno()==17);
    assert(internal(a,y,1)==-1 && *runtime_errno()==9);
    assert(popen_guest("missing",0,0)==-1 && *runtime_errno()==2);
    assert(popen_guest(name,0x400,0)==-1 && *runtime_errno()==30);
    assert(kopen(name,1,0)==FERR(30) && kopen(name,0x200,0)==FERR(30));
    assert(!kstat(name,&out.s) && out.s.size==far_offset+4);
    assert(kopen("/app0x/test/file",0,0)==FERR(2));
    assert(kopen("/app0/../test/file",0,0)==FERR(13));
    assert(kopen("test\\file",0,0)==FERR(13) && kopen("test/file:stream",0,0)==FERR(13));
    assert(kopen("NuL.txt",0,0)==FERR(13) && kopen("test/Com1",0,0)==FERR(13));
    assert(kopen("test/file/",0,0)==FERR(20));
    assert(kopen("link",0,0)==FERR(62) && kopen("alias/file",0,0)==FERR(20));
    char long_path[1100];
    memset(long_path,'x',sizeof long_path-1);
    long_path[sizeof long_path-1]=0;
    assert(kopen(long_path,0,0)==FERR(63));
    assert(tlou_app0_mount(path)==ENOTDIR && kopen(name,0,0)==FERR(2));
    assert(!tlou_app0_mount(NULL));
    runtime_file_unmount("/app0");
    assert(!unlink(link) && !unlink(alias) && !unlink(path) && !rmdir(sub) && !rmdir(root));
    puts("PASS: read-only app0, desktop parity, 64-bit sparse reads, stat, errno and path boundaries");
}
#undef FERR
#undef FFN
