/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Same diagnostic on UWP and Linux. Both workers are joined in sequence. */
struct GuestThread;
struct ThreadAttr;
typedef void *(ABI *SmokeGuestEntry)(void*);
typedef int32_t (ABI *SmokeThreadCreate)(struct GuestThread**,struct ThreadAttr**,SmokeGuestEntry,void*,const char*);
typedef int32_t (ABI *SmokeThreadJoin)(struct GuestThread*,void**);
typedef void *(ABI *SmokeThreadSelf)(void);
typedef void (ABI *SmokeThreadExit)(void*);
typedef int32_t (ABI *SmokeOnce)(int32_t*,void (ABI *)(void));
typedef int32_t (ABI *SmokeKeyCreate)(uint32_t*,KeyDestructor);
typedef int32_t (ABI *SmokeKeyDelete)(uint32_t);
typedef int32_t (ABI *SmokeKeySet)(uint32_t,void*);
typedef void *(ABI *SmokeKeyGet)(uint32_t);

static uint32_t smoke_key;
static int32_t smoke_once_state;
static unsigned smoke_init_count, smoke_cleanup_count;
static ABI void smoke_initialize(void) { ++smoke_init_count; }
static ABI void smoke_destroy(void *value) {
    if (key_get(smoke_key)) return; /* Must be cleared before the callback. */
    if (value==(void*)42 && smoke_cleanup_count==0) ++smoke_cleanup_count;
    if (value==(void*)99 && smoke_cleanup_count==1) ++smoke_cleanup_count;
}
static ABI void *smoke_guest_thread_entry(void *arg) {
    SmokeThreadSelf self=(SmokeThreadSelf)runtime_thread_resolve("aI+OeCz8xrQ#libkernel");
    SmokeOnce once=(SmokeOnce)tlou_boot_runtime_import("14bOACANTBo#libkernel",0);
    SmokeKeyGet get=(SmokeKeyGet)tlou_boot_runtime_import("eoht7mQOCmo#libkernel",0);
    SmokeKeySet set=(SmokeKeySet)tlou_boot_runtime_import("+BzXYkqYeLE#libkernel",0);
    if(!self || !self() || *runtime_errno()!=0) return (void*)1;
    if(!once || !get || !set || once(&smoke_once_state,smoke_initialize)) return (void*)3;
    if(get(smoke_key) || set(smoke_key,arg) || get(smoke_key)!=arg) return (void*)4;
    *runtime_errno()=123;
    if((uintptr_t)arg==42) return (void*)42;
    SmokeThreadExit guest_exit=(SmokeThreadExit)runtime_thread_resolve("3kg7rT0NQIs#libkernel");
    if(!guest_exit) return (void*)5;
    guest_exit(arg);
    return (void*)2;
}
int tlou_runtime_thread_selftest(void) {
    static const uint32_t tls_data=42;
    runtime_set_main_tls(&tls_data,sizeof(tls_data),64,64);
    runtime_thread_attach_main();
    *runtime_errno()=77;
    SmokeThreadCreate create=(SmokeThreadCreate)runtime_thread_resolve("6UgtwV+0zb4#libkernel");
    SmokeThreadJoin join=(SmokeThreadJoin)runtime_thread_resolve("onNY9Byn-W8#libkernel");
    SmokeKeyCreate make=(SmokeKeyCreate)tlou_boot_runtime_import("geDaqgH9lTg#libkernel",0);
    SmokeKeyDelete drop=(SmokeKeyDelete)tlou_boot_runtime_import("PrdHuuDekhY#libkernel",0);
    if(!create || !join || !make || !drop) return 1;
    smoke_once_state=0;
    smoke_init_count=smoke_cleanup_count=0;
    if(make(&smoke_key,smoke_destroy)) return 7;
    struct GuestThread *first=NULL,*second=NULL;
    void *result=NULL;
    int status=0;
    if(key_set(smoke_key,(void*)77)) status=8;
    else if(create(&first,NULL,smoke_guest_thread_entry,(void*)42,"smoke-return")) status=2;
    else if(join(first,&result)||result!=(void*)42) status=3;
    else if(create(&second,NULL,smoke_guest_thread_entry,(void*)99,"smoke-exit")) status=4;
    else if(join(second,&result)||result!=(void*)99) status=5;
    else if(*runtime_errno()!=77 || first==second || join(second,NULL)==0) status=6;
    else if(smoke_init_count!=1 || smoke_cleanup_count!=2 || key_get(smoke_key)!=(void*)77) status=9;
    if(drop(smoke_key) && !status) status=10;
    *runtime_errno()=0;
    return status;
}
