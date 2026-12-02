#include "ck_link.h"

uint16_t ck_crc16(const uint8_t *d, size_t n)
{
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*d++) << 8;
        for (int i = 0; i < 8; i++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

void ck_link_init(ck_link_t *l, ck_link_cb cb) { l->n = 0; l->cb = cb; }

static void shift(ck_link_t *l, uint16_t k)
{
    if (k >= l->n) { l->n = 0; return; }
    for (uint16_t i = 0; i + k < l->n; i++) l->buf[i] = l->buf[i + k];
    l->n = (uint16_t)(l->n - k);
}

static void parse(ck_link_t *l)
{
    for (;;) {
        uint16_t i = 0;
        while ((uint16_t)(i + 1) < l->n && !(l->buf[i] == 0xC4 && l->buf[i + 1] == 0x4B)) i++;
        if ((uint16_t)(i + 1) >= l->n) {                       /* no magic found: keep a trailing 0xC4 */
            if (l->n && l->buf[l->n - 1] == 0xC4) { l->buf[0] = 0xC4; l->n = 1; } else l->n = 0;
            return;
        }
        if (i) shift(l, i);
        if (l->n < 5) return;
        uint16_t len = (uint16_t)(l->buf[3] | (l->buf[4] << 8));
        if (len > CK_LINK_MAX) { shift(l, 2); continue; }
        uint16_t total = (uint16_t)(len + 7);
        if (l->n < total) return;
        uint16_t crc = (uint16_t)(l->buf[5 + len] | (l->buf[6 + len] << 8));
        if (ck_crc16(l->buf + 2, (size_t)3 + len) == crc) {
            uint8_t type = l->buf[2];
            if (l->cb) l->cb(type, l->buf + 5, len);
            shift(l, total);
        } else {
            shift(l, 2);                                        /* bad CRC: skip this magic and resynchronise */
        }
    }
}

void ck_link_push(ck_link_t *l, const uint8_t *d, int n)
{
    for (int i = 0; i < n; i++) {
        if (l->n >= sizeof l->buf) l->n = 0;                    /* buffer full: discard and start over */
        l->buf[l->n++] = d[i];
    }
    parse(l);
}

int ck_link_encode(uint8_t type, const uint8_t *p, uint16_t n, uint8_t *out, size_t cap)
{
    if ((size_t)n + 7 > cap) return 0;
    out[0] = 0xC4; out[1] = 0x4B; out[2] = type; out[3] = (uint8_t)n; out[4] = (uint8_t)(n >> 8);
    for (uint16_t i = 0; i < n; i++) out[5 + i] = p[i];
    uint16_t c = ck_crc16(out + 2, (size_t)3 + n);
    out[5 + n] = (uint8_t)c; out[6 + n] = (uint8_t)(c >> 8);
    return n + 7;
}
