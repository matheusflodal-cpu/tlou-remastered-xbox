/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Link only the desktop service functions under test. */
#include "../../gow3_pc/src/runtime_services.c"
#include "inet-test.inc"
int main(void) {
    inet_test((InetApi){net_pton,posix_inet_pton,net_ntop,net_errno_loc,
        net_htons,net_ntohs,net_htonl,net_ntohl,net_htonll,net_htonll});
    return 0;
}
