/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise the actual packaged function addresses on disposable host files. */
typedef int64_t (ABI *GuestMkdir)(const char *,int);
typedef int64_t (ABI *GuestRemove)(const char *);
typedef int64_t (ABI *GuestRename)(const char *,const char *);
typedef struct {
    GuestRename move;
    const char *from,*to;
    int64_t rc;
} MoveTask;
static void *move_once(void *arg) {
    MoveTask *job=arg;
    job->rc=job->move(job->from,job->to);
    return NULL;
}
#define PERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define PFN(type,nid) ((type)require_function(nid "#libkernel"))
static void temp_paths_test(void) {
    GuestMkdir make=PFN(GuestMkdir,"1-LFLmRFxxM");
    GuestRemove rm=PFN(GuestRemove,"AUXVxWeJU-A");
    GuestRemove rmd=PFN(GuestRemove,"naInUjYt3so");
    GuestRename move=PFN(GuestRename,"52NcYU9+lEo");
    FileOpen op=PFN(FileOpen,"1G3lF1Gg1k8");
    FileClose cl=PFN(FileClose,"UK2Tl2DWUns");
    FileRead get=PFN(FileRead,"Cg4srZ6TKbU");
    GuestWrite put=PFN(GuestWrite,"4wSze92BhLI");
    FileSeek seek=PFN(FileSeek,"oib76F-12fk");
    FileStat query=PFN(FileStat,"eV9wAD2riIA");
    FileFstat info=PFN(FileFstat,"kBwCPsYX-m4");
    assert(!tlou_boot_packaged_export("52NcYU9+lEo#libScePosix",0));
    char app[]="/tmp/tlou-original-XXXXXX",tmp[]="/tmp/tlou-edit-XXXXXX";
    char original[128],alias[128],linkname[128],hard[128],buf[12];
    assert(mkdtemp(app) && mkdtemp(tmp));
    snprintf(original,sizeof original,"%s/original",app);
    snprintf(alias,sizeof alias,"%s/outside",tmp);
    snprintf(linkname,sizeof linkname,"%s/soft",tmp);
    snprintf(hard,sizeof hard,"%s/hard",tmp);
    int h=open(original,O_CREAT|O_EXCL|O_WRONLY,0600);
    assert(h>=0 && write(h,"protected",9)==9 && !close(h));
    assert(!symlink(app,alias) && !symlink(original,linkname) && !link(original,hard));
    assert(!tlou_app0_mount(app));
    const char *dir="/temp0/a",*source="/temp0/a/src",*dest="/temp0/b/dst";
    assert(make(dir,0700)==PERR(2) && !tlou_temp0_mount(tmp));
    assert(make(NULL,0700)==PERR(14) && rm(NULL)==PERR(14));
    assert(make("/temp0/a/child",0700)==PERR(2));
    assert(!make(dir,0700) && make(dir,0700)==PERR(17));
    assert(!make("/temp0//./b/",0700));
    assert(rmd("/temp0/")==PERR(16) && rmd("/temp0/a/.")==PERR(22));
    assert(make("/temp0/../x",0700)==PERR(13) && make("/temp0/NUL",0700)==PERR(13));
    assert(rm("/app0/original")==PERR(30) && rm("original")==PERR(30));
    assert(make("/hostapp/new",0700)==PERR(30));
    assert(rm("/temp0/soft")==PERR(13) && rm("/temp0/hard")==PERR(13));
    assert(rm("/temp0/outside/original")<0 && make("/temp0/outside/nested",0700)<0);
    int a=(int)op(source,0xa02,0600),b=(int)op(dest,0xa02,0600);
    assert(a>=3 && b>=3 && put(a,"new",3)==3 && put(b,"old",3)==3);
    assert(rm(dir)==PERR(21) && rmd(source)==PERR(20) && rmd(dir)==PERR(66));
    assert(rm("/temp0/a/src/")==PERR(20) && make("/temp0/a/src/x",0700)==PERR(20));
    assert(move(source,NULL)==PERR(14) && move(NULL,dest)==PERR(14));
    assert(move(source,"/app0/original")==PERR(30) && move("/app0/original",dest)==PERR(30));
    assert(move(source,"/temp0/hard")==PERR(13) && move("/temp0/soft",dest)==PERR(13));
    assert(move(source,"/temp0/outside/original")<0 && move(source,"/temp0/../lost")==PERR(13));
    assert(move(source,dir)==PERR(21) && move(dir,dest)==PERR(20));
    assert(move(source,"/temp0/missing/target")==PERR(2));
    assert(!move(source,source));
    GuestStat st;
    assert(!query(source,&st) && st.size==3 && !query(dest,&st) && st.size==3);
    assert(!move(source,dest) && query(source,&st)==PERR(2));
    /* Replacing the name preserves the old open file description. */
    assert(!seek(b,0,0) && get(b,buf,3)==3 && !memcmp(buf,"old",3));
    assert(!info(b,&st) && !st.nlink && !cl(b));
    int fresh=(int)op(dest,0,0);
    assert(fresh>=3 && get(fresh,buf,3)==3 && !memcmp(buf,"new",3) && !cl(fresh));
    assert(!rm(dest) && rm(dest)==PERR(2));
    assert(put(a,"!",1)==1 && !seek(a,0,0) && get(a,buf,4)==4 && !memcmp(buf,"new!",4));
    assert(!cl(a));
    assert(!make("/temp0/a/inner",0700) && !move("/temp0/a/inner","/temp0/b/moved"));
    assert(!rmd("/temp0/b/moved"));
    a=(int)op(source,0xa02,0600);
    assert(a>=3 && put(a,"winner",6)==6 && !cl(a));
    MoveTask jobs[2]={{move,source,dest,-1},{move,source,"/temp0/b/other",-1}};
    pthread_t workers[2];
    for (int i=0;i<2;++i) assert(!pthread_create(&workers[i],NULL,move_once,&jobs[i]));
    for (int i=0;i<2;++i) assert(!pthread_join(workers[i],NULL));
    int winner=jobs[0].rc==0 ? 0 : 1;
    assert(jobs[winner].rc==0 && jobs[1-winner].rc==PERR(2));
    assert(!query(jobs[winner].to,&st) && st.size==6 && !rm(jobs[winner].to));
    assert(!rmd(dir) && !rmd("/temp0/b"));
    assert(!tlou_temp0_mount(NULL) && !tlou_app0_mount(NULL));
    h=open(original,O_RDONLY);
    assert(h>=0 && read(h,buf,sizeof buf)==9 && !memcmp(buf,"protected",9) && !close(h));
    assert(!unlink(linkname) && !unlink(hard) && !unlink(alias) && !unlink(original));
    assert(!rmdir(tmp) && !rmdir(app));
    puts("PASS: temp0 mkdir, unlink, rmdir, replacement, open handles, competing renames and mount isolation");
}
#undef PFN
#undef PERR
