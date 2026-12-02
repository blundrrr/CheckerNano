/*
 * History of desktop sync sessions (frame SYNC, 0x11; see desktop/PROTOCOL.md).
 *
 * A session spans from the moment the desktop app detects the iPod until it is
 * unplugged. Only the desktop knows these instants, so it sends them and the
 * device keeps the CK_SYNC_N most recent ones in /Data/Checker/sync.dat
 * (no secrets).
 *
 * Times are seconds since 1970 in the computer's LOCAL time, the same base the
 * app uses for the iPod clock.
 *
 * Payload: start (u32 LE), end (u32 LE), flags (u8, bit 0 = session closed).
 * While a session is open the desktop re-sends it with a later end time; entries
 * are matched by start time and updated in place.
 */
#ifndef CK_SYNC_H
#define CK_SYNC_H
#include <stdint.h>

#define CK_SYNC_PATH "/Data/Checker/sync.dat"
#define CK_SYNC_N    5

typedef struct { uint32_t start, end; uint8_t closed; } ck_sync_t;

void             ck_sync_load(void);
/* Applies a SYNC frame payload. Returns 1 if the stored list changed. */
int              ck_sync_apply(const uint8_t *p, uint16_t n);
int              ck_sync_count(void);
/* i = 0 is the newest session; NULL if out of range. */
const ck_sync_t *ck_sync_get(int i);
#endif
