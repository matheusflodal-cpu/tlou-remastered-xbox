/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Linux only. Exercise the actual terminal callback inside a forked copy of
 * the test process before any threads have been created in the parent. */
#include <sys/wait.h>
#include <limits.h>

typedef void (ABI *GuestHardExit)(int);
static GuestHardExit exit_import;
static int exit_status,exit_module;
static void unexpected_cleanup(void) {
    (void)write(exit_checkpoint_fd,"atexit",6);
}
static void *exit_worker(void *unused) {
    (void)unused;
    exit_import(exit_status);
    _Exit(93); /* unexpected return */
}
static int ABI exit_init0(uint64_t argc,void *argv,void *param) {
    assert(!argc && !argv && !param);
    heap_sequence_test(require_function("p5EcQeEeJAE#libkernel"),
                       require_function("NWtTN10cJzE#libSceLibcInternalExt"));
    if (!exit_module) exit_worker(NULL);
    return 0;
}
static int ABI exit_init1(uint64_t argc,void *argv,void *param) {
    assert(!argc && !argv && !param && exit_module==1 && heap_stage==4);
    pthread_t worker;
    assert(!pthread_create(&worker,NULL,exit_worker,NULL));
    assert(!pthread_join(worker,NULL));
    _Exit(94); /* terminating only the worker is incorrect */
}
static void test_exit_case(int module,int status) {
    int fd[2];
    assert(!pipe(fd));
    pid_t child=fork();
    assert(child>=0);
    if (!child) {
        close(fd[0]);
        exit_checkpoint_fd=fd[1];
        exit_status=status;
        exit_module=module;
        assert(!atexit(unexpected_cleanup));
        FILE *pending=fdopen(dup(fd[1]),"w");
        static char buffer[128];
        assert(pending && !setvbuf(pending,buffer,_IOFBF,sizeof buffer));
        assert(fputc('!',pending)=='!'); /* must stay buffered */
        TlouInitPlan plan={.count=2,.targets={{32,(void *)exit_init0},{64,(void *)exit_init1}}};
        tlou_boot_call_init(&plan);
        _Exit(95);
    }
    close(fd[1]);
    char log[2048]={0};
    size_t used=0;
    for (;;) {
        assert(used<sizeof log-1);
        ssize_t n=read(fd[0],log+used,sizeof log-1-used);
        if (n<0 && errno==EINTR) continue;
        assert(n>=0);
        if (!n) break;
        used+=(size_t)n;
    }
    close(fd[0]);
    int result;
    assert(waitpid(child,&result,0)==child && WIFEXITED(result));
    assert(WEXITSTATUS(result)==(status&255));
    char expected[1024];
    int length=snprintf(expected,sizeof expected,
        "Game module 0 initializer: START offset=32\n"
        "Module init: attaching guest thread\n"
        "Module init: calling guest initializer\n"
        "Module init: entered application heap registration\n"
        "Module init: completed application heap registration\n"
        "Module init: entered sceLibcHeapGetTraceInfo\n"
        "Module init: returned from sceLibcHeapGetTraceInfo\n"
        "%sModule init: guest _exit status=%d\n",
        module ? "Game module 0 initializer returned 0\n"
                 "Game module 1 initializer: START offset=64\n"
                 "Module init: calling guest initializer\n" : "",status);
    assert(length>0 && (size_t)length==used && !memcmp(log,expected,used));
}
static void exit_test(void) {
    assert(!tlou_boot_packaged_export("6Z83sYWFlA8#libScePosix",0));
    assert(!tlou_boot_packaged_export("6Z83sYWFlA8#libc",0));
    exit_import=(GuestHardExit)require_function("6Z83sYWFlA8#libkernel");
    const int statuses[]={0,37,-1,256,INT_MIN,INT_MAX};
    for (int module=0;module<2;++module)
        for (size_t i=0;i<sizeof statuses/sizeof *statuses;++i)
            test_exit_case(module,statuses[i]);
    assert(!init_events && !heap_stage && !runtime_application_heap_api());
    puts("PASS: 651 _exit after 673 in 12 child processes, worker termination and no atexit or stdio flush");
}
