/* Flight recorder (UWP): the last exceptions the runtime saw, in a small mapped file that outlives the
 * process. A fast fail or a fault on an unusable stack ends an app without any handler running; the
 * next start prints what came before it. */
#pragma once
#include <windows.h>
#include <stdint.h>
enum { RING_ENTERED, RING_COMMIT, RING_GPU, RING_OTHER, RING_NOTE };
typedef struct { uint64_t tick, rip, rsp, address, limit, base; uint32_t thread, code; uint8_t access, state; uint16_t below; char note[20]; } RingEntry;
void fault_ring_open(void); /* prints the previous run's entries, then starts over */
RingEntry *fault_ring_enter(const EXCEPTION_POINTERS *info);
void fault_ring_note(const char *what, uint64_t value);
