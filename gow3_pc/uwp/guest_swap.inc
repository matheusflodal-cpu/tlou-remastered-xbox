/* From Cosmo/gow3_xbox, xbox/platform/guest_swap.inc (Devran Cosmo Uenal, GPL-2.0). Off unless
 * GOW3_UWP_SWAP=1.
 *
 * Kyty's Xbox pager (1303170): a cached temporary LocalState file, pressure
 * headroom, guest-code pinning, and protection-preserving eviction. Page-in fills
 * a bounded shared frame through an alias before publishing its guest views. */

#include <winioctl.h>

static uint64_t gow3_uwp_app_memory_limit(void) {
    MEMORYSTATUSEX s={.dwLength=sizeof(s)};
    return GlobalMemoryStatusEx(&s) ? s.ullTotalPageFile : 0;
}
static uint64_t gow3_uwp_app_memory_usage(void) {
    MEMORYSTATUSEX s={.dwLength=sizeof(s)};
    return GlobalMemoryStatusEx(&s) ? s.ullTotalPageFile-s.ullAvailPageFile : 0;
}
/* The commit figure leaves out the window: shared memory is not in it, yet it is part of the console's
 * 5 GiB, and its frames stay allocated once used. */
static uint64_t uwp_swap_window_bytes;
static uint64_t uwp_app_really_free(void) {
    const uint64_t limit=gow3_uwp_app_memory_limit();
    const uint64_t used=gow3_uwp_app_memory_usage()+__atomic_load_n(&uwp_swap_window_bytes,__ATOMIC_RELAXED);
    return limit>used ? limit-used : 0;
}
/* What guest_pool.inc holds is given back at once when it is needed. */
static uint64_t uwp_pool_bytes;
static uint64_t uwp_app_free(void) { return uwp_app_really_free()+__atomic_load_n(&uwp_pool_bytes,__ATOMIC_RELAXED); }
static HANDLE uwp_swap_file=INVALID_HANDLE_VALUE,uwp_swap_section;
static unsigned char *uwp_swap_alias;
static unsigned *uwp_swap_frames; /* the physical page in each, plus one */
static uint64_t uwp_swap_direct;
static uint64_t uwp_swap_frame_count;
static uint64_t uwp_swap_written,uwp_swap_out,uwp_swap_in,uwp_swap_disk_pages,uwp_swap_views;
static uint64_t uwp_swap_hash_checks,uwp_swap_hash_errors,uwp_swap_view_evictions;
static uint64_t uwp_swap_view_limit=UINT64_C(448)*1024*1024/PAGE; /* the console froze in all four sessions that had over 600 MiB of shared memory, never at 480 */
static size_t uwp_swap_cursor;
static uint64_t uwp_swap_view_cursor,uwp_swap_free_cursor; /* frames: the next to leave, the next to fill */
static int uwp_swap_disabled,uwp_swap_started;
/* The file is read and written without the commit lock: it was held for the disk at every fault of the game,
 * and the draws' reads of guest memory waited for it (a tenth of the busiest thread's time). physical->busy
 * says what is under way; the region table's lock, held for reading meanwhile, keeps the page itself. */
enum { UWP_LOADING=1, UWP_LEAVING=2, UWP_KEPT=3 /* used again while it was being written */ };
static CONDITION_VARIABLE uwp_swap_idle=CONDITION_VARIABLE_INIT;
static uint64_t uwp_swap_loads,uwp_swap_load_ticks,uwp_swap_waits,uwp_swap_left,uwp_swap_kept,uwp_swap_forced;
/* Commit lock held; another thread's read of this page (with leaving also its write) is over on return. */
static int uwp_swap_wait(UwpPhysical *physical,int leaving) {
    int waited=0;
    while(physical->busy==UWP_LOADING || (leaving && physical->busy)) {
        if(!waited++) ++uwp_swap_waits;
        // Who waits goes on as if the page were still the window's: it must not become private meanwhile.
        ++physical->waiters;
        uwp_lock_held_for();
        const int why=uwp_lock_why;
        SleepConditionVariableSRW(&uwp_swap_idle,&uwp_commit_lock,INFINITE,0);
        uwp_lock_why=why;
        uwp_lock_from=uwp_ticks();
        --physical->waiters;
    }
    return waited!=0;
}
static void uwp_swap_touched(UwpPhysical *physical) { if(physical->busy==UWP_LEAVING) physical->busy=UWP_KEPT; }
/* Pages read ahead: used after all, or gone again unused. */
static uint64_t uwp_swap_ahead_used,uwp_swap_ahead_wasted;
static void uwp_swap_ahead_hit(UwpPhysical *physical) {
    if(__atomic_load_n(&physical->ahead,__ATOMIC_RELAXED) && __atomic_exchange_n(&physical->ahead,0,__ATOMIC_RELAXED))
        __atomic_fetch_add(&uwp_swap_ahead_used,1,__ATOMIC_RELAXED);
}
static uint64_t uwp_swap_page_out_locked(uint64_t bytes,UwpPage *exclude,int include_views);

static uint64_t uwp_swap_hash(const void *data) {
    const uint64_t *words=data;
    uint64_t hash=UINT64_C(0xcbf29ce484222325);
    for(size_t i=0;i<PAGE/sizeof(*words);++i) hash=(hash^words[i])*UINT64_C(0x100000001b3);
    return hash;
}
#include "guest_pool.inc"
/* Something of this size is about to be allocated (the renderer's buffers and images). */
void runtime_memory_need(uint64_t bytes) { uwp_pool_shrink(bytes+(UINT64_C(120)<<20)); }
static void uwp_pool_keep_spare(void) {
    if(uwp_app_really_free()<(UINT64_C(160)<<20)) uwp_pool_shrink(UWP_POOL_SPARE);
}
static int uwp_swap_open(void) {
    if(uwp_swap_section) return 1;
    if(uwp_swap_disabled) return 0;
    const char *path=getenv("GOW3_UWP_SWAP_FILE");
    if(!path||!*path) return 0;
    wchar_t wide[32768];
    if(!MultiByteToWideChar(CP_UTF8,0,path,-1,wide,32768)) return 0;
    CREATEFILE2_EXTENDED_PARAMETERS params={0};
    params.dwSize=sizeof(params);
    params.dwFileAttributes=FILE_ATTRIBUTE_TEMPORARY;
    params.dwFileFlags=FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_RANDOM_ACCESS;
    uwp_swap_file=CreateFile2(wide,GENERIC_READ|GENERIC_WRITE,0,CREATE_ALWAYS,&params);
    DWORD done=0;
    if(uwp_swap_file==INVALID_HANDLE_VALUE ||
       !DeviceIoControl(uwp_swap_file,FSCTL_SET_SPARSE,NULL,0,NULL,0,&done,NULL)) goto failed;
    uwp_swap_section=CreateFileMapping2(INVALID_HANDLE_VALUE,NULL,0,PAGE_READWRITE,SEC_RESERVE,uwp_swap_view_limit*PAGE,NULL,NULL,0);
    if(!uwp_swap_section) goto failed;
    uwp_swap_alias=MapViewOfFile3(uwp_swap_section,GetCurrentProcess(),NULL,0,
        uwp_swap_view_limit*PAGE,0,PAGE_READWRITE,NULL,0);
    if(!uwp_swap_alias) goto failed;
    uwp_swap_frames=calloc((size_t)uwp_swap_view_limit,sizeof(*uwp_swap_frames));
    if(!uwp_swap_frames) goto failed;
    printf("UWP swap: temporary sparse disk backing ready; %" PRIu64 " MiB mapped-window limit\n",uwp_swap_view_limit*PAGE>>20);
    return 1;
failed:
    printf("UWP swap: unavailable, error %lu\n",GetLastError());
    if(uwp_swap_alias) UnmapViewOfFile(uwp_swap_alias);
    if(uwp_swap_section) CloseHandle(uwp_swap_section);
    free(uwp_swap_frames);
    uwp_swap_alias=NULL; uwp_swap_frames=NULL; uwp_swap_section=NULL;
    if(uwp_swap_file!=INVALID_HANDLE_VALUE) CloseHandle(uwp_swap_file);
    uwp_swap_file=INVALID_HANDLE_VALUE; uwp_swap_disabled=1;
    return 0;
}
static int uwp_swap_transfer(uint64_t physical,void *data,int write) {
    OVERLAPPED offset={0}; DWORD done=0;
    offset.Offset=(DWORD)physical; offset.OffsetHigh=(DWORD)(physical>>32);
    const uint64_t start=uwp_ticks();
    BOOL ok=write ? WriteFile(uwp_swap_file,data,(DWORD)PAGE,&done,&offset)
                  : ReadFile(uwp_swap_file,data,(DWORD)PAGE,&done,&offset);
    uwp_thread_disk_ticks+=uwp_ticks()-start;
    return ok && done==PAGE;
}
static int uwp_swap_read(uint64_t physical,void *data,uint64_t size) {
    OVERLAPPED offset={0}; DWORD done=0;
    offset.Offset=(DWORD)physical; offset.OffsetHigh=(DWORD)(physical>>32);
    const uint64_t start=uwp_ticks();
    const BOOL ok=ReadFile(uwp_swap_file,data,(DWORD)size,&done,&offset);
    uwp_thread_disk_ticks+=uwp_ticks()-start;
    return ok && done==size;
}
/* This thread's time so far in the paging file and waiting for the memory lock, in ns. */
void runtime_memory_thread_waits(uint64_t *disk_ns,uint64_t *lock_ns) {
    static uint64_t ns;
    if(!ns) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); ns=UINT64_C(1000000000)/(uint64_t)f.QuadPart; if(!ns) ns=1; }
    *disk_ns=uwp_thread_disk_ticks*ns; *lock_ns=uwp_thread_lock_ticks*ns;
}
/* GOW3_EARLY_ROOM=0: as before 0.3.77, any private page leaves for the disk and only once memory is short. */
static int uwp_early_room(void) {
    static int on=-1;
    if(on<0) { const char *env=getenv("GOW3_EARLY_ROOM"); on=!(env && *env=='0'); }
    return on;
}
/* The renderer will soon need this much free at once (dense_buffers.cpp): the pager makes room meanwhile, from
 * pages nobody was seen to use for long. Holds for five seconds. */
static uint64_t uwp_want_bytes,uwp_want_until;
void runtime_memory_want_free(uint64_t bytes) {
    __atomic_store_n(&uwp_want_bytes,bytes,__ATOMIC_RELAXED);
    __atomic_store_n(&uwp_want_until,GetTickCount64()+5000,__ATOMIC_RELAXED);
}
static uint64_t uwp_swap_soon,uwp_swap_early; /* pages back within ten seconds; bytes that left in advance */
static uint64_t uwp_swap_draw_loads; /* disk reads the draw recording thread waited for */
/* Called by the draw recording thread as it starts. */
void runtime_memory_drawing_thread(void) { uwp_thread_draws=uwp_early_room(); }
static unsigned short uwp_second(void) { return uwp_now ? uwp_now : 1; }
static void uwp_swap_split(UwpPage *page) {
    if(page->split) return;
    for(unsigned i=0;i<3;++i)
        if(!VirtualFree((void *)(page->address+i*4096),4096,MEM_RELEASE|MEM_PRESERVE_PLACEHOLDER))
            uwp_fail("swap placeholder split",page->address);
    page->split=1;
}
static void uwp_swap_coalesce(UwpPage *page) {
    if(!page->split) return;
    if(!VirtualFree((void *)page->address,PAGE,MEM_RELEASE|MEM_COALESCE_PLACEHOLDERS))
        uwp_fail("swap placeholder coalesce",page->address);
    page->split=0;
}
static void uwp_swap_unmap_view(UwpPage *page) {
    UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
    if(physical->frame) {
        DWORD old;
        for(unsigned i=0;i<4;++i) if((page->view_mask&(1u<<i)) && (page->protection[i]&PROT_WRITE))
            if(!VirtualProtect((void *)(page->address+i*4096),4096,PAGE_READONLY,&old))
                uwp_fail("swap frame write protection",page->address);
        unsigned char *data=uwp_swap_alias+(physical->frame-1)*PAGE;
        physical->hash=uwp_swap_hash(data); physical->hash_valid=1;
        // Most pages leave the window as they came: the file has those bytes already.
        if(physical->stored!=physical->hash) {
            if(!uwp_swap_transfer(page->physical,data,1)) uwp_fail("swap frame write",page->address);
            physical->stored=physical->hash; uwp_swap_written+=PAGE;
        }
    }
    for(unsigned i=0;i<4;++i) if(page->view_mask&(1u<<i))
        if(!UnmapViewOfFile2(GetCurrentProcess(),(void *)(page->address+i*4096),MEM_PRESERVE_PLACEHOLDER))
            uwp_fail("swap view release",page->address);
    if(page->view_mask) --uwp_swap_views;
    page->view_mask=0;
    if(physical->ahead) { physical->ahead=0; ++uwp_swap_ahead_wasted; }
    if(physical->frame) {
        uwp_swap_frames[physical->frame-1]=0;
        --uwp_swap_frame_count; physical->frame=0;
    }
    page->kind=4;
}
/* Frames in use once; they stay allocated. */
static uint64_t uwp_swap_window_frames(void) { return uwp_swap_window_bytes/PAGE; }
/* Up to 448 MiB always, beyond it while the app has memory to spare. */
static int uwp_swap_window_grows(void) {
    const uint64_t frames=uwp_swap_window_frames();
    return frames<uwp_swap_view_limit && (frames*PAGE<(UINT64_C(448)<<20) || uwp_app_free()>(UINT64_C(350)<<20));
}
/* Frames leave in the order they came. A page that was back soon after it left stays for more rounds. */
static UwpPage *uwp_swap_view_next(UwpPage *exclude,uint64_t *tried) {
    const uint64_t frames=uwp_swap_window_frames();
    for(;*tried<frames*5;++*tried) {
        if(uwp_swap_view_cursor>=frames) uwp_swap_view_cursor=0;
        const unsigned held=uwp_swap_frames[uwp_swap_view_cursor++];
        if(!held) continue;
        UwpPhysical *physical=&uwp_physical[held-1];
        UwpPage *page=uwp_page(physical->owner);
        if(!page || page==exclude || !page->mapped || (page->kind!=3&&page->kind!=4) ||
           page->physical/PAGE!=held-1 || physical->pinned || physical->busy) continue;
        if(physical->returns>1) { --physical->returns; continue; }
        return page;
    }
    return NULL;
}
static void uwp_swap_view_gone(UwpPhysical *physical) {
    ++uwp_swap_view_evictions;
    physical->evicted=(unsigned)uwp_swap_view_evictions;
    if(!physical->evicted) physical->evicted=1;
    physical->direct=0;
    physical->gone=uwp_second();
}
static unsigned uwp_swap_view_evict(UwpPage *exclude,unsigned count) {
    uint64_t tried=0;
    unsigned evicted=0;
    for(UwpPage *page;evicted<count && (page=uwp_swap_view_next(exclude,&tried));++evicted) {
        UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        physical->hash_valid=0;
        uwp_swap_unmap_view(page);
        uwp_swap_view_gone(physical);
    }
    return evicted;
}
/* The pager's way: the pages are read-only while a copy of each goes to the file, and one that is used
 * meanwhile stays. Takes the locks itself. Returns the frames freed; *looked: pages tried. */
#define UWP_LEAVE_RUN 16
static unsigned uwp_swap_view_write_out(unsigned *looked) {
    static unsigned char copies[UWP_LEAVE_RUN][PAGE];
    static SRWLOCK one=SRWLOCK_INIT;
    UwpPage *pages[UWP_LEAVE_RUN]; uint64_t hashes[UWP_LEAVE_RUN]; int changed[UWP_LEAVE_RUN];
    uint64_t tried=0;
    unsigned count=0,freed=0;
    read_lock();
    AcquireSRWLockExclusive(&one);
    uwp_lock_for(UWP_FOR_PAGER);
    for(UwpPage *page;count<UWP_LEAVE_RUN && (page=uwp_swap_view_next(NULL,&tried));++count) {
        UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        DWORD old;
        for(unsigned i=0;i<4;++i) if((page->view_mask&(1u<<i)) && (page->protection[i]&PROT_WRITE))
            if(!VirtualProtect((void *)(page->address+i*4096),4096,PAGE_READONLY,&old))
                uwp_fail("swap frame write protection",page->address);
        pages[count]=page; physical->busy=UWP_LEAVING;
        memcpy(copies[count],uwp_swap_alias+(physical->frame-1)*PAGE,PAGE);
    }
    uwp_unlock();
    for(unsigned n=0;n<count;++n) {
        hashes[n]=uwp_swap_hash(copies[n]);
        changed[n]=uwp_physical[pages[n]->physical/PAGE].stored!=hashes[n];
        if(changed[n] && !uwp_swap_transfer(pages[n]->physical,copies[n],1)) uwp_fail("swap frame write",pages[n]->address);
    }
    // (Busy: the file keeps these bytes until the lock is back.)
    for(unsigned n=0;n<count;++n) uwp_pool_add(pages[n]->physical/PAGE,hashes[n],copies[n]);
    uwp_lock_for(UWP_FOR_PAGER);
    for(unsigned n=0;n<count;++n) {
        UwpPhysical *physical=&uwp_physical[pages[n]->physical/PAGE];
        const int leaves=physical->busy==UWP_LEAVING;
        physical->stored=hashes[n]; physical->busy=0;
        if(changed[n]) uwp_swap_written+=PAGE;
        if(!leaves) { ++uwp_swap_kept; continue; }
        physical->hash_valid=0;
        uwp_swap_unmap_view(pages[n]);
        uwp_swap_view_gone(physical);
        ++freed; ++uwp_swap_left;
    }
    uwp_unlock();
    WakeAllConditionVariable(&uwp_swap_idle);
    ReleaseSRWLockExclusive(&one);
    read_unlock();
    *looked=count;
    return freed;
}
static int uwp_swap_view_room(UwpPage *exclude) {
    if(uwp_swap_frame_count<uwp_swap_window_frames() || uwp_swap_window_grows()) return 1;
    ++uwp_swap_forced;
    return uwp_swap_view_evict(exclude,1)!=0;
}
/* A free frame, committed and counted as used. */
static uint64_t uwp_swap_take_frame(UwpPage *page,uintptr_t owner) {
    for(;;) {
        if(!uwp_swap_section || !uwp_swap_view_room(page)) uwp_fail("swap frame capacity",owner);
        const uint64_t frames=uwp_swap_window_frames();
        uint64_t frame=frames;
        if(uwp_swap_frame_count<frames) {
            for(uint64_t n=0;n<frames;++n) {
                if(uwp_swap_free_cursor>=frames) uwp_swap_free_cursor=0;
                frame=uwp_swap_free_cursor++;
                if(!uwp_swap_frames[frame]) break;
            }
            if(uwp_swap_frames[frame]) uwp_fail("swap frame bookkeeping",owner);
        } else if(frame>=uwp_swap_view_limit) uwp_fail("swap frame bookkeeping",owner);
        if(!VirtualAlloc(uwp_swap_alias+frame*PAGE,PAGE,MEM_COMMIT,PAGE_READWRITE)) {
            // The console allows no more shared memory: the window stays at the size it has.
            if(uwp_swap_frame_count<64) uwp_fail("swap frame commit",owner);
            printf("UWP swap: window limited to %" PRIu64 " MiB (error %lu)\n",uwp_swap_frame_count*PAGE>>20,GetLastError());
            uwp_swap_view_limit=frames;
            continue;
        }
        if((frame+1)*PAGE>uwp_swap_window_bytes) __atomic_store_n(&uwp_swap_window_bytes,(frame+1)*PAGE,__ATOMIC_RELAXED);
        ++uwp_swap_frame_count;
        return frame;
    }
}
/* Loading an area walks through thousands of pages in a row, and one of 16 KiB takes about as long to read
 * as eight: a page whose neighbour before it is here brings the ones after it along, while the window has
 * room. They get their frames only; the game's first touch then maps them without the disk. */
#define UWP_AHEAD 8
static unsigned char uwp_ahead_data[4][UWP_AHEAD*PAGE];
static int uwp_ahead_used[4];
static uint64_t uwp_swap_ahead;
static int uwp_ahead_buffer(void) {
    for(int n=0;n<4;++n) if(!__atomic_exchange_n(&uwp_ahead_used[n],1,__ATOMIC_ACQUIRE)) return n;
    return -1;
}
/* Commit lock held: this page can come along, without taking a frame from another. */
static int uwp_swap_comes_along(uint64_t index) {
    if(index>=(POOL_SIZE+FLEX_SPAN)/PAGE) return 0;
    const UwpPhysical *physical=&uwp_physical[index];
    if(!physical->disk || physical->section || physical->frame || physical->busy || !physical->owner) return 0;
    const UwpPage *page=uwp_page(physical->owner);
    return page && page->mapped && page->kind==4 && page->physical/PAGE==index &&
           (uwp_swap_frame_count+64<uwp_swap_window_frames() || uwp_swap_window_grows());
}
/* The page's bytes in the window. The commit lock is held on entry and on return, and let go while the
 * file is read; the caller also holds the region table's lock. */
static unsigned char *uwp_swap_bytes(uint64_t offset) {
    UwpPhysical *physical=&uwp_physical[offset/PAGE];
    uwp_swap_wait(physical,0);
    if(!physical->frame) {
        const uint64_t first=offset/PAGE;
        uint64_t frame[UWP_AHEAD],hash[UWP_AHEAD]={0}; int check[UWP_AHEAD];
        unsigned count=0;
        // One that left a moment ago is still in memory.
        const uint64_t bytes=physical->stored;
        const int pooled=uwp_pool_has(first,bytes);
        const int in_a_row=!pooled && first && uwp_physical[first-1].frame;
        const int buffer=in_a_row ? uwp_ahead_buffer() : -1;
        do {
            UwpPhysical *next=&uwp_physical[first+count];
            frame[count]=uwp_swap_take_frame(uwp_page(next->owner),next->owner);
            uwp_swap_frames[frame[count]]=(unsigned)(first+count)+1; // busy: nobody takes the frame away
            next->busy=UWP_LOADING;
            check[count]=next->hash_valid;
            ++count;
        } while(buffer>=0 && count<UWP_AHEAD && uwp_swap_comes_along(first+count));
        const uint64_t frames=uwp_swap_window_frames();
        const int why=uwp_lock_why;
        uwp_unlock();
        LARGE_INTEGER start,end;
        QueryPerformanceCounter(&start);
        const int from_pool=pooled && uwp_pool_load(first,bytes,uwp_swap_alias+frame[0]*PAGE);
        if(from_pool) {
        } else if(count==1) {
            if(!uwp_swap_transfer(offset,uwp_swap_alias+frame[0]*PAGE,0)) uwp_fail("swap frame read",physical->owner);
        } else {
            if(!uwp_swap_read(offset,uwp_ahead_data[buffer],count*PAGE)) uwp_fail("swap frames read",physical->owner);
            for(unsigned n=0;n<count;++n) memcpy(uwp_swap_alias+frame[n]*PAGE,uwp_ahead_data[buffer]+n*PAGE,PAGE);
        }
        if(buffer>=0) __atomic_store_n(&uwp_ahead_used[buffer],0,__ATOMIC_RELEASE);
        for(unsigned n=0;n<count;++n) if(check[n]) hash[n]=uwp_swap_hash(uwp_swap_alias+frame[n]*PAGE);
        QueryPerformanceCounter(&end);
        uwp_lock_for(why);
        if(!from_pool) { ++uwp_swap_loads; uwp_swap_load_ticks+=(uint64_t)(end.QuadPart-start.QuadPart); }
        uwp_swap_ahead+=count-1;
        for(unsigned n=0;n<count;++n) {
            UwpPhysical *loaded=&uwp_physical[first+n];
            if(check[n]) {
                ++uwp_swap_hash_checks;
                if(hash[n]!=loaded->hash) {
                    ++uwp_swap_hash_errors;
                    uwp_fail("swap integrity check",loaded->owner);
                }
                loaded->hash_valid=0;
            }
            // Back within two rounds of the window: used all the time.
            if(!n && loaded->evicted) {
                const unsigned away=(unsigned)uwp_swap_view_evictions-loaded->evicted;
                loaded->returns=away<2*frames ? (loaded->returns<3 ? loaded->returns+1 : loaded->returns) : 0;
            }
            loaded->frame=(unsigned)frame[n]+1; uwp_swap_in+=PAGE;
            loaded->busy=0; ++loaded->version;
            if(!n && !from_pool && loaded->gone && (unsigned short)(uwp_second()-loaded->gone)<=10) ++uwp_swap_soon;
            loaded->gone=0;
            if(!n) loaded->home=1;
            // A frame of the picture waited for this one: three more rounds in the window.
            if(!n && uwp_thread_draws) { loaded->returns=4; uwp_swap_draw_loads+=!from_pool; }
            loaded->ahead=n!=0;
        }
        WakeAllConditionVariable(&uwp_swap_idle);
    } else uwp_swap_ahead_hit(physical);
    return uwp_swap_alias+(physical->frame-1)*PAGE;
}
/* As for uwp_swap_bytes: the lock is let go for the file. It was held for a read and a write of it here. */
static int uwp_swap_write_backing(uint64_t offset,uint64_t within,const void *source,uint64_t size) {
    UwpPhysical *physical=&uwp_physical[offset/PAGE];
    uwp_swap_wait(physical,0);
    if(!physical->frame && size==PAGE) {
        // All of it is new: straight to the file, without a frame.
        const int why=uwp_lock_why;
        physical->busy=UWP_LOADING; physical->hash_valid=0; physical->stored=0;
        uwp_unlock();
        const int ok=uwp_swap_transfer(offset,(void *)source,1);
        const uint64_t hash=uwp_swap_hash(source);
        // What the game reads from its files is looked at right after.
        if(ok) uwp_pool_add(offset/PAGE,hash,source);
        uwp_lock_for(why);
        physical->busy=0; ++physical->version;
        if(ok) physical->stored=hash;
        WakeAllConditionVariable(&uwp_swap_idle);
        if(ok) return 1; // else through the window, whose write says what is wrong
    }
    unsigned char *data=uwp_swap_bytes(offset);
    uwp_swap_touched(physical);
    memcpy(data+within,source,(size_t)size);
    physical->hash_valid=0;
    return 1;
}
/* Pages come back through the window only: a view shows its frame once the bytes are in it. Private memory
 * would be visible to the game's other threads between its commit and the read, as zeros. */
static int uwp_swap_page_in(UwpPage *page) {
    UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
    uwp_swap_bytes(page->physical);
    uwp_swap_touched(physical);
    unsigned before=page->view_mask;
    for(unsigned i=0;i<4;++i) {
        if((page->view_mask&(1u<<i)) || !page->protection[i]) continue;
        for(unsigned attempt=0;;++attempt) {
            if(MapViewOfFile3(uwp_swap_section,GetCurrentProcess(),(void *)(page->address+i*4096),
                (physical->frame-1)*PAGE+i*4096,4096,MEM_REPLACE_PLACEHOLDER,win_prot(page->protection[i]),NULL,0)) break;
            if(attempt==7 || !uwp_swap_page_out_locked(UINT64_C(16)*1024*1024,page,1))
                uwp_fail("swap page-in",page->address+i*4096);
        }
        page->view_mask|=1u<<i;
    }
    if(!before && page->view_mask) { page->kind=3; ++uwp_swap_views; }
    return before!=page->view_mask;
}
/* Private pages went to the disk when the console was short of memory for a moment and never came back,
 * while hundreds of MiB lay free: after some areas all 1.8 GiB were out, and the game went round in the
 * window (which cannot grow: over 600 MiB of shared memory froze the console every time). A page the window
 * sees again and again gets private memory once more: its frame mapped copy-on-write and written to
 * (nothing changed) becomes a private copy, made by the system in one step, so the game's threads never
 * see it half done. For a moment the new view is writable though, also where the GPU's tracking waits for
 * the game's next write: what is not as the frame was afterwards was written then, and the tracking is told
 * (uwp_slipped, after the locks). */
#define UWP_SLIPPED 64
static uintptr_t uwp_slipped[UWP_SLIPPED];
static unsigned uwp_slipped_count;
static uint64_t uwp_swap_slips,uwp_swap_clean; /* such writes; private pages the file had already as they were */
void gow3gpu_guest_wrote(uint64_t address); /* gpu/shim/gow3gpu.cpp */
static void (*uwp_slip_told)(uint64_t)=gow3gpu_guest_wrote; /* the test has its own */
static uint64_t uwp_swap_kept_pages;
/* Why others stayed in the window: not mapped, busy, shared, partly hidden, protected, no memory; not seen again. */
static uint64_t uwp_keep_not[7];
static int uwp_swap_keep(UwpPage *page) {
    UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
    if(!page->mapped || page->kind!=3 || !physical->frame) { ++uwp_keep_not[0]; return 0; }
    if(physical->busy || physical->waiters) { ++uwp_keep_not[1]; return 0; }
    if(physical->pinned || physical->section || physical->references!=1) { ++uwp_keep_not[2]; return 0; }
    if(page->view_mask!=15) { ++uwp_keep_not[3]; return 0; }
    for(unsigned i=0;i<4;++i) {
        if(page->protection[i]==(PROT_READ|PROT_WRITE)) continue;
        if(page->protection[i]!=PROT_READ || !uwp_early_room() || uwp_slipped_count+4>UWP_SLIPPED) { ++uwp_keep_not[4]; return 0; }
    }
    for(unsigned i=0;i<4;++i)
        if(!UnmapViewOfFile2(GetCurrentProcess(),(void *)(page->address+i*4096),MEM_PRESERVE_PLACEHOLDER))
            uwp_fail("kept page view release",page->address);
    page->view_mask=0; --uwp_swap_views;
    uwp_swap_coalesce(page);
    const uint64_t frame=physical->frame-1;
    if(!MapViewOfFile3(uwp_swap_section,GetCurrentProcess(),(void *)page->address,frame*PAGE,PAGE,
        MEM_REPLACE_PLACEHOLDER,PAGE_WRITECOPY,NULL,0)) {
        // No memory for the copy after all: as it was, the next touch maps it again.
        uwp_swap_split(page);
        page->kind=4; ++uwp_keep_not[5];
        return -1;
    }
    // In assembly: the compiler turns an atomic "or 0" into a fence and a read, which copies nothing.
    for(unsigned i=0;i<4;++i) __asm__ volatile("lock; orq $0,(%0)"::"r"(page->address+i*4096):"memory","cc");
    page->kind=1; page->placed=page->committed=page->copied=1;
    for(unsigned i=0;i<4;++i) if(page->protection[i]==PROT_READ) {
        const uintptr_t at=page->address+i*4096; DWORD old;
        if(!VirtualProtect((void *)at,4096,PAGE_READONLY,&old)) uwp_fail("kept page protection",at);
        if(memcmp((const void *)at,uwp_swap_alias+frame*PAGE+i*4096,4096)) { uwp_slipped[uwp_slipped_count++]=at; ++uwp_swap_slips; }
    }
    uwp_swap_frames[frame]=0; --uwp_swap_frame_count;
    // (`stored` stays: the file keeps those bytes, and a page that leaves unchanged need not be written.)
    physical->frame=0; physical->hash_valid=0; physical->returns=0; physical->evicted=0;
    uwp_used(physical);
    if(physical->disk) { physical->disk=0; --uwp_swap_disk_pages; }
    ++uwp_swap_kept_pages;
    return 1;
}
/* The next pages of the window: the ones in steady use; with any 2, also each that left the window before and
 * was needed again; with 1 all. Takes the locks itself. */
static unsigned uwp_swap_keep_some(unsigned count,int any) {
    static uint64_t cursor;
    unsigned kept=0;
    read_lock(); uwp_lock_for(UWP_FOR_PAGER);
    const uint64_t frames=uwp_swap_window_frames();
    for(uint64_t n=0;n<frames && n<512 && kept<count;++n) {
        if(cursor>=frames) cursor=0;
        const unsigned held=uwp_swap_frames[cursor++];
        if(!held) continue;
        const UwpPhysical *seen=&uwp_physical[held-1];
        if(any!=1 && !seen->returns && !(any==2 && seen->evicted && !seen->ahead)) { ++uwp_keep_not[6]; continue; }
        UwpPage *page=uwp_page(uwp_physical[held-1].owner);
        if(!page || page->physical/PAGE!=held-1) continue;
        const int result=uwp_swap_keep(page);
        if(result<0) break;
        kept+=result;
    }
    uintptr_t slipped[UWP_SLIPPED];
    const unsigned slips=uwp_slipped_count;
    memcpy(slipped,uwp_slipped,slips*sizeof(*slipped));
    uwp_slipped_count=0;
    uwp_unlock(); read_unlock();
    for(unsigned n=0;n<slips;++n) uwp_slip_told(slipped[n]);
    return kept;
}
static int uwp_swap_protect(UwpPage *page,unsigned index,int prot,int *remapped) {
    unsigned bit=1u<<index;
    uintptr_t address=page->address+index*4096;
    if(prot&PROT_WRITE) uwp_swap_touched(&uwp_physical[page->physical/PAGE]);
    if(page->view_mask&bit) {
        DWORD old;
        if(!VirtualProtect((void *)address,4096,win_prot(prot),&old)) {
            // A read-only section view has a read-only maximum. Replace just that
            // subpage with the new permission; its frame bytes are already complete.
            if(!UnmapViewOfFile2(GetCurrentProcess(),(void *)address,MEM_PRESERVE_PLACEHOLDER)) return 0;
            *remapped=1;
            page->view_mask&=~bit;
            if(prot) {
                if(!MapViewOfFile3(uwp_swap_section,GetCurrentProcess(),(void *)address,
                    (uwp_physical[page->physical/PAGE].frame-1)*PAGE+index*4096,4096,MEM_REPLACE_PLACEHOLDER,win_prot(prot),NULL,0))
                    uwp_fail("swap protection remap",address);
                page->view_mask|=bit;
            }
            if(!page->view_mask) { page->kind=4; --uwp_swap_views; }
        }
    }
    page->protection[index]=prot;
    return 1;
}
static uint64_t uwp_swap_page_out_kind(uint64_t bytes,UwpPage *exclude,int include_views,int pageable) {
    uint64_t released=0;
    for(size_t scanned=0;scanned<uwp_count && released<bytes;++scanned) {
        if(uwp_swap_cursor>=uwp_count) uwp_swap_cursor=0;
        UwpPage *page=&uwp_pages[uwp_swap_cursor++];
        if(page==exclude || !page->mapped || page->pageable!=pageable || (page->kind!=1&&page->kind!=3)) continue;
        if((page->kind==1 && !page->committed) || (page->kind==3 && !include_views)) continue;
        UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
        if(physical->pinned || physical->references!=1 || physical->section || physical->busy) continue;
        if(page->kind==3) {
            physical->hash_valid=0;
            uwp_swap_unmap_view(page);
            released+=PAGE; uwp_swap_out+=PAGE;
            continue;
        }
        int readable=1;
        for(unsigned i=0;i<4;++i)
            if(!(page->protection[i]&PROT_READ)||(page->protection[i]&PROT_EXEC)) readable=0;
        if(!readable) continue;
        DWORD old;
        for(unsigned i=0;i<4;++i)
            if(!VirtualProtect((void *)(page->address+i*4096),4096,PAGE_READONLY,&old))
                uwp_fail("swap write protection",page->address);
        physical->hash=uwp_swap_hash((void *)page->address); physical->hash_valid=1;
        if(!uwp_swap_transfer(page->physical,(void *)page->address,1)) uwp_fail("swap private write",page->address);
        physical->stored=physical->hash;
        if(!uwp_private_release(page)) uwp_fail("swap private page release",page->address);
        page->placed=0;
        page->kind=4;
        page->committed=0;
        uwp_swap_split(page);
        if(!physical->disk) { physical->disk=1; ++uwp_swap_disk_pages; }
        released+=PAGE; uwp_swap_out+=PAGE;
    }
    return released;
}
static uint64_t uwp_swap_page_out_locked(uint64_t bytes,UwpPage *exclude,int include_views) {
    if(!uwp_swap_open()) return 0;
    if(__atomic_load_n(&uwp_pool_bytes,__ATOMIC_RELAXED)) uwp_pool_shrink(uwp_app_really_free()+bytes);
    uint64_t released=uwp_swap_page_out_kind(bytes,exclude,include_views,1);
    if(released<bytes) released+=uwp_swap_page_out_kind(bytes-released,exclude,include_views,2);
    return released;
}
/* Private pages the pager's way (uwp_swap_view_write_out): read-only while a copy goes to the file without
 * the lock, and one that is written meanwhile stays. It was held for every one of those writes. */
static uint64_t uwp_swap_private_write_out(uint64_t bytes,int cold_only) {
    // Not seen in use for this long, in seconds; the last round takes any.
    static const unsigned short ages[3]={30,8,0};
    static uint64_t none_until[3][2]; // a whole search found too few: not again for a moment
    static unsigned char copies[UWP_LEAVE_RUN][PAGE];
    static SRWLOCK one=SRWLOCK_INIT;
    UwpPage *pages[UWP_LEAVE_RUN]; uint64_t hashes[UWP_LEAVE_RUN];
    uint64_t released=0;
    int open=1;
    read_lock();
    AcquireSRWLockExclusive(&one);
    for(int round=uwp_early_room() ? 0 : 2;round<(cold_only ? 1 : 3) && open;++round) for(int pageable=1;pageable<=2 && open && released<bytes;++pageable) {
    if(ages[round] && GetTickCount64()<none_until[round][pageable-1]) continue;
    size_t scanned=0;
    while(released<bytes && scanned<uwp_count) {
        unsigned count=0;
        uwp_lock_for(UWP_FOR_PAGER);
        if(!(open=uwp_swap_open())) { uwp_unlock(); break; }
        for(unsigned looked=0;looked<4096 && scanned<uwp_count && count<UWP_LEAVE_RUN && released+count*PAGE<bytes;++looked,++scanned) {
            if(uwp_swap_cursor>=uwp_count) uwp_swap_cursor=0;
            UwpPage *page=&uwp_pages[uwp_swap_cursor++];
            if(!page->mapped || page->pageable!=pageable || page->kind!=1 || !page->committed) continue;
            UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
            if(physical->pinned || physical->references!=1 || physical->section || physical->busy) continue;
            if((unsigned short)(uwp_now-physical->used)<(cold_only ? 60 : ages[round])) continue;
            if(cold_only && physical->home) continue; // out and back before: the game does use it
            int readable=1;
            for(unsigned i=0;i<4;++i)
                if(!(page->protection[i]&PROT_READ)||(page->protection[i]&PROT_EXEC)) readable=0;
            if(!readable) continue;
            DWORD old;
            for(unsigned i=0;i<4;++i) if(page->protection[i]&PROT_WRITE)
                if(!VirtualProtect((void *)(page->address+i*4096),4096,PAGE_READONLY,&old))
                    uwp_fail("swap write protection",page->address);
            physical->busy=UWP_LEAVING;
            memcpy(copies[count],(void *)page->address,PAGE);
            pages[count++]=page;
        }
        uwp_unlock();
        if(!count) continue;
        for(unsigned n=0;n<count;++n) {
            hashes[n]=uwp_swap_hash(copies[n]);
            // (Busy: nobody else writes this page to the file, or changes `stored`.)
            if(uwp_physical[pages[n]->physical/PAGE].stored==hashes[n]) { ++uwp_swap_clean; continue; }
            if(!uwp_swap_transfer(pages[n]->physical,copies[n],1)) uwp_fail("swap private write",pages[n]->address);
        }
        // Those of the first round were not used for long.
        if(round) for(unsigned n=0;n<count;++n) uwp_pool_add(pages[n]->physical/PAGE,hashes[n],copies[n]);
        uwp_lock_for(UWP_FOR_PAGER);
        for(unsigned n=0;n<count;++n) {
            UwpPage *page=pages[n];
            UwpPhysical *physical=&uwp_physical[page->physical/PAGE];
            const int leaves=physical->busy==UWP_LEAVING && !physical->pinned;
            physical->busy=0;
            if(!leaves) { physical->stored=hashes[n]; uwp_apply_protection(page); ++uwp_swap_kept; continue; }
            physical->hash=physical->stored=hashes[n]; physical->hash_valid=1;
            if(!uwp_private_release(page)) uwp_fail("swap private page release",page->address);
            page->placed=0;
            page->kind=4;
            page->committed=0;
            physical->gone=uwp_second();
            uwp_swap_split(page);
            if(!physical->disk) { physical->disk=1; ++uwp_swap_disk_pages; }
            released+=PAGE; uwp_swap_out+=PAGE;
        }
        uwp_unlock();
        WakeAllConditionVariable(&uwp_swap_idle);
    }
    if(released<bytes) none_until[round][pageable-1]=GetTickCount64()+1000;
    }
    ReleaseSRWLockExclusive(&one);
    read_unlock();
    return released;
}
static uint64_t uwp_swap_reclaim(uint64_t bytes,int include_views) {
    if(!include_views && uwp_lock_parts()) return uwp_swap_private_write_out(bytes,0);
    read_lock();
    uwp_lock_for(UWP_FOR_PAGER);
    uint64_t result=uwp_swap_page_out_locked(bytes,NULL,include_views);
    uwp_unlock();
    read_unlock();
    return result;
}
/* Private pages only: taking views away gives nothing back, their frames stay allocated. */
uint64_t runtime_memory_page_out(uint64_t bytes) { return uwp_swap_reclaim(bytes,0); }
static void uwp_swap_report(void) {
    read_lock(); uwp_lock_shared();
    uint64_t resident=0,pinned=0,heap=0,fixed=0;
    for(size_t i=0;i<uwp_count;++i) {
        const UwpPage *page=&uwp_pages[i];
        if(!page->mapped) continue;
        if(page->pageable!=1) {
            if(page->kind==1 && page->committed) *(page->pageable ? &heap : &fixed)+=PAGE;
            continue;
        }
        if(uwp_physical[page->physical/PAGE].pinned) pinned+=PAGE;
        else if(page->kind==1 && page->committed) resident+=PAGE;
    }
    uint64_t out=uwp_swap_out,in=uwp_swap_in,disk=uwp_swap_disk_pages,views=uwp_swap_views;
    uint64_t checks=uwp_swap_hash_checks,errors=uwp_swap_hash_errors,evictions=uwp_swap_view_evictions;
    LARGE_INTEGER frequency; QueryPerformanceFrequency(&frequency);
    const uint64_t ahead=uwp_swap_ahead,loads=uwp_swap_loads,ticks=uwp_swap_load_ticks,waits=uwp_swap_waits,left=uwp_swap_left,kept=uwp_swap_kept,forced=uwp_swap_forced;
    // Nobody holds the lock alone now: its counters stand still.
    static uint64_t was[4],took[UWP_REASONS],held[UWP_REASONS];
    uint64_t takes[UWP_REASONS],helds[UWP_REASONS],longest[UWP_REASONS],all_takes=0,all_held=0,all_longest=0;
    for(int n=0;n<UWP_REASONS;++n) {
        takes[n]=uwp_lock_takes[n]-took[n]; took[n]=uwp_lock_takes[n];
        helds[n]=uwp_lock_held[n]-held[n]; held[n]=uwp_lock_held[n];
        longest[n]=uwp_lock_held_max[n]; uwp_lock_held_max[n]=0;
        all_takes+=takes[n]; all_held+=helds[n]; if(longest[n]>all_longest) all_longest=longest[n];
    }
    const uint64_t used=uwp_swap_ahead_used,wasted=uwp_swap_ahead_wasted;
    uwp_unlock_shared(); read_unlock();
    uint64_t now[4],longest_wait[2];
    for(int n=0;n<2;++n) {
        now[2*n]=__atomic_load_n(&uwp_lock_waits[n],__ATOMIC_RELAXED); now[2*n+1]=__atomic_load_n(&uwp_lock_wait_ticks[n],__ATOMIC_RELAXED);
        longest_wait[n]=__atomic_exchange_n(&uwp_lock_wait_max[n],0,__ATOMIC_RELAXED);
    }
    const double ms=1000.0/(double)frequency.QuadPart;
    printf("UWP memory lock: alone %" PRIu64 " times, held %.0f ms (longest %.1f ms), %" PRIu64 " waits of %.0f ms in all (longest %.1f ms); shared %" PRIu64 " waits of %.0f ms (longest %.1f ms)\n",
           all_takes,(double)all_held*ms,(double)all_longest*ms,now[0]-was[0],(double)(now[1]-was[1])*ms,(double)longest_wait[0]*ms,
           now[2]-was[2],(double)(now[3]-was[3])*ms,(double)longest_wait[1]*ms);
    memcpy(was,now,sizeof(was));
    static const char *const names[UWP_REASONS]={"other","faults","protections","reads","writes","pager"};
    printf("UWP memory lock alone:");
    for(int n=0;n<UWP_REASONS;++n) printf("%s %s %" PRIu64 " (%.0f ms, longest %.1f)",n ? "," : "",names[n],takes[n],(double)helds[n]*ms,(double)longest[n]*ms);
    printf("\n");
    printf("UWP memory lock alone since the start: reads of the window or disk %" PRIu64 ", private pages %" PRIu64 ", sections %" PRIu64 "; writes %" PRIu64 ", %" PRIu64 ", %" PRIu64 "; hidden pages read with it shared %" PRIu64 "\n",
           uwp_alone_reads[0],uwp_alone_reads[1],uwp_alone_reads[2],uwp_alone_writes[0],uwp_alone_writes[1],uwp_alone_writes[2],uwp_hidden_reads);
    const char *profile=getenv("GOW3_IO_STATS");
    static unsigned reports;
    if(!out&&reports++%6&&!(profile&&*profile=='1')) return;
    printf("UWP swap: out=%" PRIu64 " in=%" PRIu64 " disk=%" PRIu64 " views=%" PRIu64
           " MiB; checks=%" PRIu64 " corrupt=%" PRIu64 " window evictions=%" PRIu64 " (%" PRIu64 " MiB changed)\n",
           out>>20,in>>20,disk*PAGE>>20,views*PAGE>>20,checks,errors,evictions,uwp_swap_written>>20);
    printf("UWP swap: app free %" PRIu64 " MiB, window %" PRIu64 " MiB, read past it %" PRIu64 " MiB\n",uwp_app_free()>>20,uwp_swap_window_bytes>>20,uwp_swap_direct>>20);
    printf("UWP swap: %" PRIu64 " disk reads, %" PRIu64 " us each, %" PRIu64 " pages read ahead (%" PRIu64 " used, %" PRIu64 " not); %" PRIu64 " waits for another thread's; %" PRIu64 " written ahead, %" PRIu64 " kept, %" PRIu64 " evicted in a fault; %" PRIu64 " MiB private again (%" PRIu64 " writes in between), %" PRIu64 " private pages left as they came; %" PRIu64 " MiB left in advance, %" PRIu64 " reads of pages gone for ten seconds at most, %" PRIu64 " that the drawing thread waited for\n",
           loads,loads ? ticks*1000000/(uint64_t)frequency.QuadPart/loads : 0,ahead,used,wasted,waits,left,kept,forced,uwp_swap_kept_pages*PAGE>>20,uwp_swap_slips,uwp_swap_clean,uwp_swap_early>>20,uwp_swap_soon,uwp_swap_draw_loads);
    uwp_pool_report();
    printf("UWP swap: stayed in the window: %" PRIu64 " not mapped, %" PRIu64 " busy, %" PRIu64 " shared, %" PRIu64 " partly hidden, %" PRIu64 " protected, %" PRIu64 " no memory, %" PRIu64 " not seen again\n",
           uwp_keep_not[0],uwp_keep_not[1],uwp_keep_not[2],uwp_keep_not[3],uwp_keep_not[4],uwp_keep_not[5],uwp_keep_not[6]);
    printf("UWP swap pools: unpinned private=%" PRIu64 " pinned=%" PRIu64 " heap=%" PRIu64 " never paged=%" PRIu64 " MiB\n",resident>>20,pinned>>20,heap>>20,fixed>>20);
}
static void *uwp_pager(void *unused) {
    (void)unused;
    uint64_t reported=0;
    int draining=0;
    for(;;) {
        uwp_pool_keep_spare();
        uint64_t limit=gow3_uwp_app_memory_limit(),free_bytes=uwp_app_free();
        __atomic_store_n(&uwp_now,(unsigned short)(GetTickCount64()/1000%65535+1),__ATOMIC_RELAXED);
        const uint64_t want=uwp_early_room() && GetTickCount64()<__atomic_load_n(&uwp_want_until,__ATOMIC_RELAXED) ? __atomic_load_n(&uwp_want_bytes,__ATOMIC_RELAXED) : 0;
        uint64_t out=0;
        if(limit>(UINT64_C(1024)<<20)) {
            if(free_bytes<(UINT64_C(300)<<20)) draining=1;
            // Private pages never come back once out: no more of them than the moment needs.
            if(free_bytes>=(UINT64_C(340)<<20)) draining=0;
            // Shared-frame pages already have a bounded working set. Recycling those
            // repeatedly cannot free more private commit and turns pressure into churn.
            // Small steps: the lock is held for each, and faults and the GPU's reads wait for it.
            static uint64_t nothing_until,none_cold_until,minute,minute_out;
            const uint64_t tick=GetTickCount64();
            if(draining && tick>=nothing_until) {
                out=uwp_swap_reclaim(UINT64_C(512)<<10,0);
                if(!out) nothing_until=tick+1000; // nothing left: the search itself holds the lock
            } else if(!draining && want>free_bytes+(UINT64_C(32)<<20) && tick>=none_cold_until && uwp_lock_parts()) {
                // 96 MiB a minute at most: with no such limit 862 left in six minutes, and the game, whose
                // own reads go unseen, had to wait for many of them again.
                if(tick-minute>=60000) { minute=tick; minute_out=0; }
                if(minute_out<(UINT64_C(96)<<20)) out=uwp_swap_private_write_out(UINT64_C(512)<<10,1);
                minute_out+=out;
                uwp_swap_early+=out;
                if(!out) none_cold_until=tick+2000;
            }
        }
        // Memory to spare: pages in steady use leave the window for private memory.
        static int keeping;
        if(uwp_early_room()) {
            // What lies free helps nobody while the game goes round in the window: down to what the renderer
            // and the compiles need at once.
            const uint64_t least=want+(UINT64_C(24)<<20)>(UINT64_C(390)<<20) ? want+(UINT64_C(24)<<20) : UINT64_C(390)<<20;
            if(free_bytes>least+(UINT64_C(50)<<20)) keeping=1;
            if(free_bytes<least+(UINT64_C(8)<<20)) keeping=0;
        } else {
            if(free_bytes>(UINT64_C(520)<<20)) keeping=1;
            if(free_bytes<(UINT64_C(450)<<20)) keeping=0;
        }
        if(!draining && keeping && uwp_swap_window_frames()>=16384) {
            // The last of it for pages the picture waited for and ones in steady use.
            const int plenty=uwp_early_room() && free_bytes>want+(UINT64_C(450)<<20);
            uwp_swap_keep_some(uwp_early_room() ? 12 : 16,plenty ? 2 : 0);
        }
        // A few frames stay free, so that a fault of the game need not wait for one to be written first.
        unsigned emptied=0;
        uwp_lock_shared();
        const uint64_t frames=uwp_swap_window_frames();
        int low=frames>=4096 && frames-uwp_swap_frame_count<768 && !uwp_swap_window_grows();
        uwp_unlock_shared();
        for(unsigned looked=1,tried=0;low && emptied<1024 && looked && tried<2048;tried+=looked) {
            emptied+=uwp_swap_view_write_out(&looked);
            uwp_pool_keep_spare();
        }
        uint64_t now=GetTickCount64();
        if(now-reported>=5000) {
            uwp_swap_report();
            runtime_thread_cpu_report();
            reported=now;
        }
        Sleep(out||emptied ? 1 : low ? 50 : 10);
    }
    return NULL;
}
void runtime_memory_start_paging(void) {
    if(uwp_swap_started) return;
    const char *enabled=getenv("GOW3_UWP_SWAP");
    if(!enabled || *enabled!='1') { uwp_swap_disabled=1; return; }
    runtime_memory_reserve();
    if(!uwp_swap_open()) { puts("UWP swap: pager could not start"); return; }
    pthread_t thread;
    if(pthread_create(&thread,NULL,uwp_pager,NULL)) uwp_fail("pager thread",0);
    pthread_detach(thread); uwp_swap_started=1;
    printf("UWP swap: pager active, app budget=%" PRIu64 " MiB, pressure headroom=300 MiB\n",gow3_uwp_app_memory_limit()>>20);
}
