#include "ck_usb.h"
#include "ck_link.h"
#include "hb_sdk.h"

#define SLOTS      3
#define REPEAT_MS  2000u
#define EXPIRE_MS  140000u
#define POLL_MS    1500u
#define PUB_MAGIC  0x31524B43u                    /* 'CKR1' little endian */

typedef struct {
    char     id[41];
    uint8_t  used, status;
    uint8_t  sig[64];
    uint16_t tok;
    uint32_t born, last;
} pub_t;

static pub_t    s_pub[SLOTS];
static int      s_pub_next;
static uint32_t s_poll_ms;
static uint16_t s_stuck_crc;                      /* CRC of an inbox that could not be deleted, so it is not processed twice */
static int      s_stuck;
static uint32_t s_log_v1, s_log_v2, s_log_ms;

#define BATT_MS     10000u                        /* heartbeat */
#define BATT_MIN_MS 1000u                         /* at most 1 publish per second even if the level flickers */
#define BATT_MAGIC  0x4254u                       /* 'T','B' little endian */
static uint32_t s_batt_ms, s_batt_key;
static uint16_t s_batt_beat;

static uint16_t id_token(const char *id)
{
    uint8_t b[41]; int n = 0;
    while (id[n] && n < 40) { b[n] = (uint8_t)id[n]; n++; }
    return ck_crc16(b, (size_t)n);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void mk_tag(char t[9], uint16_t tok, char kind, char last)
{
    static const char H[] = "0123456789abcdef";
    t[0] = 'C'; t[1] = 'K';
    t[2] = H[(tok >> 12) & 15]; t[3] = H[(tok >> 8) & 15]; t[4] = H[(tok >> 4) & 15]; t[5] = H[tok & 15];
    t[6] = kind; t[7] = last; t[8] = 0;
}

static void emit(const pub_t *p)
{
    char t[9];
    if (p->status == 0)
        for (int i = 0; i < 8; i++) {
            mk_tag(t, p->tok, 'D', (char)('0' + i));
            hb_trace_log(t, le32(p->sig + 8 * i), le32(p->sig + 8 * i + 4));
        }
    mk_tag(t, p->tok, 'H', (char)('0' + (p->status > 9 ? 9 : p->status)));    /* header last = commit */
    hb_trace_log(t, p->status == 0 ? ck_crc16(p->sig, 64) : 0u, PUB_MAGIC);
}

void ck_usb_publish(const char *id, uint8_t status, const uint8_t *sig, uint32_t now_ms)
{
    int k = -1;
    for (int i = 0; i < SLOTS; i++) if (!s_pub[i].used) { k = i; break; }
    if (k < 0) { k = s_pub_next; s_pub_next = (s_pub_next + 1) % SLOTS; }
    pub_t *p = &s_pub[k];
    int n = 0; while (id[n] && n < 40) { p->id[n] = id[n]; n++; }
    p->id[n] = 0;
    p->used = 1; p->status = status; p->tok = id_token(id);
    for (int i = 0; i < 64; i++) p->sig[i] = (status == 0 && sig) ? sig[i] : 0;
    if (status == 0 && !sig) p->status = 1;
    p->born = p->last = now_ms;
    emit(p);
}

void ck_usb_tick(uint32_t now_ms)
{
    for (int i = 0; i < SLOTS; i++) {
        pub_t *p = &s_pub[i];
        if (!p->used) continue;
        if (now_ms - p->born > EXPIRE_MS) { p->used = 0; continue; }
        if (now_ms - p->last >= REPEAT_MS) { p->last = now_ms; emit(p); }
    }
}

void ck_usb_ack(const char *id)
{
    for (int i = 0; i < SLOTS; i++) {
        if (!s_pub[i].used) continue;
        int same = 1;
        for (int j = 0; j < 41; j++) { if (s_pub[i].id[j] != id[j]) { same = 0; break; } if (!id[j]) break; }
        if (same) s_pub[i].used = 0;
    }
}

/* level 0..15 (OS scale, hb_battery_level_0_to_15) -> percent, rounded */
static uint32_t batt_pct(uint32_t lvl) { return (lvl * 100u + 7u) / 15u; }

bool ck_usb_cable(void) { return hb_battery_is_charging(); }

void ck_usb_battery_tick(uint32_t now_ms)
{
    uint32_t lvl = hb_battery_level_0_to_15();
    if (lvl > 15u) lvl = 15u;
    uint32_t chg = hb_battery_is_charging() ? 1u : 0u;
    uint32_t key = lvl | (chg << 8);              /* cheap reads only: the voltage is read when publishing */
    if (s_batt_ms) {
        uint32_t dt = now_ms - s_batt_ms;
        if (dt < BATT_MIN_MS || (dt < BATT_MS && key == s_batt_key)) return;
    }
    uint32_t mv = hb_battery_voltage_mv();
    if (mv > 0xFFFFu) mv = 0xFFFFu;
    s_batt_beat++;
    hb_trace_log("CKBATT  ", batt_pct(lvl) | (chg << 8) | (lvl << 12) | ((uint32_t)BATT_MAGIC << 16),
                 mv | ((uint32_t)s_batt_beat << 16));
    s_batt_ms = now_ms ? now_ms : 1; s_batt_key = key;
}

/* Case-insensitive match for "inbox.bin" and the desktop's unique "inNNNNNN.bin" (8.3 names). */
static bool is_in_name(const char *n)
{
    int len = 0; while (n[len] && len < 64) len++;
    if (len < 7 || len > 12) return false;
    if ((n[0] | 32) != 'i' || (n[1] | 32) != 'n') return false;
    const char *e = n + len - 4;
    return e[0] == '.' && (e[1] | 32) == 'b' && (e[2] | 32) == 'i' && (e[3] | 32) == 'n';
}

/* Looks at the directory first (a freshly written file name is never in a stale cache), then at the
 * fixed path. Fills path with what it found, returns its size (0 = nothing). */
static uint32_t find_inbox(char *path, uint32_t *cnt, bool *open, bool *via_dir)
{
    hb_dir_t d; char nm[64]; bool isd = false; uint32_t sz = 0, guard = 0;
    path[0] = 0; *cnt = 0; *via_dir = false;
    *open = hb_fs_dir_open(&d, CK_INBOX_DIR, false);
    if (*open) {
        while (guard++ < 300 && hb_fs_dir_next(&d, nm, sizeof nm, &isd)) {
            if (*cnt < 99) (*cnt)++;
            if (sz || isd || !is_in_name(nm)) continue;
            char p[96]; int k = 0, j = 0;
            if (nm[0] != '/') { const char *b = CK_INBOX_DIR "/"; while (b[k]) { p[k] = b[k]; k++; } }
            while (nm[j] && k < 94) p[k++] = nm[j++];
            p[k] = 0;
            uint32_t s = hb_fs_size(p);
            if (s) { sz = s; for (int i = 0; i < 96; i++) { path[i] = p[i]; if (!p[i]) break; } *via_dir = true; }
        }
        hb_fs_dir_close(&d);
    }
    if (!sz) {
        sz = hb_fs_size(CK_INBOX_PATH);
        if (sz) { const char *b = CK_INBOX_PATH; for (int i = 0; i < 96; i++) { path[i] = b[i]; if (!b[i]) break; } }
    }
    return sz;
}

int ck_usb_inbox_read(uint8_t *buf, int max, uint32_t now_ms)
{
    if (s_poll_ms && now_ms - s_poll_ms < POLL_MS) return 0;
    s_poll_ms = now_ms ? now_ms : 1;
    char path[96]; uint32_t cnt = 0; bool open = false, via_dir = false;
    uint32_t sz = find_inbox(path, &cnt, &open, &via_dir);   /* 0 while the disk is held by the computer */
    /* Trace the inbox state when it changes, plus a heartbeat every 10 s.
     * This shows that the app is running and what it can see on disk. */
    uint32_t v1 = sz | (sz ? 0x80000000u : 0u);
    uint32_t v2 = cnt | (open ? 0x100u : 0u) | (via_dir ? 0x200u : 0u);
    if (!s_log_ms || v1 != s_log_v1 || v2 != s_log_v2 || now_ms - s_log_ms >= 10000u) {
        hb_trace_log("CKPOLL  ", v1, v2);
        s_log_v1 = v1; s_log_v2 = v2; s_log_ms = now_ms ? now_ms : 1;
    }
    if (sz == 0 || sz > (uint32_t)max) {
        if (sz > (uint32_t)max) hb_fs_remove(path);              /* larger than any valid inbox: discard */
        return 0;
    }
    uint32_t n = hb_fs_read(path, buf, (uint32_t)max);
    if (n != sz) return 0;                          /* half written / unreadable: try again later */
    uint16_t c = ck_crc16(buf, n);
    bool removed = hb_fs_remove(path);
    /* the desktop writes the same frames under two names: remove the other copy */
    if (via_dir && hb_fs_exists(CK_INBOX_PATH)) removed = hb_fs_remove(CK_INBOX_PATH) && removed;
    if (!removed) {
        if (s_stuck && s_stuck_crc == c) return 0;
        s_stuck = 1; s_stuck_crc = c;
    } else s_stuck = 0;
    return (int)n;
}
