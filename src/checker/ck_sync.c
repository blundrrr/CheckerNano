#include "ck_sync.h"
#include "hb_sdk.h"

#define MAGIC     0xC5
#define ENTRY     9                               /* start u32, end u32, closed u8 */
#define FILE_SIZE (1 + CK_SYNC_N * ENTRY)

static ck_sync_t s_e[CK_SYNC_N];                  /* newest first (by start) */
static int       s_n;

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void save(void)
{
    uint8_t b[FILE_SIZE];
    b[0] = MAGIC;
    for (int i = 0; i < CK_SYNC_N; i++) {
        uint8_t *o = b + 1 + i * ENTRY;
        put32(o,     i < s_n ? s_e[i].start : 0u);
        put32(o + 4, i < s_n ? s_e[i].end   : 0u);
        o[8] = i < s_n ? s_e[i].closed : 0;
    }
    (void)hb_fs_write(CK_SYNC_PATH, b, FILE_SIZE);
}

void ck_sync_load(void)
{
    uint8_t b[FILE_SIZE];
    s_n = 0;
    if (hb_fs_size(CK_SYNC_PATH) != FILE_SIZE || hb_fs_read(CK_SYNC_PATH, b, FILE_SIZE) != FILE_SIZE || b[0] != MAGIC) return;
    for (int i = 0; i < CK_SYNC_N; i++) {
        const uint8_t *o = b + 1 + i * ENTRY;
        uint32_t st = le32(o), en = le32(o + 4);
        if (!st || en < st) break;                 /* first empty / corrupt slot ends the list */
        s_e[s_n].start = st; s_e[s_n].end = en; s_e[s_n].closed = o[8] & 1;
        s_n++;
    }
}

int ck_sync_apply(const uint8_t *p, uint16_t n)
{
    if (n < ENTRY) return 0;
    uint32_t st = le32(p), en = le32(p + 4);
    uint8_t  cl = p[8] & 1;
    if (!st || en < st) return 0;

    for (int i = 0; i < s_n; i++) {                /* same session again: only move the end / close it */
        if (s_e[i].start != st) continue;
        int changed = 0;
        if (en > s_e[i].end)         { s_e[i].end = en; changed = 1; }
        if (cl && !s_e[i].closed)    { s_e[i].closed = 1; changed = 1; }
        if (changed) save();
        return changed;
    }

    int pos = 0;                                   /* new session: keep the list newest-first */
    while (pos < s_n && s_e[pos].start > st) pos++;
    if (pos >= CK_SYNC_N) return 0;                /* older than every stored session */
    int last = s_n < CK_SYNC_N ? s_n : CK_SYNC_N - 1;
    for (int i = last; i > pos; i--) s_e[i] = s_e[i - 1];
    s_e[pos].start = st; s_e[pos].end = en; s_e[pos].closed = cl;
    if (s_n < CK_SYNC_N) s_n++;
    save();
    return 1;
}

int ck_sync_count(void) { return s_n; }

const ck_sync_t *ck_sync_get(int i) { return (i >= 0 && i < s_n) ? &s_e[i] : (const ck_sync_t *)0; }
