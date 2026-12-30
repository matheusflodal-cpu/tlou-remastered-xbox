/* Pages that left the game's memory a moment ago, compressed, in memory that would lie free otherwise.
 *
 * With the game in the Boston streets 394,000 pages of 16 KiB came back from the SSD in half an hour, 0.8 ms
 * each, and two of three had left at most ten seconds before; the frames that took over 100 ms were where
 * they came by the hundred a second. The 300-400 MiB the app keeps free for the renderer hold those pages:
 * oldest first out, in chunks that are given back at once when the memory is needed (uwp_app_free counts
 * them as free). The page file still gets every page, so nothing here is needed for the bytes to be right:
 * an entry counts only while its hash is that of the page's bytes in the file.
 * GOW3_PAGE_POOL=0: off; else its largest size in MiB (192). */

#define UWP_POOL_CHUNK (UINT64_C(4)<<20)
#define UWP_POOL_CHUNKS 96
#define UWP_POOL_SPARE (UINT64_C(200)<<20) /* what really stays free */
typedef struct { uint64_t hash; unsigned index,size; } UwpPoolEntry; /* size PAGE: as it was */

static unsigned char *uwp_pool_memory;
static uint64_t *uwp_pool_at; /* per physical page: the chunk's generation << 32 | place / 16 */
static unsigned uwp_pool_generation[UWP_POOL_CHUNKS]; /* 0: not committed */
static unsigned uwp_pool_next=1,uwp_pool_chunk,uwp_pool_used,uwp_pool_limit;
static int uwp_pool_open; /* 1 ready, -1 off */
static uint64_t uwp_pool_bytes; /* committed */
static uint64_t uwp_pool_hits,uwp_pool_hit_ticks,uwp_pool_added,uwp_pool_added_bytes,uwp_pool_bad,uwp_pool_given;
static SRWLOCK uwp_pool_lock=SRWLOCK_INIT; /* shared: an entry is read. Innermost: nothing is locked under it */

/* The LZ4 block format, a greedy search and a decoder that trusts nothing. Pages only: offsets fit. */
static unsigned uwp_lz_load4(const unsigned char *p) { unsigned v; memcpy(&v,p,4); return v; }
static unsigned char *uwp_lz_length(unsigned char *out,unsigned rest) {
    for(;rest>=255;rest-=255) *out++=255;
    *out++=(unsigned char)rest;
    return out;
}
/* Bytes written, 0 when they would be more than limit. */
static unsigned uwp_lz_pack(const unsigned char *in,unsigned size,unsigned char *out,unsigned limit,unsigned short *table) {
    const unsigned char *const end=in+size,*const last=end-12,*anchor=in,*p=in;
    unsigned char *const start=out,*const stop=out+limit;
    memset(table,0,4096*sizeof(*table));
    unsigned misses=0;
    while(p<last) {
        const unsigned bytes=uwp_lz_load4(p),slot=(bytes*UINT32_C(2654435761))>>20;
        const unsigned char *match=in+table[slot];
        table[slot]=(unsigned short)(p-in);
        if(match>=p || uwp_lz_load4(match)!=bytes) { p+=1+(misses++>>5); continue; }
        misses=0;
        while(p>anchor && match>in && p[-1]==match[-1]) { --p; --match; }
        const unsigned char *q=p+4,*m=match+4;
        while(q+8<=end-5) {
            uint64_t a,b; memcpy(&a,q,8); memcpy(&b,m,8);
            if(a!=b) { q+=__builtin_ctzll(a^b)>>3; goto ended; }
            q+=8; m+=8;
        }
        while(q<end-5 && *q==*m) { ++q; ++m; }
ended:;
        const unsigned literals=(unsigned)(p-anchor),length=(unsigned)(q-p)-4,offset=(unsigned)(p-match);
        if(out+literals+literals/255+length/255+8>stop) return 0;
        unsigned char *token=out++;
        *token=(unsigned char)((literals<15 ? literals : 15)<<4 | (length<15 ? length : 15));
        if(literals>=15) out=uwp_lz_length(out,literals-15);
        memcpy(out,anchor,literals); out+=literals;
        *out++=(unsigned char)offset; *out++=(unsigned char)(offset>>8);
        if(length>=15) out=uwp_lz_length(out,length-15);
        p=anchor=q;
    }
    const unsigned literals=(unsigned)(end-anchor);
    if(out+literals+literals/255+2>stop) return 0;
    *out++=(unsigned char)((literals<15 ? literals : 15)<<4);
    if(literals>=15) out=uwp_lz_length(out,literals-15);
    memcpy(out,anchor,literals); out+=literals;
    return (unsigned)(out-start);
}
static int uwp_lz_unpack(const unsigned char *in,unsigned size,unsigned char *out,unsigned full) {
    const unsigned char *const end=in+size; unsigned char *const start=out,*const stop=out+full;
    while(in<end) {
        const unsigned token=*in++;
        size_t literals=token>>4,length=token&15;
        if(literals==15) for(unsigned more=255;more==255;literals+=more) { if(in>=end) return 0; more=*in++; }
        if(literals>(size_t)(end-in) || literals>(size_t)(stop-out)) return 0;
        memcpy(out,in,literals); in+=literals; out+=literals;
        if(in==end) break;
        if(end-in<2) return 0;
        const size_t offset=in[0]|(size_t)in[1]<<8; in+=2;
        if(length==15) for(unsigned more=255;more==255;length+=more) { if(in>=end) return 0; more=*in++; }
        length+=4;
        if(!offset || offset>(size_t)(out-start) || length>(size_t)(stop-out)) return 0;
        const unsigned char *from=out-offset;
        if(offset>=8 && length+8<=(size_t)(stop-out)) {
            for(size_t n=0;n<length;n+=8) memcpy(out+n,from+n,8);
            out+=length;
        } else while(length--) *out++=*from++;
    }
    return out==stop;
}

/* Pool lock held alone. */
static void uwp_pool_drop(unsigned chunk) {
    if(!uwp_pool_generation[chunk]) return;
    uwp_pool_generation[chunk]=0;
    VirtualFree(uwp_pool_memory+chunk*UWP_POOL_CHUNK,UWP_POOL_CHUNK,MEM_DECOMMIT);
    __atomic_fetch_sub(&uwp_pool_bytes,UWP_POOL_CHUNK,__ATOMIC_RELAXED);
}
static int uwp_pool_ready(void) {
    if(__atomic_load_n(&uwp_pool_open,__ATOMIC_ACQUIRE)) return uwp_pool_open>0;
    AcquireSRWLockExclusive(&uwp_pool_lock);
    if(!uwp_pool_open) {
        const char *env=getenv("GOW3_PAGE_POOL");
        uint64_t most=env && *env ? strtoull(env,NULL,10) : 192;
        if(most==1) most=192;
        uwp_pool_limit=(unsigned)((most<<20)/UWP_POOL_CHUNK);
        if(uwp_pool_limit>UWP_POOL_CHUNKS) uwp_pool_limit=UWP_POOL_CHUNKS;
        if(uwp_pool_limit>=2) {
            uwp_pool_memory=VirtualAlloc(NULL,uwp_pool_limit*UWP_POOL_CHUNK,MEM_RESERVE,PAGE_READWRITE);
            uwp_pool_at=calloc((size_t)((POOL_SIZE+FLEX_SPAN)/PAGE),sizeof(*uwp_pool_at));
        }
        const int ready=uwp_pool_memory && uwp_pool_at;
        printf("UWP pool: pages that just left stay compressed in up to %" PRIu64 " MiB%s\n",ready ? uwp_pool_limit*UWP_POOL_CHUNK>>20 : 0,
               ready ? "" : " (off)");
        __atomic_store_n(&uwp_pool_open,ready ? 1 : -1,__ATOMIC_RELEASE);
    }
    ReleaseSRWLockExclusive(&uwp_pool_lock);
    return uwp_pool_open>0;
}
/* Pool lock held, at least shared: the page's entry with these bytes; *age: chunks begun since. */
static const UwpPoolEntry *uwp_pool_find(uint64_t index,uint64_t hash,unsigned *age) {
    const uint64_t at=__atomic_load_n(&uwp_pool_at[index],__ATOMIC_RELAXED);
    if(!at) return NULL;
    const uint64_t place=(at&UINT32_MAX)*16; const unsigned chunk=(unsigned)(place/UWP_POOL_CHUNK);
    if(chunk>=uwp_pool_limit || uwp_pool_generation[chunk]!=(unsigned)(at>>32)) return NULL;
    const UwpPoolEntry *entry=(const UwpPoolEntry *)(uwp_pool_memory+place);
    if(entry->index!=index || entry->hash!=hash) return NULL;
    if(age) *age=uwp_pool_next-1-uwp_pool_generation[chunk];
    return entry;
}
static int uwp_pool_has(uint64_t index,uint64_t hash) {
    if(!hash || __atomic_load_n(&uwp_pool_open,__ATOMIC_ACQUIRE)<=0) return 0;
    AcquireSRWLockShared(&uwp_pool_lock);
    const int has=uwp_pool_find(index,hash,NULL)!=NULL;
    ReleaseSRWLockShared(&uwp_pool_lock);
    return has;
}
/* The page's bytes as the file has them (hash: UwpPhysical's `stored`), if they are here. */
static int uwp_pool_load(uint64_t index,uint64_t hash,unsigned char *data) {
    if(!hash || __atomic_load_n(&uwp_pool_open,__ATOMIC_ACQUIRE)<=0) return 0;
    const uint64_t start=uwp_ticks();
    AcquireSRWLockShared(&uwp_pool_lock);
    const UwpPoolEntry *entry=uwp_pool_find(index,hash,NULL);
    int good=entry!=NULL;
    if(good) {
        const unsigned char *bytes=(const unsigned char *)(entry+1);
        if(entry->size==PAGE) memcpy(data,bytes,PAGE);
        else good=uwp_lz_unpack(bytes,entry->size,data,(unsigned)PAGE);
    }
    ReleaseSRWLockShared(&uwp_pool_lock);
    if(!entry) return 0;
    if(!good || uwp_swap_hash(data)!=hash) { __atomic_fetch_add(&uwp_pool_bad,1,__ATOMIC_RELAXED); return 0; }
    __atomic_fetch_add(&uwp_pool_hits,1,__ATOMIC_RELAXED);
    __atomic_fetch_add(&uwp_pool_hit_ticks,uwp_ticks()-start,__ATOMIC_RELAXED);
    return 1;
}
/* What the page file has just been given for this page. Not under the commit lock: it takes some 30 us. */
static void uwp_pool_add(uint64_t index,uint64_t hash,const unsigned char *data) {
    static struct { unsigned char packed[PAGE]; unsigned short table[4096]; int used; } work[3];
    if(!hash || !uwp_pool_ready()) return;
    unsigned age=0;
    AcquireSRWLockShared(&uwp_pool_lock);
    const int has=uwp_pool_find(index,hash,&age)!=NULL;
    ReleaseSRWLockShared(&uwp_pool_lock);
    if(has && age<uwp_pool_bytes/UWP_POOL_CHUNK/2) return; // it stays for long enough yet
    int mine=0;
    while(mine<3 && __atomic_exchange_n(&work[mine].used,1,__ATOMIC_ACQUIRE)) ++mine;
    if(mine==3) return;
    // Hardly smaller: as it is, which is faster to read.
    unsigned size=uwp_lz_pack(data,(unsigned)PAGE,work[mine].packed,(unsigned)PAGE*7/8,work[mine].table);
    const unsigned char *bytes=size ? work[mine].packed : data;
    if(!size) size=(unsigned)PAGE;
    const unsigned whole=(unsigned)((sizeof(UwpPoolEntry)+size+15)&~15u);
    AcquireSRWLockExclusive(&uwp_pool_lock);
    if(!uwp_pool_generation[uwp_pool_chunk] || uwp_pool_used+whole>UWP_POOL_CHUNK) {
        // A new chunk while memory lies free, else the oldest one again.
        unsigned empty=uwp_pool_limit,oldest=uwp_pool_limit,chunks=0;
        for(unsigned n=0;n<uwp_pool_limit;++n) {
            if(!uwp_pool_generation[n]) { if(empty==uwp_pool_limit) empty=n; continue; }
            ++chunks;
            if(oldest==uwp_pool_limit || uwp_pool_generation[n]<uwp_pool_generation[oldest]) oldest=n;
        }
        unsigned chosen=oldest;
        if(empty<uwp_pool_limit && uwp_app_really_free()>UWP_POOL_SPARE+4*UWP_POOL_CHUNK &&
           VirtualAlloc(uwp_pool_memory+empty*UWP_POOL_CHUNK,UWP_POOL_CHUNK,MEM_COMMIT,PAGE_READWRITE)) {
            chosen=empty;
            __atomic_fetch_add(&uwp_pool_bytes,UWP_POOL_CHUNK,__ATOMIC_RELAXED);
        } else if(chunks<2) chosen=uwp_pool_limit;
        if(chosen==uwp_pool_limit) goto done;
        uwp_pool_generation[chosen]=uwp_pool_next++;
        uwp_pool_chunk=chosen; uwp_pool_used=0;
    }
    {
        const uint64_t place=uwp_pool_chunk*UWP_POOL_CHUNK+uwp_pool_used;
        UwpPoolEntry *entry=(UwpPoolEntry *)(uwp_pool_memory+place);
        entry->hash=hash; entry->index=(unsigned)index; entry->size=size;
        memcpy(entry+1,bytes,size);
        uwp_pool_used+=whole;
        __atomic_store_n(&uwp_pool_at[index],(uint64_t)uwp_pool_generation[uwp_pool_chunk]<<32|place/16,__ATOMIC_RELAXED);
        ++uwp_pool_added; uwp_pool_added_bytes+=whole;
    }
done:
    ReleaseSRWLockExclusive(&uwp_pool_lock);
    __atomic_store_n(&work[mine].used,0,__ATOMIC_RELEASE);
}
/* Chunks go, oldest first, until this much is really free. */
static void uwp_pool_shrink(uint64_t wanted) {
    if(!__atomic_load_n(&uwp_pool_bytes,__ATOMIC_RELAXED)) return;
    uint64_t free_bytes=uwp_app_really_free();
    if(free_bytes>=wanted) return;
    AcquireSRWLockExclusive(&uwp_pool_lock);
    while(free_bytes<wanted && uwp_pool_bytes) {
        unsigned oldest=uwp_pool_limit;
        for(unsigned n=0;n<uwp_pool_limit;++n)
            if(uwp_pool_generation[n] && (oldest==uwp_pool_limit || uwp_pool_generation[n]<uwp_pool_generation[oldest])) oldest=n;
        if(oldest==uwp_pool_limit) break;
        uwp_pool_drop(oldest);
        free_bytes+=UWP_POOL_CHUNK; uwp_pool_given+=UWP_POOL_CHUNK;
    }
    ReleaseSRWLockExclusive(&uwp_pool_lock);
}
static void uwp_pool_report(void) {
    if(uwp_pool_open<=0) return;
    static uint64_t hits,ticks,reads;
    const uint64_t now=uwp_pool_hits,spent=uwp_pool_hit_ticks,disk=uwp_swap_loads;
    LARGE_INTEGER frequency; QueryPerformanceFrequency(&frequency);
    printf("UWP pool: %" PRIu64 " MiB, %" PRIu64 " pages came from it in 5 s (%.1f us each), %" PRIu64 " reads of the disk; since the start %" PRIu64 " came, %" PRIu64 " added at %.0f%% of their size, %" PRIu64 " bad, %" PRIu64 " MiB given back; %" PRIu64 " MiB really free\n",
           uwp_pool_bytes>>20,now-hits,now>hits ? (double)(spent-ticks)*1e6/(double)frequency.QuadPart/(double)(now-hits) : 0.0,disk-reads,
           now,uwp_pool_added,uwp_pool_added ? (double)uwp_pool_added_bytes*100.0/((double)uwp_pool_added*(double)PAGE) : 0.0,uwp_pool_bad,uwp_pool_given>>20,uwp_app_really_free()>>20);
    hits=now; ticks=spent; reads=disk;
}
