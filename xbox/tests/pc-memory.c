/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Native Linux guest memory tests. Use real memfd aliases and host mappings.
 * Inject only a failed VMA allocation, never a successful mapping. */
#include "../../gow3_pc/src/runtime_memory.c"
#include <assert.h>
#include <signal.h>
#include <sys/resource.h>
#ifdef NDEBUG
#error Assertions must be enabled
#endif

static int fail_growth;
static unsigned rejected;
void *__real_realloc(void *,size_t);
void *__wrap_realloc(void *ptr,size_t bytes) {
    if (fail_growth && ptr==vmas) {
        ++rejected;
        errno=ENOMEM;
        return NULL;
    }
    return __real_realloc(ptr,bytes);
}

static void pool_retry(void) {
    struct rlimit before,limited;
    assert(!getrlimit(RLIMIT_FSIZE,&before));
    limited=before;
    limited.rlim_cur=0;
    void (*previous)(int)=signal(SIGXFSZ,SIG_IGN);
    assert(previous!=SIG_ERR && !setrlimit(RLIMIT_FSIZE,&limited));
    int result=pool();
    assert(!setrlimit(RLIMIT_FSIZE,&before));
    assert(signal(SIGXFSZ,previous)!=SIG_ERR);
    assert(result<0 && pool_fd==-1 && !backing_base);
    assert(!pool() && pool_fd>=0 && backing_base);
    puts("PASS: real memfd sizing failure leaves the memory pool retryable");
}

static void split_failure(void) {
    /* Fill the initial table to one free slot. Splitting twice must be
     * possible before any page is replaced, protected, removed or renamed. */
    void *base=NULL;
    assert(!map_flexible(&base,257*PAGE,3,0));
    unsigned char *p=base;
    for (unsigned i=0;i<254;++i)
        assert(!set_range_name(p+i*PAGE,PAGE,"prefix"));
    assert(vma_count==255 && vma_capacity==256);
    unsigned char *mid=p+255*PAGE;
    memset(mid-PAGE,0x53,3*PAGE);
    void *replacement=mid;
    fail_growth=1;
    assert(map_flexible(&replacement,PAGE,3,MAP_FIXED_FLAG)==NO_MEMORY && replacement==mid);
    assert(kernel_mprotect(mid,PAGE,1)==NO_MEMORY);
    assert(direct_unmap(mid,PAGE)==NO_MEMORY);
    assert(set_range_name(mid,PAGE,"changed")==NO_MEMORY);
    fail_growth=0;
    assert(rejected==4 && vma_count==255 && flexible_bytes==257*PAGE);
    VirtualQueryInfo q;
    assert(!virtual_query(mid,0,&q,sizeof q) && q.protection==3 && !strcmp(q.name,"flexible"));
    assert(q.start==(uintptr_t)mid-PAGE && q.end==(uintptr_t)mid+2*PAGE);
    for (size_t i=0;i<3*PAGE;++i) assert(p[254*PAGE+i]==0x53);
    *mid=0x37;
    assert(!map_flexible(&replacement,PAGE,3,MAP_FIXED_FLAG));
    assert(replacement==mid && !*mid && mid[-1]==0x53 && mid[PAGE]==0x53);
    assert(!direct_unmap(base,257*PAGE) && !vma_count && !flexible_bytes);
    puts("PASS: failed VMA growth preserves three pages and metadata on four operations");
}

static void aliases(void) {
    int64_t phys=-1;
    void *a=NULL,*b=NULL;
    assert(!direct_allocate(PAGE,8*PAGE,3*PAGE,PAGE,0,&phys) && phys==(int64_t)PAGE);
    assert(!direct_map(&a,3*PAGE,3,0,phys,PAGE));
    assert(!direct_map(&b,3*PAGE,3,0,phys,PAGE));
    unsigned char *p=a,*other=b;
    memset(p,0x44,3*PAGE);
    uintptr_t start=(uintptr_t)p;
    assert(runtime_memory_clamp(start,3*PAGE)==3*PAGE);
    assert(kernel_mprotect(a,UINT64_MAX,1)==INVALID);
    assert(!kernel_mprotect(p+1,1,1));
    VirtualQueryInfo q;
    assert(!virtual_query(a,0,&q,sizeof q) && q.end==start+PAGE && q.protection==1);
    assert(!virtual_query(p+PAGE,0,&q,sizeof q) && q.offset==2*PAGE && q.protection==3);
    uint8_t data[8]={1,2,3,4,5,6,7,8},readback[8]={0};
    assert(runtime_memory_write_backing(start+PAGE-4,data,8));
    assert(!memcmp(other+PAGE-4,data,8));
    assert(runtime_memory_read_backing(start+PAGE-4,readback,8) && !memcmp(readback,data,8));
    assert(!direct_release(2*PAGE,PAGE));
    assert(!runtime_memory_is_mapped(start+PAGE,PAGE));
    assert(!runtime_memory_is_mapped((uintptr_t)b+PAGE,PAGE));
    assert(runtime_memory_clamp(start,3*PAGE)==PAGE);
    memset(readback,0x55,8);
    assert(!runtime_memory_write_backing(start+PAGE-4,readback,8));
    assert(!memcmp(other+PAGE-4,data,4));
    assert(!runtime_memory_read_backing(start+PAGE-4,readback,8));
    for (unsigned i=0;i<8;++i) assert(readback[i]==0x55);
    runtime_memory_copy_backing(start+PAGE-4,readback,8);
    assert(!memcmp(readback,data,4) && !memcmp(readback+4,(uint8_t[4]){0},4));
    assert(p[2*PAGE]==0x44 && other[2*PAGE]==0x44);
    assert(!direct_release(PAGE,PAGE) && !direct_release(3*PAGE,PAGE));
    assert(!live_bytes && !vma_count);
    puts("PASS: direct aliases, page rounding, partial release and cross-gap copies");
}
static void full_block_table(void) {
    int64_t phys=-1;
    assert(!direct_allocate(0,3*PAGE,3*PAGE,PAGE,0,&phys) && !phys);
    void *base=NULL;
    assert(!direct_map(&base,3*PAGE,3,0,phys,PAGE));
    memset(base,0x6d,3*PAGE);
    /* Fill the real block table, suppressing only repetitive allocation logs. */
    fflush(stdout);
    int saved=dup(STDOUT_FILENO),sink=open("/dev/null",O_WRONLY);
    assert(saved>=0 && sink>=0 && dup2(sink,STDOUT_FILENO)>=0);
    close(sink);
    for (int i=1;i<LIMIT;++i) {
        int64_t at=(i+2)*PAGE;
        assert(!direct_allocate(at,at+PAGE,PAGE,PAGE,0,&phys) && phys==at);
    }
    fflush(stdout);
    assert(dup2(saved,STDOUT_FILENO)>=0);
    close(saved);
    assert(direct_release(PAGE,PAGE)==NO_MEMORY);
    assert(direct_range_allocated(0,3*PAGE) && runtime_memory_is_mapped((uintptr_t)base,3*PAGE));
    unsigned char *p=base;
    for (size_t i=0;i<3*PAGE;++i) assert(p[i]==0x6d);
    assert(!direct_release((LIMIT+1)*PAGE,PAGE));
    assert(!direct_release(PAGE,PAGE));
    assert(direct_range_allocated(0,PAGE) && !direct_range_allocated(PAGE,PAGE));
    assert(direct_range_allocated(2*PAGE,PAGE) && p[2*PAGE]==0x6d);
    assert(!runtime_memory_is_mapped((uintptr_t)p+PAGE,PAGE));
    assert(!direct_release(0,PAGE) && !direct_release(2*PAGE,(LIMIT-1)*PAGE));
    assert(!live_bytes && !vma_count);
    puts("PASS: full direct block table preserves both fragments and permits retry");
}
int main(void) {
    uint8_t bytes[8]={1,2,3,4,5,6,7,8};
    assert(!runtime_memory_is_mapped(UINTPTR_MAX-3,8));
    assert(!runtime_memory_read_backing(UINTPTR_MAX-3,bytes,8));
    assert(!runtime_memory_write_backing(UINTPTR_MAX-3,bytes,8));
    assert(!memcmp(bytes,(uint8_t[8]){1,2,3,4,5,6,7,8},8));
    assert(!direct_range_allocated(PAGE,UINT64_MAX-PAGE+1));
    assert(!find_free(UINTPTR_MAX,PAGE,PAGE));
    pool_retry();
    split_failure();
    aliases();
    full_block_table();
    return 0;
}
