/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../platform/directory_batch.h"
typedef int64_t (ABI *ReadDirectory)(int,char *,uint64_t,int64_t *);
typedef struct {
    ReadDirectory read_page;
    int fd;
    int64_t n,base;
    char data[512];
} DirReader;
static void *read_directory_page(void *arg) {
    DirReader *r=arg;
    r->n=r->read_page(r->fd,r->data,sizeof r->data,&r->base);
    return NULL;
}
/* Synthetic boundary cases for the Windows batch decoder, without Windows I/O. */
static void directory_batch_test(void) {
    unsigned char batch[224]={0};
    DirectoryRecord record;
    batch[0]=112;
    batch[56]=16;
    batch[60]=2;
    batch[104]='a';
    batch[112+60]=4;
    batch[112+104]='x';
    batch[112+106]='y';
    assert(!directory_record(batch,sizeof batch,&record));
    assert(record.attributes==16 && record.next==112 && record.bytes==2 && *record.name=='a');
    assert(!directory_record(batch+112,112,&record) && !record.next && record.bytes==4);
    assert(directory_record(batch,103,&record)==EIO);
    assert(directory_record(batch,215,&record)==EIO);
    batch[0]=111;
    assert(directory_record(batch,sizeof batch,&record)==EIO);
    batch[0]=112;
    batch[60]=10;
    assert(directory_record(batch,sizeof batch,&record)==EIO);
    batch[60]=1;
    assert(directory_record(batch,sizeof batch,&record)==EIO);
    batch[60]=4;
    assert(directory_record(batch,sizeof batch,&record)==EIO); /* embedded NUL */
}
static size_t check_page(const char *page,size_t bytes,size_t first) {
    size_t n=0;
    for (size_t pos=0;pos<bytes;) {
        const unsigned char *p=(const unsigned char *)page+pos;
        assert(bytes-pos>=8);
        uint32_t ino;
        uint16_t len;
        memcpy(&ino,p,4);
        memcpy(&len,p+4,2);
        assert(ino==first+n+1 && (p[6]==4 || p[6]==8));
        assert(len==((8+p[7]+1+7)&~7) && len<=bytes-pos);
        assert(p[7] && !memchr(p+8,0,p[7]));
        for (size_t j=8+p[7];j<len;j++) assert(!p[j]);
        pos+=len;
        ++n;
    }
    return n;
}
static void directory_test(void) {
    directory_batch_test();
    ReadDirectory read_page=(ReadDirectory)require_function("taRWhTJFTgE#libkernel");
    FileOpen op=(FileOpen)require_function("1G3lF1Gg1k8#libkernel");
    FileClose cl=(FileClose)require_function("UK2Tl2DWUns#libkernel");
    FileSeek seek=(FileSeek)require_function("oib76F-12fk#libkernel");
    FileRead read_bytes=(FileRead)require_function("Cg4srZ6TKbU#libkernel");
    FileFstat stat_fd=(FileFstat)require_function("kBwCPsYX-m4#libkernel");
    assert(!tlou_boot_packaged_export("taRWhTJFTgE#libScePosix",0));
    char root[]="/tmp/tlou-dir-XXXXXX",path[512],long_name[256];
    assert(mkdtemp(root));
    enum { FILE_COUNT=85 };
    for (int i=0;i<FILE_COUNT;++i) {
        snprintf(path,sizeof path,"%s/item-%03d.bin",root,i);
        int fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0600);
        assert(fd>=0 && !close(fd));
    }
    memset(long_name,'q',255);
    long_name[255]=0;
    snprintf(path,sizeof path,"%s/%s",root,long_name);
    assert(!mkdir(path,0700));
    assert(!tlou_app0_mount(root) && !runtime_file_mount("/app0",root));
    int pc=(int)runtime_file_open("/app0",0x20000,0);
    int a=(int)op("/app0",0x20000,0),b=(int)op("/hostapp",0,0);
    int file=(int)op("item-000.bin",0,0);
    assert(pc>=3 && a>=3 && b>=3 && file>=3);
    GuestStat st;
    assert(!stat_fd(a,&st) && S_ISDIR(st.mode));
    char raw[514],expected[512],first[512];
    int64_t base=-1,ref=-1,first_n=0;
    assert((uint32_t)read_bytes(a,raw,1)==0x80020015u);
    assert((uint32_t)read_page(file,raw,512,&base)==0x80020016u);
    assert((uint32_t)read_page(a,raw,511,&base)==0x80020016u);
    assert((uint32_t)read_page(a,raw,UINT64_MAX,&base)==0x80020016u);
    assert((uint32_t)read_page(a,NULL,512,&base)==0x8002000eu && base==-1);
    assert((uint32_t)seek(a,0,1)==0x80020016u && (uint32_t)seek(a,-1,0)==0x80020016u);
    /* Both opens must keep their original snapshot. */
    snprintf(path,sizeof path,"%s/late",root);
    assert(!mkdir(path,0700));
    size_t count=0,pages=0;
    for (;;) {
        memset(raw,0x5a,sizeof raw);
        int64_t n=read_page(a,raw+1,512,&base);
        int64_t r=runtime_file_getdents(pc,expected,512,&ref);
        assert(n==r && n>=0 && n<=512 && base==ref && base==(int64_t)count);
        assert(raw[0]==0x5a && raw[n+1]==0x5a && !memcmp(raw+1,expected,(size_t)n));
        if (!n) break;
        if (!pages) { first_n=n; memcpy(first,raw+1,(size_t)n); }
        count+=check_page(raw+1,(size_t)n,count);
        ++pages;
    }
    assert(pages>=3 && count==FILE_COUNT+3); /* dot, dot-dot, 255-byte name */
    assert(read_page(a,raw,512,NULL)==0);
    assert(read_page(b,raw,512,NULL)==first_n && !memcmp(raw,first,(size_t)first_n));
    assert(!seek(a,0,0) && !seek(b,0,0));
    pthread_t threads[2];
    DirReader jobs[2]={{.read_page=read_page,.fd=a},{.read_page=read_page,.fd=a}};
    for (int i=0;i<2;i++) assert(!pthread_create(&threads[i],NULL,read_directory_page,&jobs[i]));
    for (int i=0;i<2;i++) assert(!pthread_join(threads[i],NULL));
    assert(jobs[0].base!=jobs[1].base);
    for (int i=0;i<2;i++) {
        DirReader *j=&jobs[jobs[0].base==0 ? i : 1-i];
        int64_t got=read_page(b,raw,512,&base);
        assert(got>0 && got==j->n && base==j->base && !memcmp(raw,j->data,(size_t)got));
    }
    assert(seek(a,5,0)==5 && runtime_file_lseek(pc,5,0)==5);
    int64_t n=read_page(a,raw,512,&base);
    assert(n>0 && base==5 && runtime_file_getdents(pc,expected,512,&ref)==n);
    assert(!memcmp(raw,expected,(size_t)n));
    assert(!cl(a) && !cl(b) && !cl(file) && !runtime_file_close(pc));
    assert((uint32_t)read_page(a,raw,512,NULL)==0x80020009u);
    assert(!rmdir(path));
    /* The probe must not follow or expose symbolic links or DOS devices. */
    snprintf(path,sizeof path,"%s/link",root);
    assert(!symlink("item-000.bin",path));
    char device[512];
    snprintf(device,sizeof device,"%s/NUL.txt",root);
    assert(!mkdir(device,0700));
    a=(int)op("/app0",0,0);
    assert(a>=3);
    size_t filtered=0;
    while ((n=read_page(a,raw,512,NULL))>0) filtered+=check_page(raw,(size_t)n,filtered);
    assert(!n && filtered==count && !cl(a));
    assert(!unlink(path) && !rmdir(device));
    assert(!tlou_app0_mount(NULL));
    runtime_file_unmount("/app0");
    snprintf(path,sizeof path,"%s/%s",root,long_name);
    assert(!rmdir(path));
    for (int i=0;i<FILE_COUNT;i++) {
        snprintf(path,sizeof path,"%s/item-%03d.bin",root,i);
        assert(!unlink(path));
    }
    assert(!rmdir(root));
    puts("PASS: directory import 458, byte parity, paging, shared cursor, rewind and filtered links");
}
