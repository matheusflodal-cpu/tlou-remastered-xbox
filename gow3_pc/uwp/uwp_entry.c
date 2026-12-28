/* gow3 UWP: what gow3-runtime.dll exports to the UWP app (gow3_uwp_host.h).
 *
 * The desktop build is gow3-probe.exe, started by tools/probe_tlou.py with a command line and an
 * environment. A packaged app cannot start processes, so the same program is a DLL here: the app
 * sets the environment with gow3_uwp_setenv and calls gow3_uwp_run with the command line the PC
 * staging step wrote (tools/probe_tlou.py --stage). probe.c's main is compiled as
 * gow3_probe_main for this build (CMakeLists.txt). */
#if defined(_WIN32) && defined(GOW3_UWP)
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gow3_uwp_host.h"

#define EXPORT __declspec(dllexport)

int gow3_probe_main(int argc, char **argv);
void runtime_memory_reserve(void); /* src/runtime_memory.c */
uintptr_t runtime_memory_free_end(void);
extern IMAGE_DOS_HEADER __ImageBase;

static gow3_uwp_host host_table;
static int host_set;

const gow3_uwp_host *gow3_uwp_host_get(void) { return host_set ? &host_table : NULL; }

EXPORT int32_t gow3_uwp_api_version(void) { return GOW3_UWP_HOST_VERSION; }

EXPORT void gow3_uwp_set_host(const gow3_uwp_host *host) {
    if (!host || host->version != GOW3_UWP_HOST_VERSION) return;
    host_table = *host;
    host_set = 1;
}

/* Both the CRT's environment (getenv) and the process's (GetEnvironmentVariable): the runtime
 * reads the first, Vulkan drivers and libraries may read the second. */
EXPORT int32_t gow3_uwp_setenv(const char *name, const char *value) {
    if (!name || !*name) return -1;
    if (_putenv_s(name, value ? value : "")) return -1;
    wchar_t wname[256], wvalue[4096];
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 256) &&
        MultiByteToWideChar(CP_UTF8, 0, value ? value : "", -1, wvalue, 4096))
        SetEnvironmentVariableW(wname, value && *value ? wvalue : NULL);
    return 0;
}

/* The C runtime ends the process at once, with nothing in any log, when a function gets an invalid
 * argument. Name the caller instead and let the function return its error. */
static void __cdecl invalid_parameter(const wchar_t *expression, const wchar_t *function, const wchar_t *file,
                                      unsigned line, uintptr_t reserved) {
    (void)expression; (void)function; (void)file; (void)line; (void)reserved;
    static volatile LONG reports;
    if (InterlockedIncrement(&reports) > 20) return;
    void *frames[12];
    const USHORT count = CaptureStackBackTrace(1, 12, frames, NULL);
    char text[512];
    int used = snprintf(text, sizeof(text), "UWP: invalid parameter given to the C runtime, called from");
    for (USHORT i = 0; i < count && used > 0 && used < (int)sizeof(text) - 32; ++i) {
        HMODULE module = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)frames[i], &module);
        used += snprintf(text + used, sizeof(text) - (size_t)used, " %s+0x%llx",
                         module == (HMODULE)&__ImageBase ? "runtime" : "other",
                         (unsigned long long)((uintptr_t)frames[i] - (uintptr_t)module));
    }
    puts(text);
}

EXPORT int32_t gow3_uwp_reserve(char *text, int32_t size) {
    const uintptr_t end = runtime_memory_free_end();
    if (text && size > 0) snprintf(text, (size_t)size, "free up to %llx", (unsigned long long)end);
    if (end < (uintptr_t)0x1000000000 + ((uintptr_t)64 << 30)) return ERROR_INVALID_ADDRESS;
    runtime_memory_reserve(); /* ends the process itself when Windows refuses */
    return 0;
}

/* boot.log is written by a thread of its own. Unbuffered output straight to the file made every line wait
 * for the disk, whichever thread said it; with the disk busy with guest memory that held the drawing
 * threads for half a second to four seconds. Lines go through a pipe now, which only waits when full.
 * A byte 1 asks for word that everything before it is in the file (uwp_log_flush). */
#define LOG_PIPE (4u << 20)
#define LOG_MARK '\x01'
static HANDLE log_read, log_file, log_flushed;
static DWORD log_thread_id;
static volatile LONG log_marks;
static DWORD WINAPI log_writer(LPVOID argument) {
    static char data[65536];
    (void)argument;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    DWORD size;
    while (ReadFile(log_read, data, sizeof(data), &size, NULL)) {
        DWORD kept = 0;
        LONG marks = 0;
        for (DWORD i = 0; i < size; ++i) {
            if (data[i] == LOG_MARK) ++marks;
            else data[kept++] = data[i];
        }
        DWORD written;
        if (kept) WriteFile(log_file, data, kept, &written, NULL);
        if (marks) { InterlockedAdd(&log_marks, marks); SetEvent(log_flushed); }
    }
    return 0;
}
/* Before the process ends: waits (3 s at most) until what was printed so far is in boot.log. */
void uwp_log_flush(void) {
    if (!log_thread_id || GetCurrentThreadId() == log_thread_id) return;
    static volatile LONG asked;
    const char mark = LOG_MARK;
    const LONG mine = InterlockedIncrement(&asked);
    if (_write(_fileno(stdout), &mark, 1) != 1) return;
    for (int i = 0; i < 300 && log_marks < mine; ++i) WaitForSingleObject(log_flushed, 10);
}
static void log_through_a_thread(void) {
    const int file = _dup(_fileno(stdout));
    HANDLE write_end = NULL;
    if (file < 0) return;
    log_file = (HANDLE)_get_osfhandle(file);
    log_flushed = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!log_flushed || !CreatePipe(&log_read, &write_end, NULL, LOG_PIPE)) {
        printf("UWP: boot.log is written directly (error %lu)\n", GetLastError());
        return;
    }
    const int out = _open_osfhandle((intptr_t)write_end, _O_TEXT);
    HANDLE thread = out < 0 ? NULL : CreateThread(NULL, 0, log_writer, NULL, CREATE_SUSPENDED, &log_thread_id);
    if (!thread) { log_thread_id = 0; return; }
    if (_dup2(out, _fileno(stdout))) { log_thread_id = 0; return; }
    ResumeThread(thread);
    CloseHandle(thread);
    _close(out);
}

typedef struct { int argc; char **argv; int code; } MainCall;
static DWORD WINAPI main_thread(LPVOID argument) {
    MainCall *call = argument;
    call->code = gow3_probe_main(call->argc, call->argv);
    return 0;
}

EXPORT int32_t gow3_uwp_run(int32_t argc, const char *const *argv, const char *log_path) {
    if (argc < 2 || !argv) return 2;
    _set_invalid_parameter_handler(invalid_parameter);
    /* No console in an app: the game's output goes to the log the app shows on failure. */
    if (log_path && *log_path) {
        if (freopen(log_path, "w", stdout)) {
            /* Unbuffered: a sudden end keeps every line. (_IOLBF with size 0 is an invalid
             * parameter in the UCRT, which ends the process without a word.) */
            setvbuf(stdout, NULL, _IONBF, 0);
            log_through_a_thread();
            /* stderr into the same file, as `> boot.log 2>&1` does on the PC. An app has no
             * console: stderr has no descriptor until it is opened on something. */
            if (freopen("NUL", "w", stderr) || freopen(log_path, "a", stderr)) {
                if (_fileno(stdout) >= 0 && _fileno(stderr) >= 0) _dup2(_fileno(stdout), _fileno(stderr));
                setvbuf(stderr, NULL, _IONBF, 0);
            }
        }
    }
    printf("UWP: gow3-runtime starting (%d arguments)\n", argc);
    char **copy = calloc((size_t)argc + 1, sizeof(*copy));
    if (!copy) return 3;
    for (int i = 0; i < argc; ++i) copy[i] = _strdup(argv[i] ? argv[i] : "");
    MainCall call = {argc, copy, 0};
    /* The guest's main thread: 16 MiB of stack, all committed, as the PC's gow3-probe.exe is linked.
     * PS4 code has no stack probes, so it writes past the guard page of a growing stack. */
    HANDLE thread = CreateThread(NULL, (SIZE_T)16 << 20, main_thread, &call, 0, NULL);
    if (!thread) { printf("UWP: no thread for the game (error %lu)\n", GetLastError()); return 4; }
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    const int code = call.code;
    printf("UWP: gow3-runtime returned %d\n", code);
    fflush(stdout);
    uwp_log_flush();
    return code;
}

/* How far loading this DLL got, as lines in the file named by GOW3_LOAD_LOG: plain Windows calls only,
 * since the C runtime is not up yet. */
static void load_step(const char *text) {
    wchar_t path[512];
    const DWORD length = GetEnvironmentVariableW(L"GOW3_LOAD_LOG", path, 512);
    if (!length || length >= 512) return;
    CREATEFILE2_EXTENDED_PARAMETERS p = {.dwSize = sizeof(p), .dwFileAttributes = FILE_ATTRIBUTE_NORMAL};
    const HANDLE file = CreateFile2(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_ALWAYS, &p);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(file, text, (DWORD)strlen(text), &written, NULL);
    CloseHandle(file);
}
__attribute__((constructor(101))) static void constructors_begin(void) { load_step("runtime load: constructors begin\n"); }
__attribute__((constructor(65535))) static void constructors_end(void) { load_step("runtime load: last constructors\n"); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) load_step("runtime load: DllMain\n");
    return TRUE;
}
#endif
