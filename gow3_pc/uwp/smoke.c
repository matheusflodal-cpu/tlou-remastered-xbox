/* CI: loads gow3-runtime.dll the way the packaged app does, from a program without a console, and
 * runs it with a boot file that does not exist. It has to say so in the log and stop by itself. */
#include <windows.h>
#include <stdint.h>
typedef int32_t (*RunFn)(int32_t, const char *const *, const char *);
int WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) {
    (void)a; (void)b; (void)c; (void)d;
    HMODULE runtime = LoadLibraryA("gow3-runtime.dll");
    if (!runtime) return 100;
    RunFn run = (RunFn)(void (*)(void))GetProcAddress(runtime, "gow3_uwp_run");
    if (!run) return 101;
    const char *const argv[] = {"gow3-runtime", "no-such-boot.bin", "--cpu-only", "--low-image"};
    return run(4, argv, "smoke.log");
}
