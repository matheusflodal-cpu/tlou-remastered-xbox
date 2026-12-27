/* CI: loads gow3-runtime.dll the way the packaged app does, from a program without a console, and
 * runs it with a boot file that does not exist. It has to say so in the log and stop by itself. */
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef int32_t (*RunFn)(int32_t, const char *const *, const char *);
/* With --memory: the guest memory self-test (runtime_memory_selftest) instead. */
int WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) {
    (void)a; (void)b; (void)d;
    if (c && strstr(c, "--memory")) _putenv_s("GOW3_UWP_SWAP_FILE", "swap-selftest.bin");
    HMODULE runtime = LoadLibraryA("gow3-runtime.dll");
    if (!runtime) return 100;
    RunFn run = (RunFn)(void (*)(void))GetProcAddress(runtime, "gow3_uwp_run");
    if (!run) return 101;
    const char *const argv[] = {"gow3-runtime", "no-such-boot.bin", "--cpu-only", "--low-image"};
    const char *const memory[] = {"gow3-runtime", "--memory-selftest"};
    if (c && strstr(c, "--memory")) return run(2, memory, "memory.log");
    return run(4, argv, "smoke.log");
}
