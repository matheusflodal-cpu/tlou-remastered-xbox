/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Real files in two isolated fixture directories. No game or savedata. */
int tlou_temp0_mount(const char *);
typedef int64_t (ABI *GuestWrite)(int,const void *,uint64_t);
typedef int64_t (ABI *GuestPwrite)(int,const void *,uint64_t,int64_t);
typedef int64_t (ABI *GuestResize)(int,int64_t);
typedef int64_t (ABI *GuestTruncate)(const char *,int64_t);
typedef int64_t (ABI *GuestSync)(int);
typedef struct { GuestWrite put; int fd; unsigned char tag; } TempWriter;
static void *append_records(void *opaque) {
    TempWriter *job=opaque;
    for (unsigned char i=0;i<64;i++) {
        unsigned char record[2]={job->tag,i};
        assert(job->put(job->fd,record,2)==2);
    }
    return NULL;
}
#define TERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define TFN(type,name) ((type)require_function(name))
static void temp0_test(void) {
    FileOpen op=TFN(FileOpen,"1G3lF1Gg1k8#libkernel");
    FileClose cl=TFN(FileClose,"UK2Tl2DWUns#libkernel");
    FileSeek seek=TFN(FileSeek,"oib76F-12fk#libkernel");
    FileRead get=TFN(FileRead,"Cg4srZ6TKbU#libkernel");
    FileStat stat_path=TFN(FileStat,"eV9wAD2riIA#libkernel");
    FileFstat stat_fd=TFN(FileFstat,"kBwCPsYX-m4#libkernel");
    GuestWrite put=TFN(GuestWrite,"4wSze92BhLI#libkernel");
    GuestPwrite put_at=TFN(GuestPwrite,"nKWi-N2HBV4#libkernel");
    GuestResize resize=TFN(GuestResize,"VW3TVZiM4-E#libkernel");
    GuestTruncate truncate_path=TFN(GuestTruncate,"WlyEA-sLDf0#libkernel");
    GuestSync sync_fd=TFN(GuestSync,"fTx66l5iWIA#libkernel");
    GuestSync posix_sync=TFN(GuestSync,"juWbTNM+8hw#libScePosix");
    GuestWrite posix_put=TFN(GuestWrite,"FN4gaPmuFV8#libScePosix");
    GuestWrite internal=TFN(GuestWrite,"FxVZqBAA7ks#libkernel");
    assert(!tlou_boot_packaged_export("nKWi-N2HBV4#libScePosix",0));
    char app[]="/tmp/tlou-source-XXXXXX",tmp[]="/tmp/tlou-temp-XXXXXX";
    char source[128],scratch[128],soft[128],hard[128],alias[128];
    assert(mkdtemp(app) && mkdtemp(tmp));
    snprintf(source,sizeof source,"%s/block",app);
    snprintf(scratch,sizeof scratch,"%s/block",tmp);
    snprintf(soft,sizeof soft,"%s/soft",tmp);
    snprintf(hard,sizeof hard,"%s/hard",tmp);
    snprintf(alias,sizeof alias,"%s/alias",tmp);
    int host=open(source,O_CREAT|O_EXCL|O_WRONLY,0600);
    assert(host>=0 && write(host,"original",8)==8 && !close(host));
    assert(!link(source,hard) && !symlink(source,soft) && !symlink(app,alias));
    const char *path="/temp0/block";
    enum { RW=2, CREATE=0x200, TRUNC=0x400, EXCL=0x800, APPEND=8 };
    assert(!tlou_app0_mount(app));
    assert(op(path,RW|CREATE,0600)==TERR(2));
    assert(!tlou_temp0_mount(tmp));
    assert(op("/app0/block",RW|TRUNC,0)==TERR(30));
    assert(op("/hostapp/block",RW|CREATE,0)==TERR(30));
    assert(op("block",RW,0)==TERR(30) && truncate_path("block",1)==TERR(30));
    assert(op("/temp0/../block",RW|CREATE,0)==TERR(13));
    assert(op("/temp0/soft",RW|TRUNC,0)<0 && truncate_path("/temp0/soft",0)<0);
    assert(op("/temp0/alias/block",RW|TRUNC,0)<0);
    assert(op("/temp0/hard",RW|TRUNC,0)==TERR(13) && truncate_path("/temp0/hard",0)==TERR(13));
    assert(op("/temp0/block/",RW|CREATE,0)<0 && access(scratch,F_OK)<0);
    int original=(int)op("/app0/block",0,0);
    assert(original>=3 && put(original,"!",1)==TERR(9) && resize(original,0)==TERR(9));
    int a=(int)op(path,RW|CREATE|EXCL,0600);
    assert(a>=3 && op(path,RW|CREATE|EXCL,0)==TERR(17));
    int b=(int)op(path,0,0);
    assert(b>=3 && tlou_temp0_mount(NULL)==EBUSY);
    assert(put(a,NULL,0)==0 && put(a,NULL,1)==TERR(14));
    assert(put_at(a,"!",1,-1)==TERR(22) && put_at(a,"!",1,INT64_MAX)==TERR(27));
    assert(put(a,"abcdef",6)==6 && put_at(a,"XY",2,1)==2 && seek(a,0,1)==6);
    assert(internal(a,"!",1)==1 && !sync_fd(a));
    unsigned char bytes[256];
    GuestStat st;
    assert(!stat_fd(b,&st) && st.size==7 && get(b,bytes,10)==7 && !memcmp(bytes,"aXYdef!",7));
    assert(posix_put(b,"?",1)==-1 && *runtime_errno()==9);
    assert(resize(a,-1)==TERR(22) && !resize(a,3) && seek(a,0,1)==7);
    assert(!stat_path(path,&st) && st.size==3 && seek(b,0,2)==3);
    assert(posix_put(a,"z",1)==1 && !posix_sync(a));
    assert(get(b,bytes,5)==5 && !memcmp(bytes,"\0\0\0\0z",5));
    assert(!truncate_path(path,1) && !stat_fd(a,&st) && st.size==1);
    assert(!cl(a) && !cl(b) && posix_sync(a)==-1 && *runtime_errno()==9);
    a=(int)op(path,1|TRUNC|APPEND,0);
    b=(int)op(path,1|APPEND,0);
    assert(a>=3 && b>=3 && get(a,bytes,1)==TERR(9));
    TempWriter jobs[]={{put,a,0},{internal,b,1}};
    pthread_t workers[2];
    for (int i=0;i<2;i++) assert(!pthread_create(&workers[i],NULL,append_records,&jobs[i]));
    for (int i=0;i<2;i++) assert(!pthread_join(workers[i],NULL));
    assert(!sync_fd(a) && !cl(b) && !cl(a));
    host=open(scratch,O_RDONLY);
    assert(host>=0 && read(host,bytes,256)==256 && !read(host,bytes,1) && !close(host));
    unsigned counts[2]={0};
    for (int i=0;i<256;i+=2) {
        assert(bytes[i]<2 && bytes[i+1]==counts[bytes[i]]);
        ++counts[bytes[i]];
    }
    assert(counts[0]==64 && counts[1]==64);
    assert(get(original,bytes,8)==8 && !memcmp(bytes,"original",8) && !cl(original));
    /* Check capacity before O_TRUNC. Leave headroom for host descriptors. */
    if (sysconf(_SC_OPEN_MAX)>1100) {
        for (int fd=3;fd<1024;fd++) assert(op(path,0,0)==fd);
        assert(op(path,RW|TRUNC,0)==TERR(24));
        for (int fd=3;fd<1024;fd++) assert(!cl(fd));
        assert(!stat_path(path,&st) && st.size==256);
    }
    assert(!tlou_temp0_mount(NULL) && !tlou_app0_mount(NULL));
    assert(!unlink(scratch) && !unlink(hard) && !unlink(soft) && !unlink(alias));
    assert(!unlink(source) && !rmdir(app) && !rmdir(tmp));
    /* Redirect only during this check, with all worker threads joined. */
    int ends[2];
    assert(!pipe(ends));
    for (int fd=1;fd<=2;fd++) {
        assert(!fflush(NULL));
        int saved=dup(fd);
        assert(saved>=0 && dup2(ends[1],fd)==fd);
        assert(internal(fd,"a\0b",3)==3);
        assert(dup2(saved,fd)==fd && !close(saved));
        assert(read(ends[0],bytes,3)==3 && !memcmp(bytes,"a\0b",3));
    }
    assert(!close(ends[0]) && !close(ends[1]));
    puts("PASS: temp0 write, pwrite, sync, truncate, concurrent append and app0 isolation");
}
#undef TERR
#undef TFN
