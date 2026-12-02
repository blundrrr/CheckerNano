/*
 * Framing for the iPod <-> desktop link (see desktop/PROTOCOL.md).
 *
 *   C4 4B | type | length (u16 LE) | payload | CRC-16/CCITT-FALSE (u16 LE)
 *
 * The CRC covers type, length and payload. The parser is transport-agnostic and
 * does not depend on libc: pass received bytes to ck_link_push().
 */
#ifndef CK_LINK_H
#define CK_LINK_H
#include <stdint.h>
#include <stddef.h>

#define CK_LINK_MAX   1400
#define CK_PROTO      1
enum {
    CK_T_HELLO = 0x01, CK_T_HELLO_ACK = 0x02, CK_T_BALANCE = 0x10, CK_T_SYNC = 0x11,
    CK_T_SIGN_REQ = 0x20, CK_T_SIGN_RES = 0x21, CK_T_RESULT = 0x22,
    CK_T_PING = 0x30, CK_T_PONG = 0x31
};

typedef void (*ck_link_cb)(uint8_t type, const uint8_t *payload, uint16_t n);
typedef struct { uint8_t buf[CK_LINK_MAX + 7]; uint16_t n; ck_link_cb cb; } ck_link_t;

uint16_t ck_crc16(const uint8_t *d, size_t n);
void     ck_link_init(ck_link_t *l, ck_link_cb cb);
void     ck_link_push(ck_link_t *l, const uint8_t *d, int n);
/* returns the frame length, or 0 if it does not fit in cap */
int      ck_link_encode(uint8_t type, const uint8_t *payload, uint16_t n, uint8_t *out, size_t cap);
#endif
