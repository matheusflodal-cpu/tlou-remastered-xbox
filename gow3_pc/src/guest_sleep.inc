/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared guest sleep ABI. The host adapter returns zero or a host errno. */
static ABI int32_t kernel_usleep(uint32_t usec) {
    int e=sleep_ns((uint64_t)usec*1000);
    return e ? ERR(runtime_guest_errno(e)) : 0;
}
static ABI int32_t posix_usleep(uint32_t usec) {
    int e=sleep_ns((uint64_t)usec*1000);
    return e ? fail_posix(e) : 0;
}
static ABI int32_t posix_nanosleep(const GuestTimespec *rq,GuestTimespec *rem) {
    uint64_t duration;
    if (!guest_duration_ns(rq,&duration)) return fail_posix(EINVAL);
    int e=sleep_ns(duration);
    if (e) return fail_posix(e);
    if (rem) { rem->sec=0; rem->nsec=0; }
    return 0;
}
