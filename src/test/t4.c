#define _DEFAULT_SOURCE
/* Host test for ck_sync.c: sync sessions sent by the desktop (SYNC frame). Usage: t4 <fs-dir> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdbool.h>
#include "hb_sdk.h"
#include "../checker/ck_sync.h"
#include "../checker/ck_link.h"

static const char *ROOT; static int fail_write;
static void path_of(const char *p, char *o) { snprintf(o, 512, "%s%s", ROOT, p); }
uint32_t hb_fs_size(const char *p) { char f[512]; path_of(p, f); FILE *h = fopen(f, "rb"); if (!h) return 0; fseek(h, 0, SEEK_END); long n = ftell(h); fclose(h); return (uint32_t)n; }
uint32_t hb_fs_read(const char *p, void *b, uint32_t m) { char f[512]; path_of(p, f); FILE *h = fopen(f, "rb"); if (!h) return 0; uint32_t n = (uint32_t)fread(b, 1, m, h); fclose(h); return n; }
bool hb_fs_write(const char *p, const void *d, uint32_t n) { if (fail_write) return false; char f[512]; path_of(p, f); FILE *h = fopen(f, "wb"); if (!h) return false; fwrite(d, 1, n, h); fclose(h); return true; }

static void le(uint8_t *o, uint32_t v) { o[0] = (uint8_t)v; o[1] = (uint8_t)(v >> 8); o[2] = (uint8_t)(v >> 16); o[3] = (uint8_t)(v >> 24); }
static int apply(uint32_t st, uint32_t en, int closed) { uint8_t p[9]; le(p, st); le(p + 4, en); p[8] = (uint8_t)closed; return ck_sync_apply(p, 9); }

/* the frame goes through ck_link (CRC, type 0x11) to ck_sync_apply */
static int got;
static void on_frame(uint8_t t, const uint8_t *p, uint16_t n) { if (t == CK_T_SYNC) got += ck_sync_apply(p, n); }

int main(int argc, char **argv) { (void)argc;
  ROOT = argv[1]; char cmd[600]; snprintf(cmd, sizeof cmd, "rm -rf %s && mkdir -p %s/Data/Checker", ROOT, ROOT); if (system(cmd)) return 9;
  const uint32_t D = 1796000000u;                       /* an arbitrary instant (computer local time, seconds since 1970) */

  ck_sync_load(); assert(ck_sync_count() == 0 && ck_sync_get(0) == NULL);

  /* first contact: open session (end = start), then the same session is updated */
  assert(apply(D, D + 3, 0) == 1 && ck_sync_count() == 1);
  assert(ck_sync_get(0)->start == D && ck_sync_get(0)->end == D + 3 && !ck_sync_get(0)->closed);
  assert(apply(D, D + 60, 0) == 1 && ck_sync_count() == 1 && ck_sync_get(0)->end == D + 60);
  assert(apply(D, D + 30, 0) == 0 && ck_sync_get(0)->end == D + 60);              /* older end time: ignored */
  assert(apply(D, D + 60, 0) == 0);                                              /* identical: nothing written */
  assert(apply(D, D + 61, 1) == 1 && ck_sync_get(0)->closed && ck_sync_get(0)->end == D + 61);   /* cable unplugged */
  assert(apply(D, D + 99, 0) == 1 && ck_sync_get(0)->closed);                    /* a closed session does not reopen */

  /* newest first even when received out of order; at most 5 entries */
  assert(apply(D + 1000, D + 1100, 1) == 1); assert(apply(D - 1000, D - 900, 1) == 1);
  assert(ck_sync_count() == 3 && ck_sync_get(0)->start == D + 1000 && ck_sync_get(1)->start == D && ck_sync_get(2)->start == D - 1000);
  assert(apply(D + 2000, D + 2100, 1) == 1); assert(apply(D + 3000, D + 3100, 0) == 1);
  assert(ck_sync_count() == 5 && ck_sync_get(0)->start == D + 3000 && ck_sync_get(4)->start == D - 1000);
  assert(apply(D + 4000, D + 4010, 0) == 1 && ck_sync_count() == 5 && ck_sync_get(0)->start == D + 4000 && ck_sync_get(4)->start == D);   /* the oldest entry is dropped */
  assert(apply(D - 5000, D - 4000, 1) == 0 && ck_sync_count() == 5);            /* older than all stored entries: ignored */
  assert(ck_sync_get(5) == NULL && ck_sync_get(-1) == NULL);

  /* rejected: short payload, start 0, end before start */
  uint8_t sh[8] = { 0 }; assert(ck_sync_apply(sh, 8) == 0); assert(apply(0, 5, 0) == 0); assert(apply(D + 9000, D + 8000, 0) == 0);
  assert(ck_sync_count() == 5);

  /* persistence: the same list after a reload; 5 * 9 + 1 bytes */
  assert(hb_fs_size(CK_SYNC_PATH) == 1 + 5 * 9);
  ck_sync_load(); assert(ck_sync_count() == 5 && ck_sync_get(0)->start == D + 4000 && ck_sync_get(0)->end == D + 4010 && !ck_sync_get(0)->closed);
  assert(ck_sync_get(1)->start == D + 3000 && ck_sync_get(2)->start == D + 2000 && ck_sync_get(2)->closed);

  /* corrupt or foreign file: empty list, no crash */
  { char f[600]; snprintf(f, sizeof f, "%s%s", ROOT, CK_SYNC_PATH); FILE *h = fopen(f, "wb"); fwrite("xx", 1, 2, h); fclose(h); }
  ck_sync_load(); assert(ck_sync_count() == 0);
  { uint8_t b[46]; memset(b, 0, sizeof b); b[0] = 0xC5; le(b + 1, 100); le(b + 5, 50); { char f[600]; snprintf(f, sizeof f, "%s%s", ROOT, CK_SYNC_PATH); FILE *h = fopen(f, "wb"); fwrite(b, 1, 46, h); fclose(h); } }
  ck_sync_load(); assert(ck_sync_count() == 0);                                  /* end before start: discarded */

  /* failed write: the list in RAM stays valid */
  fail_write = 1; assert(apply(D + 10, D + 20, 0) == 1 && ck_sync_count() == 1); fail_write = 0;

  /* real frame: encode -> push -> on_frame; a bad CRC is dropped */
  { uint8_t pl[9], fr[32]; le(pl, D + 50); le(pl + 4, D + 80); pl[8] = 1;
    int n = ck_link_encode(CK_T_SYNC, pl, 9, fr, sizeof fr); assert(n == 16);
    ck_link_t l; ck_link_init(&l, on_frame); fr[7] ^= 1; ck_link_push(&l, fr, n); assert(got == 0); fr[7] ^= 1;
    ck_link_push(&l, fr, n); assert(got == 1 && ck_sync_count() == 2 && ck_sync_get(0)->start == D + 50 && ck_sync_get(0)->closed); }

  printf("SYNC C OK\n");
  return 0;
}
