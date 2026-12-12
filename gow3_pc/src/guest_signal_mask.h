/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TLOU_GUEST_SIGNAL_MASK_H
#define TLOU_GUEST_SIGNAL_MASK_H
#include "runtime.h"
#include <string.h>

/* FreeBSD guest numbering. These operations affect only guest TLS, never
 * the host's signal handlers or the loader's fault recovery mechanism. */
typedef struct { uint32_t bits[4]; } GuestSigset;
_Static_assert(sizeof(GuestSigset)==16,"guest signal mask ABI");
GuestSigset *runtime_signal_mask(void);

static inline ABI int32_t guest_sigprocmask(int how,const GuestSigset *set,GuestSigset *old) {
    if (set && (how<1 || how>3)) { *runtime_errno()=22; return -1; }
    GuestSigset *mask=runtime_signal_mask();
    GuestSigset previous=*mask;
    if (set) {
        /* Consume the entire input before writing old, even if aliased. */
        GuestSigset input;
        memcpy(&input,set,sizeof input);
        for (int i=0;i<4;i++) {
            if (how==1) mask->bits[i]|=input.bits[i];
            else if (how==2) mask->bits[i]&=~input.bits[i];
            else mask->bits[i]=input.bits[i];
        }
        /* SIGKILL (9) and SIGSTOP (17) cannot be blocked. */
        mask->bits[0]&=~(UINT32_C(1)<<8 | UINT32_C(1)<<16);
    }
    if (old) memcpy(old,&previous,sizeof previous);
    return 0;
}
static inline ABI int32_t guest_sigfillset(GuestSigset *set) {
    if (!set) { *runtime_errno()=22; return -1; }
    memset(set,0xff,sizeof(*set));
    return 0;
}
static inline ABI int32_t guest_sigemptyset(GuestSigset *set) {
    if (!set) { *runtime_errno()=22; return -1; }
    memset(set,0,sizeof(*set));
    return 0;
}
#endif
