/* Diagnostics (runtime_memory.c, when a commit is refused): can a temporary file on the console's SSD
 * back guest memory? Pagefile-backed sections stop at about 700 MiB there. */
static void probe_status(const char *what) {
    MEMORYSTATUSEX s={.dwLength=sizeof(s)};
    SYSTEMTIME t; GetLocalTime(&t);
    GlobalMemoryStatusEx(&s);
    printf("File probe %02u:%02u:%02u.%03u: %s: physical %" PRIu64 " MiB free, commit %" PRIu64 " MiB free\n",
           t.wHour,t.wMinute,t.wSecond,t.wMilliseconds,what,(uint64_t)s.ullAvailPhys>>20,(uint64_t)s.ullAvailPageFile>>20);
    fflush(stdout);
}
static HANDLE probe_file(unsigned number, uint64_t size, int sparse) {
    const char *dir=getenv("GOW3_GPU_USER_DIR");
    char path[600]; wchar_t wide[600];
    snprintf(path,sizeof(path),"%s\\memory-%u.bin",dir ? dir : ".",number);
    for (char *c=path;*c;++c) if (*c=='/') *c='\\';
    MultiByteToWideChar(CP_UTF8,0,path,-1,wide,600);
    CREATEFILE2_EXTENDED_PARAMETERS p={.dwSize=sizeof(p),.dwFileAttributes=FILE_ATTRIBUTE_TEMPORARY,.dwFileFlags=FILE_FLAG_DELETE_ON_CLOSE};
    HANDLE file=CreateFile2(wide,GENERIC_READ|GENERIC_WRITE|DELETE,0,CREATE_ALWAYS,&p);
    if (file==INVALID_HANDLE_VALUE) { printf("File probe: creating %s failed, error %lu\n",path,GetLastError()); return NULL; }
    DWORD done;
    if (sparse && !DeviceIoControl(file,FSCTL_SET_SPARSE,NULL,0,NULL,0,&done,NULL)) printf("File probe: not sparse, error %lu\n",GetLastError());
    LARGE_INTEGER end={.QuadPart=(LONGLONG)size};
    if (!SetFilePointerEx(file,end,NULL,FILE_BEGIN) || !SetEndOfFile(file)) printf("File probe: size not set, error %lu\n",GetLastError());
    HANDLE map=CreateFileMapping2(file,NULL,0,PAGE_READWRITE,0,size,NULL,NULL,0);
    if (!map) printf("File probe: section of %" PRIu64 " MiB failed, error %lu\n",size>>20,GetLastError());
    return map;
}
static void file_probe(void) {
    enum { PARTS=18 };
    const uint64_t part=UINT64_C(256)<<20, whole=UINT64_C(5504)<<20, step=UINT64_C(2)<<20;
    unsigned char *views[PARTS]={0};
    probe_status("start");
    HANDLE one=probe_file(99,whole,1);
    if (one) {
        for (unsigned g=0;g<6;++g) {
            void *v=MapViewOfFile3(one,GetCurrentProcess(),NULL,(uint64_t)g<<30,step,0,PAGE_READWRITE,NULL,0);
            printf("File probe: one file, 2 MiB view at %u GiB: %s (error %lu)\n",g,v ? "OK" : "failed",v ? 0ul : GetLastError());
            if (v) { *(volatile int *)v=1; UnmapViewOfFile(v); }
        }
        void *v=MapViewOfFile3(one,GetCurrentProcess(),NULL,0,whole,0,PAGE_READWRITE,NULL,0);
        printf("File probe: one file, whole view: %s (error %lu)\n",v ? "OK" : "failed",v ? 0ul : GetLastError());
        if (v) UnmapViewOfFile(v);
        CloseHandle(one);
    }
    unsigned count=0;
    for (;count<PARTS;++count) {
        HANDLE map=probe_file(count,part,1);
        if (!map) break;
        views[count]=MapViewOfFile3(map,GetCurrentProcess(),NULL,0,part,0,PAGE_READWRITE,NULL,0);
        if (!views[count]) { printf("File probe: view of file %u failed, error %lu\n",count,GetLastError()); break; }
        if (!count) { /* a second view of the same bytes, as the renderer uses */
            unsigned char *alias=MapViewOfFile3(map,GetCurrentProcess(),NULL,step,step,0,PAGE_READWRITE,NULL,0);
            if (alias) { alias[5]=77; printf("File probe: alias %s\n",views[0][step+5]==77 ? "coherent" : "NOT coherent"); }
            else printf("File probe: alias failed, error %lu\n",GetLastError());
        }
    }
    char text[128];
    snprintf(text,sizeof(text),"%u files of 256 MiB mapped",count);
    probe_status(text);
    for (unsigned pass=0;pass<3;++pass) {
        uint64_t bad=0;
        for (unsigned i=0;i<count;++i) {
            for (uint64_t at=0;at<part;at+=4096) {
                uint64_t *word=(uint64_t *)(views[i]+at), value=((uint64_t)i<<40)+at+1;
                if (!pass) for (unsigned n=0;n<512;n+=8) word[n]=value+n; else if (word[0]!=value) ++bad;
            }
            snprintf(text,sizeof(text),"pass %u, %u MiB %s, %" PRIu64 " wrong pages",pass,(i+1)*256,pass ? "read" : "written",bad);
            if (pass==0 || i+1==count || !(i&3)) probe_status(text);
        }
    }
}
