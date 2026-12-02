/*
 * Desktop link without a USB stack (NanoApps exposes no USB API).
 *
 * PC -> iPod
 *   The desktop writes /Data/Checker/inbox.bin while the iPod disk is mounted,
 *   then ejects it. The app finds the file, processes its frames and deletes it.
 *
 * iPod -> PC
 *   Results are written to the OS trace ring with hb_trace_log(). The desktop
 *   reads the ring over SCSI while the iPod stays ejected. Only public data is
 *   sent this way (signature or rejection status), never keys.
 *
 * Result entries (8-character tag, v1, v2); tok = crc16(request id) in hex:
 *   "CK<tok>D0".."CK<tok>D7"  v1, v2 = 8 signature bytes (status 0 only)
 *   "CK<tok>H<status>"        v1 = crc16(signature) or 0, v2 = 'CKR1'
 * The header is written last. The group is repeated every 2 s until it is
 * acknowledged or expires, so that ring traffic cannot lose it.
 *
 * Battery entry, tag "CKBATT  ":
 *   v1 = percent (bits 0-7) | charging << 8 | level (0..15) << 12 | 'TB' << 16
 *   v2 = millivolts (bits 0-15) | sequence number << 16
 * Published at start, when level or charging state change (at most once per
 * second), and every 10 s. The sequence number lets the reader tell a fresh
 * value from a stale one.
 */
#ifndef CK_USB_H
#define CK_USB_H
#include <stdbool.h>
#include <stdint.h>

#define CK_INBOX_DIR  "/Data/Checker"
#define CK_INBOX_PATH "/Data/Checker/inbox.bin"   /* also accepted: /Data/Checker/inNNNNNN.bin (same frames) */
#define CK_INBOX_MAX  1600                       /* BALANCE frame + SIGN_REQ/RESULT frame */

/* Reads and deletes the inbox file (at most once every 1.5 s). Returns the bytes read, 0 if none. */
int  ck_usb_inbox_read(uint8_t *buf, int max, uint32_t now_ms);
/* status: 0 = signed (sig[64] required), 1 = rejected, 2 = cancelled. */
void ck_usb_publish(const char *id, uint8_t status, const uint8_t *sig, uint32_t now_ms);
/* Repeats pending results; call every frame. */
void ck_usb_tick(uint32_t now_ms);
/* The desktop confirmed receipt (RESULT frame): stop repeating. */
void ck_usb_ack(const char *id);
/* Publishes the battery state in the trace ring; call every frame (it throttles itself). */
void ck_usb_battery_tick(uint32_t now_ms);
bool ck_usb_cable(void);          /* true while the battery reports charging; used as the cable-connected signal */
#endif
