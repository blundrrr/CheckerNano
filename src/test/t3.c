#define _DEFAULT_SOURCE
/* Host test for ck_usb.c: inbox and trace ring publishing. Usage: t3 <fs-dir> <ring-out> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <dirent.h>
#include <stdbool.h>
#include "hb_sdk.h"
#include "../checker/ck_usb.h"
#include "../checker/ck_link.h"

static const char *ROOT; static int fail_remove;
static void path_of(const char *p, char *o) { snprintf(o, 512, "%s%s", ROOT, p); }
uint32_t hb_fs_size(const char *p) { char f[512]; path_of(p, f); FILE *h = fopen(f, "rb"); if (!h) return 0; fseek(h, 0, SEEK_END); long n = ftell(h); fclose(h); return (uint32_t)n; }
uint32_t hb_fs_read(const char *p, void *b, uint32_t m) { char f[512]; path_of(p, f); FILE *h = fopen(f, "rb"); if (!h) return 0; uint32_t n = (uint32_t)fread(b, 1, m, h); fclose(h); return n; }
bool hb_fs_exists(const char *p) { return hb_fs_size(p) > 0; }
bool hb_fs_dir_open(hb_dir_t *i, const char *p, bool r) { (void)r; char f[512]; path_of(p, f); DIR *d = opendir(f); if (!d) return false; memcpy(i->opaque, &d, sizeof d); return true; }
bool hb_fs_dir_next(hb_dir_t *i, char *o, int n, bool *d) { DIR *h; memcpy(&h, i->opaque, sizeof h); struct dirent *e;
  while ((e = readdir(h))) { if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue; snprintf(o, (size_t)n, "%s", e->d_name); *d = e->d_type == DT_DIR; return true; } return false; }
void hb_fs_dir_close(hb_dir_t *i) { DIR *h; memcpy(&h, i->opaque, sizeof h); closedir(h); }
bool hb_fs_remove(const char *p) { if (fail_remove) return false; char f[512]; path_of(p, f); remove(f); return true; }

/* == stand-in for sdk/hb_battery.c (values set by the test) == */
static uint32_t B_LVL = 15, B_MV = 4150; static bool B_CHG;
uint32_t hb_battery_voltage_mv(void) { return B_MV; }
uint32_t hb_battery_level_0_to_15(void) { return B_LVL; }
bool hb_battery_is_charging(void) { return B_CHG; }

/* == stand-in for sdk/hb_trace.c == */
static struct { uint32_t magic, idx, count, seq; struct { char tag[8]; uint32_t v1, v2; } e[256]; } R = { 0x48425452u, 0, 0, 1 };
void hb_trace_log(const char *tag, uint32_t v1, uint32_t v2) {
  uint32_t i = R.idx; int k = 0; while (k < 8 && tag[k]) { R.e[i].tag[k] = tag[k]; k++; } while (k < 8) R.e[i].tag[k++] = ' ';
  R.e[i].v1 = v1; R.e[i].v2 = v2; R.idx = (i + 1) % 256; R.count++;
}
static void dump(const char *f) { FILE *h = fopen(f, "wb"); fwrite(&R, sizeof R, 1, h); fclose(h); }
static void noise(int n) { for (int i = 0; i < n; i++) hb_trace_log("XSHOW   ", 0x1000 + i, i); }

int main(int argc, char **argv) { (void)argc;
  ROOT = argv[1]; char dir[600], f[600];
  snprintf(dir, sizeof dir, "mkdir -p %s/Data/Checker", ROOT); if (system(dir)) return 9;
  snprintf(f, sizeof f, "%s%s", ROOT, CK_INBOX_PATH);

  /* inbox: read once, deleted, polled at most every 1.5 s */
  uint8_t in[CK_INBOX_MAX + 8], out[CK_INBOX_MAX]; for (int i = 0; i < 1500; i++) in[i] = (uint8_t)(i * 7);
  FILE *h = fopen(f, "wb"); fwrite(in, 1, 1500, h); fclose(h);
  assert(ck_usb_inbox_read(out, sizeof out, 1000) == 1500 && !memcmp(in, out, 1500));
  assert(hb_fs_size(CK_INBOX_PATH) == 0);
  h = fopen(f, "wb"); fwrite(in, 1, 10, h); fclose(h);
  assert(ck_usb_inbox_read(out, sizeof out, 1200) == 0);            /* too soon */
  assert(ck_usb_inbox_read(out, sizeof out, 2600) == 10);
  /* a failing remove must not cause the same file to run again */
  fail_remove = 1; h = fopen(f, "wb"); fwrite(in, 1, 20, h); fclose(h);
  assert(ck_usb_inbox_read(out, sizeof out, 5000) == 20);
  assert(ck_usb_inbox_read(out, sizeof out, 7000) == 0);
  fail_remove = 0; remove(f);
  h = fopen(f, "wb"); fwrite(in, 1, CK_INBOX_MAX + 1, h); fclose(h);  /* oversized: discarded */
  assert(ck_usb_inbox_read(out, sizeof out, 9000) == 0 && hb_fs_size(CK_INBOX_PATH) == 0);

  /* unique desktop file name (any case, 8.3) plus an inbox.bin copy: read once, both deleted */
  { char g[700]; snprintf(g, sizeof g, "%s/Data/Checker/in123456.bin", ROOT);
    h = fopen(g, "wb"); fwrite(in, 1, 30, h); fclose(h); h = fopen(f, "wb"); fwrite(in, 1, 30, h); fclose(h);
    assert(ck_usb_inbox_read(out, sizeof out, 20000) == 30 && !memcmp(in, out, 30));
    assert(hb_fs_size(CK_INBOX_PATH) == 0 && hb_fs_size("/Data/Checker/in123456.bin") == 0);
    assert(ck_usb_inbox_read(out, sizeof out, 21600) == 0);           /* no double execution */
    snprintf(g, sizeof g, "%s/Data/Checker/IN000002.BIN", ROOT);
    h = fopen(g, "wb"); fwrite(in, 1, 12, h); fclose(h);
    assert(ck_usb_inbox_read(out, sizeof out, 23200) == 12);
    snprintf(g, sizeof g, "%s/Data/Checker/wallet.dat", ROOT); h = fopen(g, "wb"); fwrite(in, 1, 5, h); fclose(h);
    assert(ck_usb_inbox_read(out, sizeof out, 24800) == 0 && hb_fs_size("/Data/Checker/wallet.dat") == 5);   /* other files are left alone */
    /* trace: while the state is unchanged only a 10 s heartbeat, not one entry per poll */
    uint32_t c1 = R.count; for (uint32_t t = 26400; t < 33000; t += 1600) ck_usb_inbox_read(out, sizeof out, t);
    assert(R.count == c1);
    ck_usb_inbox_read(out, sizeof out, 36000); assert(R.count == c1 + 1);
    snprintf(g, sizeof g, "%s/Data/Checker/wallet.dat", ROOT); remove(g); }

  /* results: known signature, noise in between, ring wrap-around */
  uint8_t sig[64]; for (int i = 0; i < 64; i++) sig[i] = (uint8_t)(0xA0 + i);
  noise(30);
  ck_usb_publish("abc123", 0, sig, 10000);
  ck_usb_publish("rej-1", 1, NULL, 10001);
  ck_usb_publish("rej-2", 2, NULL, 10002);
  noise(5);
  uint32_t c0 = R.count;
  ck_usb_tick(10500); assert(R.count == c0);                         /* not due for repetition yet */
  ck_usb_tick(12100); assert(R.count == c0 + 9 + 1 + 1);            /* repeats all three groups */
  ck_usb_ack("rej-1"); c0 = R.count; ck_usb_tick(14200); assert(R.count == c0 + 9 + 1);
  noise(300);                                                       /* the ring wraps and the signature is overwritten... */
  ck_usb_tick(16300);                                               /* ...and is published again */
  /* battery: immediate first entry, 1 s throttle, 10 s heartbeat, quick update on change, increasing sequence number */
  { uint32_t b0 = R.count; B_LVL = 12; B_MV = 3950; B_CHG = false;
    ck_usb_battery_tick(50000); assert(R.count == b0 + 1);
    uint32_t i = (R.idx + 255) % 256; assert(!memcmp(R.e[i].tag, "CKBATT  ", 8));
    assert((R.e[i].v1 >> 16) == 0x4254 && (R.e[i].v1 & 0xFF) == 80 && !((R.e[i].v1 >> 8) & 1) && ((R.e[i].v1 >> 12) & 15) == 12);
    assert((R.e[i].v2 & 0xFFFF) == 3950); uint32_t beat0 = R.e[i].v2 >> 16;
    ck_usb_battery_tick(50500); ck_usb_battery_tick(55000); assert(R.count == b0 + 1);          /* nothing new: no entry */
    B_CHG = true; ck_usb_battery_tick(50600); assert(R.count == b0 + 1);                         /* changed, but less than 1 s since the last entry */
    ck_usb_battery_tick(51100); assert(R.count == b0 + 2);                                       /* changed (charging) */
    i = (R.idx + 255) % 256; assert(((R.e[i].v1 >> 8) & 1) && (R.e[i].v2 >> 16) == ((beat0 + 1) & 0xFFFF));
    ck_usb_battery_tick(60000); assert(R.count == b0 + 2); ck_usb_battery_tick(61200); assert(R.count == b0 + 3);   /* heartbeat after 10 s */
    B_LVL = 0; B_CHG = false; ck_usb_battery_tick(62500); i = (R.idx + 255) % 256; assert((R.e[i].v1 & 0xFF) == 0);
    B_LVL = 15; B_MV = 70000; ck_usb_battery_tick(63700); i = (R.idx + 255) % 256; assert((R.e[i].v1 & 0xFF) == 100 && (R.e[i].v2 & 0xFFFF) == 0xFFFF);   /* 100%, millivolts saturated */
    B_LVL = 12; B_MV = 3950; B_CHG = true; ck_usb_battery_tick(65000);                           /* final state: 80%, charging */
    i = (R.idx + 255) % 256; assert((R.e[i].v1 & 0xFF) == 80 && ((R.e[i].v1 >> 8) & 1)); }
  dump(argv[2]);
  ck_usb_tick(10000 + 140001); c0 = R.count; ck_usb_tick(10000 + 140002 + 2000); assert(R.count == c0);   /* expired */
  printf("C OK\n");
  return 0;
}
