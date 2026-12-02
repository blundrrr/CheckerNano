/*
 * Checker Nano - Solana hardware wallet for the iPod nano 7th generation.
 * Runs as a NanoApps homebrew app (LVGL, 240x432 portrait).
 *
 * Wallet
 *   - BIP39 12-word recovery phrase generated from user-collected entropy.
 *   - SLIP-0010 ed25519 derivation at m/44'/501'/0'/0'.
 *   - Only the 16 bytes of BIP39 entropy are stored, encrypted with
 *     ChaCha20-Poly1305 under a PIN-derived key (PBKDF2-HMAC-SHA512).
 *
 * Desktop companion
 *   The iPod has no network access. A desktop application supplies the balance
 *   and transactions to sign, and broadcasts the signed result. It is treated as
 *   untrusted: every transaction is parsed and confirmed on the device.
 *   See ck_usb.h for the transport and ck_tx.h for the validation rules.
 *
 * Main flows
 *   First run: ONBOARD (3 pages, shown once) -> WELCOME or PIN
 *   Create:  WELCOME -> ENTROPY -> INTRO -> WORD 1..12 -> REVIEW (all words)
 *            -> VERIFY 1..3 -> PIN -> CONFIRM PIN -> CREATING -> WALLET
 *   Use:     PIN -> CREATING (unlock) -> WALLET <-> DEPOSIT (QR code)
 *   Sign:    SIGN (review) -> PIN -> CREATING (signing) -> SIGNWAIT -> SIGNDONE
 *
 * PIN attempts are rate limited with a persistent, escalating lockout
 * (see the "PIN attempt limiter" section).
 *
 * Every screen except the PIN pad and a few status screens has a contextual
 * action bar anchored at the bottom.
 */

#include "hb_sdk.h"
#include "lvgl/lvgl.h"
#include "src/libs/qrcode/qrcodegen.h"
#include "ck_crypto.h"
#include "ck_link.h"
#include "ck_tx.h"
#include "ck_usb.h"
#include "ck_sync.h"

/* ---------- Screen ---------- */
#define SCR_W      240
#define SCR_H      432

/* ---------- Palette ---------- */
#define C_BG       0x000000
#define C_TEXT     0xFFFFFF
#define C_DIM      0x8C8C8C
#define C_GREEN    0x00C853
#define C_RED      0xFF5A5A
#define C_BLUE     0x4DA3FF   /* sync sessions (desktop) */

/* Action bar geometry and colors */
#define AB_H       50
#define AB_SIDE    12
#define AB_GAP     8
#define AB_BOTTOM  14
#define AB_BG      0x222224
#define AB_BG_DN   0x3A3A3D
#define AB_BORDER  0x4A4A4E
#define AB_ALT_BG  0x0B3B20   /* "success" state */
#define AB_ALT_FG  0x00C853

/* PIN pad geometry, timing and colors */
#define PP_CELL_W      56
#define PP_CELL_H      80
#define PP_GRID_W      (PP_CELL_W * 3)
#define PP_GRID_H      (PP_CELL_H * 4)
#define PP_DOT         12
#define PP_DOT_STEP    26                 /* 12 px dot + 14 px gap */
#define PP_DOTS_W      ((s_pin_n - 1) * PP_DOT_STEP + PP_DOT)
#define PP_Y_TITLE     18
#define PP_Y_DOTS      66
#define PP_Y_GRID      100                /* grid ends at y = 420 */
#define PP_COMPLETE_MS 160                /* last dot stays visible a moment */
#define PP_SHAKE_MS    560
#define PP_ORANGE      0xFF9500
#define PP_YELLOW      0xFFD60A
#define PP_RED         0xFF3B30

/* ---------- Layout ---------- */
#define PAD_X      16
#define CONTENT_W  208

/* ---------- Application settings ---------- */
#define WORD_COUNT   12
#define VERIFY_COUNT 3
#define OPT_COUNT    6
#define PIN_LEN      6              /* array size; the active length is s_pin_n (4 or 6) */
#define PIN_PATH     "/Data/Checker/pin.dat"   /* 1 byte: PIN length, not secret */
#define SYNC_URL     "https://cchecker.xyz/nanoapp"
#define WALLET_DIR   "/Data/Checker"
#define WALLET_PATH  "/Data/Checker/wallet.dat"
#define BAL_PATH     "/Data/Checker/balance.dat"   /* last balance: u64 lamports, u32 USD cents (LE) */
#define ONBOARD_PATH "/Data/Checker/onboard.dat"   /* 1 byte: first-run introduction completed */
#define ONBOARD_MAGIC 0xA5
#define ENTROPY_GOAL 120          /* touch samples required to create a wallet */
#define ENTROPY_MIN_D 5           /* minimum movement in pixels for a sample to count */

#define WORDS_N 2048
#define WORD(i) ck_word(i)

typedef enum {
    SCR_NONE = -1,
    SCR_WELCOME, SCR_ENTROPY, SCR_INTRO, SCR_WORD, SCR_REVIEW, SCR_VERIFY, SCR_PIN,
    SCR_CREATING, SCR_WALLET, SCR_DEPOSIT, SCR_ERROR,
    SCR_SIGN, SCR_SIGNWAIT, SCR_SIGNDONE,
    SCR_SETTINGS, SCR_INFO, SCR_PINLEN, SCR_ONBOARD
} screen_id_t;

enum {
    ACT_CREATE, ACT_TO_WELCOME, ACT_SHOW_WORDS, ACT_NEXT, ACT_PREV,
    ACT_VERIFY_BACK, ACT_LOCK, ACT_DEPOSIT, ACT_BACK_WALLET, ACT_ZOOM, ACT_ENTROPY_BACK, ACT_ERR_BACK,
    ACT_SIGN_REJECT, ACT_SIGN_OK, ACT_SIGN_DONE,
    ACT_SETTINGS, ACT_BACK_SETTINGS,
    ACT_INFO_PIN, ACT_INFO_DEVICE, ACT_INFO_DESKTOP, ACT_INFO_ABOUT,
    ACT_INFO_USB, ACT_INFO_DIAG, ACT_MENU,
    ACT_CHANGE_PIN, ACT_PINLEN4, ACT_PINLEN6, ACT_PINLEN_BACK, ACT_DEV_TOGGLE,
    ACT_REVIEW_OK, ACT_REVIEW_BACK, ACT_ONB_NEXT, ACT_ONB_PREV, ACT_ONB_DONE
};

/* Info pages reached from Settings and from the 3-dots menu */
enum { INFO_PIN, INFO_DEVICE, INFO_DESKTOP, INFO_ABOUT, INFO_USB, INFO_DIAG };

#define CK_VERSION_TXT "0.1.0"
#define CK_BUILD_TXT   "Lite Beta"

static screen_id_t s_cur  = SCR_NONE;
static screen_id_t s_next = SCR_WELCOME;

static int  s_info_page;                 /* which INFO page is shown */
static bool s_menu_open;                 /* 3-dots menu open on Settings */
static lv_obj_t *s_diag_val[10];          /* live values on the Activity page */
static uint32_t  s_diag_ms;

static bool s_has_wallet = false;       /* a valid wallet file is present */
static bool s_file_bad   = false;       /* a wallet file exists but is damaged: never overwritten */
static bool s_onboarded  = false;       /* first-run introduction completed */
static int  s_onb_page;                 /* current onboarding page, 0..2 */
static screen_id_t s_after_onb;         /* screen to open when onboarding ends */

/* ---- Wallet state (secrets are cleared by wipe_secrets()) ---- */
static uint8_t  s_ent[CK_ENT_BYTES];    /* BIP39 entropy (secret) */
static uint8_t  s_file[CK_WALLET_SIZE]; /* wallet file image */
static uint8_t  s_pk[32];               /* public key (not secret) */
static ck_kdf_t s_kdf;
static bool     s_kdf_started;
static int      s_busy_mode;            /* 0 = create, 1 = unlock, 2 = sign, 3 = verify old PIN (change), 4 = re-encrypt with new PIN */
static int      s_entropy_n;
static int32_t  s_last_x = -1000, s_last_y = -1000;
static lv_obj_t *s_ent_bar, *s_ent_txt;
static const char *s_errmsg = "";

/* ---- Desktop link: balance, sync history and offline signing ---- */
#define TX_MAX 1232
static ck_link_t   s_link;
static uint32_t    s_bal_ms;                     /* uptime when the last BALANCE arrived */
static uint8_t     s_inbox[CK_INBOX_MAX];
#define BAL_FRESH_MS 600000u
static uint64_t    s_bal_lamports;
static uint32_t    s_bal_usd_cents;
static bool        s_bal_have, s_bal_live, s_bal_dirty;
static bool        s_sync_conn;                /* Sync page: cable state used for the last redraw */
static bool        s_dev_sync;                 /* Device page: false = iPod sessions, true = desktop syncs */
static lv_obj_t   *s_bal_lbl, *s_usd_lbl, *s_usd_ap1, *s_usd_ap2;   /* two stacked "~" forming the "approximately" sign */
static uint8_t     s_tx[TX_MAX];                 /* exact bytes that are validated and later signed */
static uint16_t    s_tx_len;
static char        s_tx_id[41];
static ck_tx_info_t s_tx_info;
static bool        s_sign_pending;               /* user accepted the tx, PIN needed */
static char        s_fee_txt[40];                /* fee line on the Send screen */
static bool        s_fee_have;                   /* the desktop supplied the fee */
static char        s_amt_txt[48], s_to_disp[64], s_mint_disp[24];
static int         s_res_status;                 /* 0 sent, 1 failed, 2 unknown */
static const char *s_res_msg = "";
static char        s_res_sig[96], s_res_sig_disp[128];
static uint32_t    s_wait_ms;
static bool        s_from_pin;                   /* request arrived while locked: go back to the PIN pad */

static int  s_word_idx;
static int  s_seed[WORD_COUNT];          /* BIP39 word indices 0..2047 (secret) */
static int  s_qpos[VERIFY_COUNT];
static int  s_q;
static int  s_opt[OPT_COUNT];
static int  s_correct_slot;
static bool s_verify_failed;             /* last backup check answer was wrong */
static lv_obj_t *s_err;
static lv_obj_t *s_bar;
static uint32_t s_gen_start_ms;
static uint32_t s_rng;

static char s_addr_raw[48];      /* 44 chars, used for the QR */
static char s_addr_disp[64];     /* groups of 4, 4 groups per line */

/* PIN entry buffers (RAM only, cleared after use) */
static char s_pin[PIN_LEN + 1];
static char s_pin_first[PIN_LEN + 1];
static int  s_pin_len;
static int  s_pin_stage;         /* 0 = choose, 1 = confirm, 2 = unlock */
static bool s_pin_mismatch;
static lv_obj_t *s_dots[PIN_LEN];
static int  s_pin_n = 6;                 /* current PIN length: 4 or 6 */
static int  s_old_n = 6;                 /* length before a PIN change (restored on cancel/failure) */
static bool s_chg;                       /* change-PIN flow active */
static const char *s_chg_msg;            /* one-shot message on the Security page */
static uint8_t s_file_bak[CK_WALLET_SIZE];
static lv_obj_t *s_pp_title;
static lv_obj_t *s_pp_row;       /* container of the dots (shakes on error) */
static lv_obj_t *s_pp_aux;       /* label of the bottom-right key */
static bool      s_pp_busy;      /* input locked (completing / shaking) */
static bool      s_pp_done;      /* all digits typed, waiting PP_COMPLETE_MS */
static bool      s_pp_shaking;
static uint32_t  s_pp_lock_s;    /* lockout seconds shown on the title (redraw when it changes) */
static uint32_t  s_pp_t0;        /* start time of the pending step */

/* QR */
static uint8_t s_qr[qrcodegen_BUFFER_LEN_FOR_VERSION(4)];
static uint8_t s_qr_tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(4)];
static int     s_qr_n;
static bool    s_zoom;

/* ---------- UI-only PRNG (backup quiz and decoys). Not used for keys. ---------- */

static uint32_t rnd(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return s_rng >> 8;
}

static int strlen_(const char *p) { int n = 0; while (p[n]) n++; return n; }

/*
 * Usage log (/Data/Checker/log.dat): counters and the most recent app sessions.
 * Contains no secrets. A session's start time comes from the device clock, while
 * its duration comes from the uptime counter and so is unaffected by clock
 * changes. The duration is persisted every LOG_BEAT_MS.
 */
#define LOG_PATH    "/Data/Checker/log.dat"
#define LOG_MAGIC   0xC1
#define LOG_SESS_N  5
#define LOG_SIZE    (1 + 5 * 4 + LOG_SESS_N * 8)
#define LOG_BEAT_MS 15000u
static uint32_t s_st_unlock, s_st_badpin, s_st_signed, s_st_refused, s_st_opens;
static uint32_t s_sess_wall[LOG_SESS_N], s_sess_dur[LOG_SESS_N];    /* newest first; wall 0 = clock not set */
static uint32_t s_sess_start_ms, s_beat_ms;

static void put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *b) { return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }

static void log_save(void)
{
    uint8_t b[LOG_SIZE];
    b[0] = LOG_MAGIC;
    put32(b + 1, s_st_unlock);  put32(b + 5, s_st_badpin);  put32(b + 9, s_st_signed);
    put32(b + 13, s_st_refused); put32(b + 17, s_st_opens);
    for (int i = 0; i < LOG_SESS_N; i++) { put32(b + 21 + i * 8, s_sess_wall[i]); put32(b + 25 + i * 8, s_sess_dur[i]); }
    (void)hb_fs_write(LOG_PATH, b, LOG_SIZE);
}

static void log_load(void)
{
    uint8_t b[LOG_SIZE];
    if (hb_fs_size(LOG_PATH) != LOG_SIZE || hb_fs_read(LOG_PATH, b, LOG_SIZE) != LOG_SIZE || b[0] != LOG_MAGIC) return;
    s_st_unlock = get32(b + 1); s_st_badpin = get32(b + 5); s_st_signed = get32(b + 9);
    s_st_refused = get32(b + 13); s_st_opens = get32(b + 17);
    for (int i = 0; i < LOG_SESS_N; i++) { s_sess_wall[i] = get32(b + 21 + i * 8); s_sess_dur[i] = get32(b + 25 + i * 8); }
}

/* local date/time -> seconds since 1970 (0 if the clock is not set) */
static uint32_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (uint32_t)(era * 146097 + doe - 719468);
}

static uint32_t rtc_secs(void)
{
    hb_rtc_time_t t;
    hb_rtc_read(&t);
    if (t.year < 2020 || t.month < 1 || t.month > 12 || t.day_of_month < 1) return 0;
    return days_from_civil(t.year, t.month, t.day_of_month) * 86400u
         + (uint32_t)t.hours * 3600u + (uint32_t)t.minutes * 60u + t.seconds;
}

/* a new session starts each time Checker is opened */
static void log_session_begin(void)
{
    for (int i = LOG_SESS_N - 1; i > 0; i--) { s_sess_wall[i] = s_sess_wall[i - 1]; s_sess_dur[i] = s_sess_dur[i - 1]; }
    s_sess_wall[0] = rtc_secs(); s_sess_dur[0] = 0;
    s_sess_start_ms = hb_time_uptime_ms(); s_beat_ms = s_sess_start_ms;
    s_st_opens++;
    log_save();
}

/* called every frame: refreshes the end of the current session every LOG_BEAT_MS */
static void log_beat(void)
{
    uint32_t now = hb_time_uptime_ms();
    if (now - s_beat_ms < LOG_BEAT_MS) return;
    s_beat_ms = now;
    s_sess_dur[0] = (now - s_sess_start_ms) / 1000u;
    log_save();
}

/* "30 Nov 2026" and "21:34" from local seconds since 1970 */
static void civil_from_days(uint32_t days, int *y, int *m, int *d)
{
    uint32_t z = days + 719468u, era = z / 146097u, doe = z % 146097u;
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    *d = (int)(doy - (153u * mp + 2u) / 5u + 1u);
    *m = (int)(mp < 10u ? mp + 3u : mp - 9u);
    *y = (int)(yoe + era * 400u) + (*m <= 2 ? 1 : 0);
}

static void fmt_date(uint32_t w, char *out, int n)
{
    static const char *const mn[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    int y, m, d;
    civil_from_days(w / 86400u, &y, &m, &d);
    lv_snprintf(out, n, "%d %s %d", d, mn[m - 1], y);
}

static void fmt_hm(uint32_t w, char *out, int n)
{
    uint32_t s = w % 86400u;
    lv_snprintf(out, n, "%02d:%02d", (int)(s / 3600u), (int)((s / 60u) % 60u));
}

static void fmt_dur(uint32_t s, char *out, int n)
{
    if (s == 0)        lv_snprintf(out, n, "<1s");
    else if (s < 60u)  lv_snprintf(out, n, "%ds", (int)s);
    else if (s < 3600u) lv_snprintf(out, n, "%dm %02ds", (int)(s / 60u), (int)(s % 60u));
    else               lv_snprintf(out, n, "%dh %02dm", (int)(s / 3600u), (int)((s / 60u) % 60u));
}

/* ---------- Persistent flags and the PIN attempt limiter ---------- */

static void ensure_dir(void)
{
    if (!hb_fs_exists("/Data")) hb_fs_mkdir("/Data");
    if (!hb_fs_exists(WALLET_DIR)) hb_fs_mkdir(WALLET_DIR);
}

static bool onboard_done(void)
{
    uint8_t b = 0;
    return hb_fs_size(ONBOARD_PATH) == 1 && hb_fs_read(ONBOARD_PATH, &b, 1) == 1 && b == ONBOARD_MAGIC;
}

static void onboard_save(void)
{
    uint8_t b = ONBOARD_MAGIC;
    ensure_dir();
    (void)hb_fs_write(ONBOARD_PATH, &b, 1);
}

/*
 * PIN attempt limiter.
 *
 * Wrong PINs are counted for every PIN-gated action (unlock, signing and the
 * first step of a PIN change). Within each cycle the user has LOCK_TRIES_LADDER
 * attempts; the next wrong attempt starts a lockout that follows this ladder:
 *   1, 3, 5, 15, 30, 60, 90 and 120 minutes.
 * Once the 120 minute step has been served, every further cycle allows only
 * LOCK_TRIES_AFTER attempts and each lockout is 25% longer than the previous one.
 * A correct PIN resets the whole sequence.
 *
 * State survives restarts (lock.dat). The countdown uses the device uptime, not
 * the user-adjustable clock, so it only advances while Checker is open.
 */
#define LOCK_PATH         "/Data/Checker/lock.dat"   /* magic, level, fails, remaining seconds (u32 LE) */
#define LOCK_MAGIC        0xC2
#define LOCK_SIZE         7
#define LOCK_LADDER_N     8
#define LOCK_TRIES_LADDER 6
#define LOCK_TRIES_AFTER  2
#define LOCK_MAX_S        2592000u                   /* 30 days: upper bound for the 25% growth */

static const uint32_t k_lock_s[LOCK_LADDER_N] = { 60u, 180u, 300u, 900u, 1800u, 3600u, 5400u, 7200u };
static uint8_t  s_lk_level;        /* lockouts served so far */
static uint8_t  s_lk_fails;        /* wrong PINs in the current cycle */
static uint32_t s_lk_remain_s;     /* lockout length measured at s_lk_t0_ms; 0 = not locked */
static uint32_t s_lk_t0_ms;

/* Seconds left in the current lockout; 0 when not locked. Does not change state. */
static uint32_t lock_left(void)
{
    if (!s_lk_remain_s) return 0;
    uint32_t el = (hb_time_uptime_ms() - s_lk_t0_ms) / 1000u;
    return el >= s_lk_remain_s ? 0 : s_lk_remain_s - el;
}

static void lock_save(void)
{
    uint8_t b[LOCK_SIZE];
    b[0] = LOCK_MAGIC; b[1] = s_lk_level; b[2] = s_lk_fails;
    put32(b + 3, lock_left());
    ensure_dir();
    (void)hb_fs_write(LOCK_PATH, b, LOCK_SIZE);
}

static void lock_load(void)
{
    uint8_t b[LOCK_SIZE];
    s_lk_level = 0; s_lk_fails = 0; s_lk_remain_s = 0;
    if (hb_fs_size(LOCK_PATH) == LOCK_SIZE && hb_fs_read(LOCK_PATH, b, LOCK_SIZE) == LOCK_SIZE && b[0] == LOCK_MAGIC) {
        s_lk_level = b[1]; s_lk_fails = b[2];
        s_lk_remain_s = get32(b + 3);
        if (s_lk_remain_s > LOCK_MAX_S) s_lk_remain_s = LOCK_MAX_S;
        s_lk_t0_ms = hb_time_uptime_ms();
    }
}

/* Seconds left; clears and saves an expired lockout. */
static uint32_t lock_remaining(void)
{
    uint32_t left = lock_left();
    if (!left && s_lk_remain_s) { s_lk_remain_s = 0; lock_save(); }
    return left;
}

static uint32_t lock_duration(unsigned level)
{
    if (level < LOCK_LADDER_N) return k_lock_s[level];
    uint32_t d = k_lock_s[LOCK_LADDER_N - 1];
    for (unsigned i = LOCK_LADDER_N; i <= level && d < LOCK_MAX_S; i++) d += d / 4u;
    return d > LOCK_MAX_S ? LOCK_MAX_S : d;
}

static int lock_tries_left(void)
{
    int tries = s_lk_level < LOCK_LADDER_N ? LOCK_TRIES_LADDER : LOCK_TRIES_AFTER;
    int left = tries - (int)s_lk_fails;
    return left < 0 ? 0 : left;
}

/* Registers a wrong PIN. Returns true when it starts a lockout. */
static bool lock_fail(void)
{
    if (s_lk_fails < 255) s_lk_fails++;
    if (lock_tries_left() == 0) {
        s_lk_remain_s = lock_duration(s_lk_level);
        s_lk_t0_ms = hb_time_uptime_ms();
        if (s_lk_level < 255) s_lk_level++;
        s_lk_fails = 0;
        lock_save();
        return true;
    }
    lock_save();
    return false;
}

/* A correct PIN clears the counters. */
static void lock_reset(void)
{
    if (!s_lk_level && !s_lk_fails && !s_lk_remain_s) return;
    s_lk_level = 0; s_lk_fails = 0; s_lk_remain_s = 0;
    lock_save();
}

static void fmt_lock_left(uint32_t s, char *out, int n)
{
    if (s >= 3600u) lv_snprintf(out, n, "%d:%02d:%02d", (int)(s / 3600u), (int)((s / 60u) % 60u), (int)(s % 60u));
    else            lv_snprintf(out, n, "%d:%02d", (int)(s / 60u), (int)(s % 60u));
}

/* ---------- Basic UI helpers ---------- */

static lv_obj_t *make_label(lv_obj_t *parent, const char *text,
                            const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static lv_obj_t *make_text(lv_obj_t *parent, const char *text,
                           const lv_font_t *font, uint32_t color, int y)
{
    lv_obj_t *l = make_label(parent, text, font, color);
    lv_obj_set_width(l, CONTENT_W);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, PAD_X, y);
    return l;
}

/* "i" inside a circle, built from shapes so that it is exactly centred */
static lv_obj_t *icon_info_circle(lv_obj_t *parent, int sz)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, sz, sz);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_border_opa(r, LV_OPA_COVER, 0);
    lv_obj_t *dot = lv_obj_create(r);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 2, 2);
    lv_obj_align(dot, LV_ALIGN_CENTER, 0, -sz / 4);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(C_TEXT), 0);
    lv_obj_t *st = lv_obj_create(r);
    lv_obj_remove_style_all(st);
    lv_obj_set_size(st, 2, sz * 2 / 5);
    lv_obj_align(st, LV_ALIGN_CENTER, 0, sz / 10);
    lv_obj_set_style_radius(st, 1, 0);
    lv_obj_set_style_bg_opa(st, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(st, lv_color_hex(C_TEXT), 0);
    return r;
}

static lv_obj_t *icon_part(lv_obj_t *p, int w, int h, uint32_t color, bool filled)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    if (filled) {
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    }
    return o;
}

/* clock: ring + two hands, drawn with shapes (no clock glyph in the font) */
static lv_obj_t *icon_clock(lv_obj_t *parent, int sz, uint32_t color)
{
    lv_obj_t *r = icon_part(parent, sz, sz, color, false);
    lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(color), 0);
    lv_obj_set_style_border_opa(r, LV_OPA_COVER, 0);
    int hl = sz / 3;
    lv_obj_t *mh = icon_part(r, 1, hl + 1, color, true);
    lv_obj_align(mh, LV_ALIGN_CENTER, 0, -hl / 2);
    lv_obj_t *hh = icon_part(r, hl, 1, color, true);
    lv_obj_align(hh, LV_ALIGN_CENTER, hl / 2, 0);
    return r;
}

/* padlock: narrow arched shackle (outline) tucked into a wider body (filled) with a keyhole */
static lv_obj_t *icon_lock(lv_obj_t *parent, int sz, uint32_t color)
{
    lv_obj_t *r = icon_part(parent, sz, sz, color, false);
    int bw = sz * 7 / 8, bh = sz * 9 / 16;               /* body */
    int top = sz - bh;                                   /* y where the body starts */
    int sw = sz * 9 / 16, sh = top + sz / 4;             /* shackle: narrower than the body, ends inside it */
    lv_obj_t *s = icon_part(r, sw, sh, color, false);
    lv_obj_set_style_radius(s, sw / 2, 0);
    lv_obj_set_style_border_width(s, 2, 0);
    lv_obj_set_style_border_color(s, lv_color_hex(color), 0);
    lv_obj_set_style_border_opa(s, LV_OPA_COVER, 0);
    lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *b = icon_part(r, bw, bh, color, true);     /* drawn after the shackle: hides its lower end */
    lv_obj_set_style_radius(b, 3, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, 0);
    if (sz >= 14) {                                      /* keyhole */
        int kd = sz / 5; if (kd < 2) kd = 2;
        lv_obj_t *k = icon_part(b, kd, kd, C_BG, true);
        lv_obj_set_style_radius(k, LV_RADIUS_CIRCLE, 0);
        lv_obj_align(k, LV_ALIGN_CENTER, 0, 0);
    }
    return r;
}

/* Settings icon: three sliders with knobs at different positions */
static lv_obj_t *icon_sliders(lv_obj_t *parent, int sz, uint32_t color)
{
    int pad = 2;                                                 /* margin so the knobs/lines are never clipped at the edges */
    lv_obj_t *outer = icon_part(parent, sz + 2 * pad, sz + 2 * pad, color, false);
    lv_obj_add_flag(outer, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_t *r = icon_part(outer, sz, sz, color, false);
    lv_obj_add_flag(r, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_center(r);
    static const int kx[3] = { 68, 28, 56 };                    /* knob centre, % of width */
    int kd = sz * 7 / 20; if (kd < 6) kd = 6;                    /* knob diameter */
    for (int i = 0; i < 3; i++) {
        int cy = kd / 2 + i * ((sz - kd) / 2);                   /* first/last knob touch the top/bottom edge, never beyond */
        lv_obj_t *ln = icon_part(r, sz, 1, color, true);
        lv_obj_align(ln, LV_ALIGN_TOP_LEFT, 0, cy);
        lv_obj_t *k = icon_part(r, kd, kd, C_BG, true);          /* black fill hides the line behind the knob */
        lv_obj_set_style_radius(k, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(k, 1, 0);
        lv_obj_set_style_border_color(k, lv_color_hex(color), 0);
        lv_obj_set_style_border_opa(k, LV_OPA_COVER, 0);
        lv_obj_align(k, LV_ALIGN_TOP_LEFT, sz * kx[i] / 100 - kd / 2, cy - kd / 2);
    }
    return outer;
}

/*
 * Lightning connector illustration, drawn from rectangles in a 64x160 box whose
 * top-left corner is (ox, oy). The cable extends down to y_end, behind the
 * action bar.
 */
static lv_obj_t *cable_box(lv_obj_t *p, int x, int y, int w, int h, int r, uint32_t fill, uint32_t edge)
{
    lv_obj_t *o = icon_part(p, w, h, fill, true);
    lv_obj_set_style_radius(o, r, 0);
    if (edge != fill) {
        lv_obj_set_style_border_width(o, 1, 0);
        lv_obj_set_style_border_color(o, lv_color_hex(edge), 0);
        lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    }
    lv_obj_set_pos(o, x, y);
    return o;
}

static void draw_lightning_cable(lv_obj_t *p, int ox, int oy, int y_end)
{
    const uint32_t W = 0xF2F3F5, WE = 0xC9CDD2, WS = 0xDADCE0;     /* white body, edge, right-hand shade */
    /* metal plug tip */
    cable_box(p, ox + 18, oy + 4,  28, 30, 3, 0xDDE0E5, 0xA9AFB7);
    cable_box(p, ox + 21, oy + 8,  22, 18, 2, 0xD5D9DE, 0xD5D9DE);
    static const uint8_t pin_x[8] = { 24, 26, 28, 31, 33, 35, 38, 40 };
    for (int i = 0; i < 8; i++) cable_box(p, ox + pin_x[i], oy + 11, 1, 11, 0, 0xAEB5BD, 0xAEB5BD);
    /* cable, strain relief and head: drawn tail first so the wider parts cover the joints */
    int tail_h = y_end - (oy + 106);
    cable_box(p, ox + 26, oy + 106, 12, tail_h, 2, W, WE);
    cable_box(p, ox + 23, oy + 82,  18, 35, 3, W, WE);
    cable_box(p, ox + 15, oy + 31,  34, 57, 3, W, WE);
    cable_box(p, ox + 44, oy + 33,  3,  53, 1, WS, WS);           /* soft shade on the right */
    lv_obj_t *hl = cable_box(p, ox + 17, oy + 34, 30, 1, 0, 0xFFFFFF, 0xFFFFFF);   /* top highlight */
    lv_obj_set_style_bg_opa(hl, LV_OPA_70, 0);
}

static void make_header(lv_obj_t *scr, const char *title)
{
    make_text(scr, title, &lv_font_montserrat_16, C_DIM, 18);
}

static void on_btn(lv_event_t *e);

/* Header with a settings button in the top-right corner (Wallet screen) */
static void make_header_settings(lv_obj_t *scr, const char *title)
{
    make_text(scr, title, &lv_font_montserrat_16, C_DIM, 18);
    lv_obj_t *b = lv_button_create(scr);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 48, 44);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -(PAD_X - 8), 6);   /* button centre y=28 = centre of the title text (y=18, 16 px font) */
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)ACT_SETTINGS);
    lv_obj_t *l = icon_sliders(b, 22, C_TEXT);
    lv_obj_center(l);
}

static void make_info(lv_obj_t *scr, const char *text, int y)
{
    lv_obj_t *i = icon_info_circle(scr, 20);
    lv_obj_align(i, LV_ALIGN_TOP_LEFT, PAD_X + 4, y);
    lv_obj_t *t = make_label(scr, text, &lv_font_montserrat_16, C_TEXT);
    lv_obj_set_width(t, 176);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, PAD_X + 32, y);
}

/* ---------- Actions: central handler for button events ---------- */

static void wipe_secrets(void);
static void wipe_pin(void);
static void abort_change(void);
static void sign_reject(int status);
static void sign_accept(void);
static screen_id_t after_sign(void);

static void on_btn(lv_event_t *e)
{
    int act = (int)(uintptr_t)lv_event_get_user_data(e);
    switch (act) {
    case ACT_CREATE:     s_entropy_n = 0; s_last_x = s_last_y = -1000; ck_pool_add_u32(hb_time_uptime_us());
                         s_next = SCR_ENTROPY; break;
    case ACT_ENTROPY_BACK:
    case ACT_TO_WELCOME: wipe_secrets(); s_next = SCR_WELCOME; break;
    case ACT_ERR_BACK:   wipe_secrets(); s_pin_stage = 0; s_pin_mismatch = false; s_next = SCR_WELCOME; break;
    case ACT_SHOW_WORDS: s_word_idx = 0; s_next = SCR_WORD; break;
    case ACT_NEXT:
        if (s_word_idx < WORD_COUNT - 1) {
            s_word_idx++; s_cur = SCR_NONE; s_next = SCR_WORD;
        } else {
            s_next = SCR_REVIEW;
        }
        break;
    case ACT_REVIEW_BACK: s_word_idx = WORD_COUNT - 1; s_next = SCR_WORD; break;
    case ACT_REVIEW_OK:   s_q = 0; s_verify_failed = false; s_next = SCR_VERIFY; break;
    case ACT_ONB_NEXT:    if (s_onb_page < 2) s_onb_page++; s_cur = SCR_NONE; s_next = SCR_ONBOARD; break;
    case ACT_ONB_PREV:    if (s_onb_page > 0) s_onb_page--; s_cur = SCR_NONE; s_next = SCR_ONBOARD; break;
    case ACT_ONB_DONE:    onboard_save(); s_onboarded = true; s_next = s_after_onb; break;
    case ACT_PREV:
        if (s_word_idx > 0) { s_word_idx--; s_cur = SCR_NONE; s_next = SCR_WORD; }
        else s_next = SCR_INTRO;
        break;
    case ACT_VERIFY_BACK: s_next = SCR_REVIEW; break;
    case ACT_LOCK:       s_menu_open = false; wipe_secrets(); s_pin_stage = s_has_wallet ? 2 : 0; s_pin_mismatch = false;
                         s_next = s_has_wallet ? SCR_PIN : SCR_WELCOME; break;
    case ACT_DEPOSIT:    s_zoom = false; s_next = SCR_DEPOSIT; break;
    case ACT_BACK_WALLET:s_next = SCR_WALLET; break;
    case ACT_ZOOM:       s_zoom = !s_zoom; s_cur = SCR_NONE; s_next = SCR_DEPOSIT; break;
    case ACT_SIGN_REJECT: sign_reject(1); s_next = after_sign(); break;
    case ACT_SIGN_OK:    sign_accept(); break;
    case ACT_SIGN_DONE:  s_next = after_sign(); break;
    case ACT_MENU:       s_menu_open = !s_menu_open; s_cur = SCR_NONE; s_next = SCR_SETTINGS; break;
    case ACT_SETTINGS:   s_menu_open = false; s_cur = SCR_NONE; s_next = SCR_SETTINGS; break;
    case ACT_BACK_SETTINGS: s_menu_open = false; s_cur = SCR_NONE; s_next = SCR_SETTINGS; break;
    case ACT_DEV_TOGGLE:   s_dev_sync = !s_dev_sync; s_cur = SCR_NONE; s_next = SCR_INFO; break;   /* Device page: iPod sessions <-> desktop sync */
    case ACT_INFO_PIN:     s_info_page = INFO_PIN;     s_menu_open = false; s_cur = SCR_NONE; s_next = SCR_INFO; break;
    case ACT_INFO_DEVICE:  s_info_page = INFO_DEVICE;  s_menu_open = false; s_cur = SCR_NONE; s_next = SCR_INFO; break;
    case ACT_INFO_DESKTOP: s_info_page = INFO_DESKTOP; s_menu_open = false; s_cur = SCR_NONE; s_next = SCR_INFO; break;
    case ACT_INFO_ABOUT:   s_info_page = INFO_ABOUT;   s_menu_open = false; s_cur = SCR_NONE; s_next = SCR_INFO; break;
    case ACT_INFO_USB:     s_info_page = INFO_USB;     s_menu_open = false; s_cur = SCR_NONE; s_next = SCR_INFO; break;
    case ACT_INFO_DIAG:    s_info_page = INFO_DIAG;    s_menu_open = false; s_cur = SCR_NONE; s_next = SCR_INFO; break;
    case ACT_CHANGE_PIN: s_chg = true; s_old_n = s_pin_n; s_pin_stage = 2; s_pin_mismatch = false;
                         wipe_pin(); s_cur = SCR_NONE; s_next = SCR_PIN; break;
    case ACT_PINLEN4:
    case ACT_PINLEN6:    s_pin_n = (act == ACT_PINLEN4) ? 4 : 6; s_pin_stage = 0; s_pin_mismatch = false;
                         wipe_pin(); s_cur = SCR_NONE; s_next = SCR_PIN; break;
    case ACT_PINLEN_BACK: abort_change(); break;
    }
}

/* ---------- Contextual action bar ---------- */

typedef void (*icon_draw_cb_t)(lv_obj_t *box);

static lv_obj_t *ab_box(lv_obj_t *parent, int w, int radius)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, w, AB_H);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(b, radius, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(AB_BG), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(AB_BORDER), 0);
    lv_obj_set_style_border_opa(b, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(AB_BG_DN), LV_STATE_PRESSED);
    return b;
}

static lv_obj_t *ab_label(lv_obj_t *parent, const char *text, const lv_font_t *font)
{
    lv_obj_t *l = make_label(parent, text, font, C_TEXT);
    lv_obj_center(l);
    return l;
}

/*
 * Progress pill: a ring that fills clockwise next to a label.
 * Returns the pill; child 0 is the ring and child 1 is the label.
 */
static lv_obj_t *make_progress_pill(lv_obj_t *scr, int y, const char *text)
{
    lv_obj_t *box = ab_box(scr, CONTENT_W, 28);
    lv_obj_set_height(box, 56);
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, PAD_X, y);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(box, 2, 0);
    lv_obj_set_style_border_opa(box, 40, 0);

    lv_obj_t *arc = lv_arc_create(box);
    lv_obj_set_size(arc, 30, 30);
    lv_obj_align(arc, LV_ALIGN_LEFT_MID, 12, 0);
    lv_arc_set_rotation(arc, 270);                    /* starts at the top, clockwise */
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_range(arc, 0, 100);
    lv_arc_set_value(arc, 0);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x3A3A3C), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(C_GREEN), LV_PART_INDICATOR);

    lv_obj_t *l = make_label(box, text, &lv_font_montserrat_16, C_TEXT);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 54, 0);
    return box;
}

/* pct 0..100: fills the ring and fades the pill border from dim to green */
static void progress_pill_set(lv_obj_t *box, int pct)
{
    if (!box) return;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    lv_arc_set_value(lv_obj_get_child(box, 0), pct);
    lv_obj_set_style_border_color(box, lv_color_mix(lv_color_hex(C_GREEN), lv_color_hex(AB_BORDER), (uint8_t)(pct * 255 / 100)), 0);
    lv_obj_set_style_border_opa(box, (lv_opa_t)(40 + pct * 215 / 100), 0);
}

static lv_obj_t *ab_container(lv_obj_t *scr)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SCR_W, AB_H);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -AB_BOTTOM);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    return bar;
}

/* [ wide box ][ 1:1 contextual ]  (wide box fills the bar if no icon) */
static void icon_check(lv_obj_t *box);

static lv_obj_t *action_bar(lv_obj_t *scr, const char *wide_text, int wide_act,
                       icon_draw_cb_t icon, int ctx_act)
{
    lv_obj_t *bar = ab_container(scr);
    int inner_w = SCR_W - 2 * AB_SIDE;
    int wide_w = icon ? (inner_w - AB_GAP - AB_H) : inner_w;

    lv_obj_t *w = ab_box(bar, wide_w, 20);
    lv_obj_align(w, LV_ALIGN_LEFT_MID, AB_SIDE, 0);
    lv_obj_add_event_cb(w, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)wide_act);
    ab_label(w, wide_text, &lv_font_montserrat_16);

    if (icon) {
        lv_obj_t *c = ab_box(bar, AB_H, 16);
        lv_obj_align(c, LV_ALIGN_RIGHT_MID, -AB_SIDE, 0);
        lv_obj_add_event_cb(c, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)ctx_act);
        if (icon == icon_check) {                        /* confirm: dark green fill, soft green border */
            lv_obj_set_style_bg_color(c, lv_color_hex(AB_ALT_BG), 0);
            lv_obj_set_style_bg_color(c, lv_color_hex(0x12552F), LV_STATE_PRESSED);
            lv_obj_set_style_border_color(c, lv_color_hex(AB_ALT_FG), 0);
            lv_obj_set_style_border_opa(c, LV_OPA_50, 0);
        }
        icon(c);
    }
    return w;
}

/* [ <- 1:1 back ][ wide confirm ]; alt = green "success" colors */
static void action_bar_confirm(lv_obj_t *scr, int back_act, const char *text,
                               int ok_act, bool alt)
{
    lv_obj_t *bar = ab_container(scr);
    int inner_w = SCR_W - 2 * AB_SIDE;

    lv_obj_t *b = ab_box(bar, AB_H, 16);
    lv_obj_align(b, LV_ALIGN_LEFT_MID, AB_SIDE, 0);
    lv_obj_add_event_cb(b, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)back_act);
    ab_label(b, LV_SYMBOL_LEFT, &lv_font_montserrat_20);

    lv_obj_t *ok = ab_box(bar, inner_w - AB_GAP - AB_H, AB_H / 2);
    lv_obj_align(ok, LV_ALIGN_RIGHT_MID, -AB_SIDE, 0);
    lv_obj_add_event_cb(ok, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)ok_act);
    lv_obj_t *l = ab_label(ok, text, &lv_font_montserrat_16);
    if (alt) {
        lv_obj_set_style_bg_color(ok, lv_color_hex(AB_ALT_BG), 0);
        lv_obj_set_style_border_color(ok, lv_color_hex(AB_ALT_FG), 0);
        lv_obj_set_style_border_opa(ok, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(AB_ALT_FG), 0);
    }
}

/* QR-code icon for the contextual button: 3 finder squares + 2 data dots */
static void icon_square(lv_obj_t *p, int x, int y, int sz, int bw)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, sz, sz);
    lv_obj_set_pos(o, x, y);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(o, 2, 0);
    if (bw) {
        lv_obj_set_style_border_width(o, bw, 0);
        lv_obj_set_style_border_color(o, lv_color_white(), 0);
        lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    } else {
        lv_obj_set_style_bg_color(o, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    }
}

static void icon_qr(lv_obj_t *box)
{
    lv_obj_t *ic = lv_obj_create(box);
    lv_obj_remove_style_all(ic);
    lv_obj_set_size(ic, 24, 24);
    lv_obj_center(ic);
    lv_obj_clear_flag(ic, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(ic, LV_OBJ_FLAG_SCROLLABLE);

    static const int fx[3] = {0, 14, 0};
    static const int fy[3] = {0, 0, 14};
    for (int i = 0; i < 3; i++) {
        icon_square(ic, fx[i], fy[i], 10, 1);          /* ring */
        icon_square(ic, fx[i] + 3, fy[i] + 3, 4, 0);   /* center */
    }
    icon_square(ic, 14, 14, 4, 0);
    icon_square(ic, 20, 20, 4, 0);
}

/* Thin check mark made of 2x2 dots; the font glyph is too heavy here */
static void icon_check(lv_obj_t *box)
{
    lv_obj_t *ic = icon_part(box, 20, 15, C_GREEN, false);
    lv_obj_center(ic);
    for (int i = 0; i <= 5; i++) {                      /* short stroke, down-right */
        lv_obj_t *d = icon_part(ic, 2, 2, C_GREEN, true);
        lv_obj_set_pos(d, i, 7 + i);
    }
    for (int j = 1; j <= 12; j++) {                     /* long stroke, up-right */
        lv_obj_t *d = icon_part(ic, 2, 2, C_GREEN, true);
        lv_obj_set_pos(d, 5 + j, 12 - j);
    }
}

/* ---------- PIN pad ---------- */

static void wipe_pin(void);

static bool pin_equal(void)
{
    for (int i = 0; i < s_pin_n; i++) if (s_pin[i] != s_pin_first[i]) return false;
    return true;
}

static void pp_title_refresh(void)
{
    uint32_t col = C_TEXT;
    const char *txt;
    static char tb[48];
    if (s_pin_stage == 2) {
        uint32_t left = lock_remaining();
        s_pp_lock_s = left;
        if (left) {                                   /* locked: show the countdown, input is ignored */
            char t[16]; fmt_lock_left(left, t, sizeof t);
            lv_snprintf(tb, sizeof tb, "Too many attempts\nTry again in %s", t);
            txt = tb; col = PP_RED;
        } else if (s_pin_mismatch) {
            int l = lock_tries_left();
            lv_snprintf(tb, sizeof tb, "Wrong PIN\n%d %s left", l, l == 1 ? "try" : "tries");
            txt = tb; col = PP_ORANGE;
        } else {
            txt = s_chg ? "Enter your\ncurrent PIN" : (s_sign_pending ? "Enter PIN\nto sign" : "Enter your PIN");
        }
    } else if (s_pin_stage == 1) {
        txt = s_chg ? "Confirm your new PIN" : "Confirm your PIN";
    } else if (s_pin_mismatch) {
        txt = s_chg ? "PINs do not match\nChoose a new PIN" : "PINs do not match\nChoose a PIN";
        col = PP_ORANGE;
    } else {
        txt = s_chg ? "Choose a new PIN" : "Choose a PIN";
    }
    lv_label_set_text(s_pp_title, txt);
    lv_obj_set_style_text_color(s_pp_title, lv_color_hex(col), 0);
}

/* filled dots + bottom-right key (Cancel when empty, backspace otherwise) */
static void pp_refresh(void)
{
    for (int i = 0; i < s_pin_n; i++)
        lv_obj_set_style_bg_opa(s_dots[i], i < s_pin_len ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    if (s_pin_len > 0) {
        lv_label_set_text(s_pp_aux, LV_SYMBOL_BACKSPACE);
        lv_obj_set_style_text_font(s_pp_aux, &lv_font_montserrat_24, 0);
    } else {
        lv_label_set_text(s_pp_aux, "Cancel");
        lv_obj_set_style_text_font(s_pp_aux, &lv_font_montserrat_14, 0);
    }
}

static void pp_clear(void)
{
    s_pin_len = 0;
    s_pin[0] = 0;
    s_pp_busy = false;
    pp_refresh();
}

static void abort_change(void);

static void pp_cancel(void)
{
    if (s_chg && (s_pin_stage == 2 || s_pin_stage == 0)) { abort_change(); return; }
    if (s_pin_stage == 2 && s_sign_pending) { /* signing: Cancel rejects the transaction */
        wipe_pin(); sign_reject(2); s_next = after_sign();
    } else if (s_pin_stage == 2) {            /* unlock: nothing to go back to */
        wipe_pin(); pp_clear();
    } else if (s_pin_stage == 1) {            /* back to "choose" */
        s_pin_stage = 0; s_pin_mismatch = false;
        for (int i = 0; i <= PIN_LEN; i++) s_pin_first[i] = 0;
        pp_title_refresh();
        pp_clear();
    } else {                                  /* back to the recovery phrase overview */
        wipe_pin();
        s_next = SCR_REVIEW;
    }
}

static void pp_key_cb(lv_event_t *e)
{
    if (s_pp_busy) return;
    int code = (int)(intptr_t)lv_event_get_user_data(e);

    if (code < 10) {
        if (s_pin_stage == 2 && lock_remaining()) return;   /* locked out: only Cancel works */
        if (s_pin_len >= s_pin_n) return;
        s_pin[s_pin_len++] = (char)('0' + code);
        s_pin[s_pin_len] = 0;
        pp_refresh();
        if (s_pin_len == s_pin_n) {
            s_pp_busy = true;                 /* last dot stays visible a moment */
            s_pp_done = true;
            s_pp_t0 = hb_time_uptime_ms();
        }
    } else if (s_pin_len > 0) {               /* bottom-right key: delete ... */
        s_pin[--s_pin_len] = 0;
        pp_refresh();
    } else {                                  /* ... or Cancel */
        pp_cancel();
    }
}

/* wrong confirmation: dots turn orange -> yellow -> red and shake */
static uint32_t pp_lerp(uint32_t a, uint32_t b, int t /* 0..100 */)
{
    uint32_t out = 0;
    for (int sh = 16; sh >= 0; sh -= 8) {
        int ca = (int)((a >> sh) & 0xFF), cb = (int)((b >> sh) & 0xFF);
        out |= (uint32_t)(ca + (cb - ca) * t / 100) << sh;
    }
    return out;
}

static void pp_shake_step(uint32_t el)
{
    int t = (int)(el * 100 / PP_SHAKE_MS);                /* 0..99 */
    int ang = (t * 1080 / 100) % 360;
    int off = (int)((int32_t)lv_trigo_sin((int16_t)ang) * 14 * (100 - t) / 100 / 32768);
    lv_obj_set_style_translate_x(s_pp_row, off, 0);

    uint32_t c = (t < 50) ? pp_lerp(PP_ORANGE, PP_YELLOW, t * 2)
                          : pp_lerp(PP_YELLOW, PP_RED, (t - 50) * 2);
    for (int i = 0; i < s_pin_n; i++) {
        lv_obj_set_style_bg_color(s_dots[i], lv_color_hex(c), 0);
        lv_obj_set_style_border_color(s_dots[i], lv_color_hex(c), 0);
    }
}

static void pp_shake_start(void)
{
    s_pp_busy = true;
    s_pp_shaking = true;
    s_pp_t0 = hb_time_uptime_ms();
    for (int i = 0; i < s_pin_n; i++)
        lv_obj_set_style_bg_opa(s_dots[i], LV_OPA_COVER, 0);
}

static void pp_shake_end(void)
{
    s_pp_shaking = false;
    lv_obj_set_style_translate_x(s_pp_row, 0, 0);
    for (int i = 0; i < s_pin_n; i++) {
        lv_obj_set_style_bg_color(s_dots[i], lv_color_hex(C_TEXT), 0);
        lv_obj_set_style_border_color(s_dots[i], lv_color_hex(C_TEXT), 0);
    }
    pp_clear();
}

/* all PIN_LEN digits typed */
static void pp_complete(void)
{
    if (s_pin_stage == 2) {                   /* unlock: check the PIN */
        if (lock_remaining()) { pp_clear(); return; }
        s_busy_mode = s_chg ? 3 : (s_sign_pending ? 2 : 1); s_next = SCR_CREATING;
    } else if (s_pin_stage == 0) {            /* choose -> ask to confirm */
        for (int i = 0; i <= PIN_LEN; i++) s_pin_first[i] = s_pin[i];
        s_pin_stage = 1; s_pin_mismatch = false;
        pp_title_refresh();
        pp_clear();
    } else if (pin_equal()) {
        s_busy_mode = s_chg ? 4 : 0; s_next = SCR_CREATING; /* PIN confirmed (input stays locked) */
    } else {
        s_pin_stage = 0; s_pin_mismatch = true;
        for (int i = 0; i <= PIN_LEN; i++) s_pin_first[i] = 0;
        pp_title_refresh();
        pp_shake_start();
    }
}

/* called every frame while the PIN screen is shown */
static void pp_tick(void)
{
    uint32_t now = hb_time_uptime_ms();
    if (s_pp_done && now - s_pp_t0 >= PP_COMPLETE_MS) {
        s_pp_done = false;
        pp_complete();
    }
    if (s_pin_stage == 2) {                   /* lockout countdown: redraw once per second, persist every 5 s */
        static uint32_t save_ms;
        uint32_t left = lock_remaining();
        if (left != s_pp_lock_s) {
            if (!left) s_pin_mismatch = false;
            pp_title_refresh();
        }
        if (left && now - save_ms >= 5000u) { save_ms = now; lock_save(); }
    }
    if (s_pp_shaking) {
        uint32_t el = now - s_pp_t0;
        if (el >= PP_SHAKE_MS) pp_shake_end();
        else pp_shake_step(el);
    }
}

static lv_obj_t *pp_key(lv_obj_t *grid, int col, int row, const char *txt,
                        int code, const lv_font_t *font)
{
    lv_obj_t *k = lv_button_create(grid);
    lv_obj_remove_style_all(k);
    lv_obj_set_size(k, PP_CELL_W, PP_CELL_H);
    lv_obj_set_pos(k, col * PP_CELL_W, row * PP_CELL_H);
    lv_obj_clear_flag(k, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(k, 14, 0);
    lv_obj_set_style_bg_color(k, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_bg_opa(k, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(k, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_add_event_cb(k, pp_key_cb, LV_EVENT_PRESSED, (void *)(intptr_t)code);
    lv_obj_t *l = make_label(k, txt, font, C_TEXT);
    lv_obj_center(l);
    return k;
}

static void pp_line(lv_obj_t *grid, int x, int y, int w, int h)
{
    lv_obj_t *ln = lv_obj_create(grid);
    lv_obj_remove_style_all(ln);
    lv_obj_set_size(ln, w, h);
    lv_obj_set_pos(ln, x, y);
    lv_obj_set_style_bg_color(ln, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_bg_opa(ln, LV_OPA_20, 0);
    lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(ln, LV_OBJ_FLAG_SCROLLABLE);
}

/* ---------- QR code rendering: rounded module runs and rounded finder patterns ---------- */

static void qr_box(lv_layer_t *layer, int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.bg_color = lv_color_hex(color);
    d.radius = radius;
    lv_area_t a = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(layer, &d, &a);
}

static bool qr_in_eye(int x, int y, int n)
{
    return (x < 8 && y < 8) || (x >= n - 8 && y < 8) || (x < 8 && y >= n - 8);
}

typedef struct { const uint8_t *buf; const int *n; } qr_src_t;
static uint8_t s_qr_site[qrcodegen_BUFFER_LEN_FOR_VERSION(4)];
static int     s_qr_site_n;
static const qr_src_t s_src_addr = { s_qr, &s_qr_n };
static const qr_src_t s_src_site = { s_qr_site, &s_qr_site_n };

static void qr_draw_cb(lv_event_t *e)
{
    const qr_src_t *src = (const qr_src_t *)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *o = (lv_obj_t *)lv_event_get_target(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const int W = a.x2 - a.x1 + 1, H = a.y2 - a.y1 + 1;
    const uint32_t kLight = 0xFFFFFF, kDark = 0x0B0B10;
    const int n = *src->n;

    qr_box(layer, a.x1, a.y1, W, H, kLight, lv_obj_get_style_radius(o, LV_PART_MAIN));
    if (n <= 0) return;

    const int pad = 8;
    const int side = (W < H ? W : H) - 2 * pad;
    int s = side / n;
    if (s < 1) s = 1;
    const int ox = a.x1 + (W - n * s) / 2;
    const int oy = a.y1 + (H - n * s) / 2;

    const int eyes[3][2] = {{0, 0}, {n - 7, 0}, {0, n - 7}};
    for (int i = 0; i < 3; i++) {
        int x = ox + eyes[i][0] * s, y = oy + eyes[i][1] * s;
        qr_box(layer, x, y, 7 * s, 7 * s, kDark, s * 5 / 2);
        qr_box(layer, x + s, y + s, 5 * s, 5 * s, kLight, s * 3 / 2);
        qr_box(layer, x + 2 * s, y + 2 * s, 3 * s, 3 * s, kDark, s);
    }

    for (int y = 0; y < n; y++) {
        int x = 0;
        while (x < n) {
            if (qr_in_eye(x, y, n) || !qrcodegen_getModule(src->buf, x, y)) { x++; continue; }
            int x0 = x;
            while (x < n && qrcodegen_getModule(src->buf, x, y) && !qr_in_eye(x, y, n)) x++;
            qr_box(layer, ox + x0 * s, oy + y * s, (x - x0) * s, s, kDark, LV_RADIUS_CIRCLE);
        }
    }
}

static void make_qr_card(lv_obj_t *scr, int x, int y, int w, int h)
{
    lv_obj_t *c = lv_obj_create(scr);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, w, h);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(c, qr_draw_cb, LV_EVENT_DRAW_MAIN, (void *)&s_src_addr);
    lv_obj_add_event_cb(c, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)ACT_ZOOM);
}

/* QR card that only displays (no zoom) */
static void make_qr_static(lv_obj_t *scr, int x, int y, int w, const qr_src_t *src)
{
    lv_obj_t *c = lv_obj_create(scr);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, w, w);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(c, qr_draw_cb, LV_EVENT_DRAW_MAIN, (void *)src);
}

/* ---------- Verification option grid ---------- */

static void quiz_pick(void);

static void on_option(lv_event_t *e)
{
    int slot = (int)(uintptr_t)lv_event_get_user_data(e);
    if (slot == s_correct_slot) {
        s_verify_failed = false;
        if (s_q < VERIFY_COUNT - 1) { s_q++; s_cur = SCR_NONE; s_next = SCR_VERIFY; }
        else { s_pin_stage = 0; s_pin_mismatch = false; s_pin_len = 0; s_pin[0] = 0;
               s_next = SCR_PIN; }
    } else {
        /* A wrong answer restarts the check with new positions and new choices,
         * so the phrase has to be written down rather than guessed. */
        quiz_pick();
        s_q = 0; s_verify_failed = true;
        s_cur = SCR_NONE; s_next = SCR_VERIFY;
    }
}

static void make_option(lv_obj_t *scr, int slot)
{
    int col = slot & 1, row = slot >> 1;
    lv_obj_t *b = ab_box(scr, 100, 14);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, PAD_X + col * 108, 160 + row * 54);
    lv_obj_set_height(b, 46);
    lv_obj_add_event_cb(b, on_option, LV_EVENT_CLICKED, (void *)(uintptr_t)slot);
    ab_label(b, WORD(s_opt[slot]), &lv_font_montserrat_16);
}

/* ---------- Wallet generation ---------- */

/* address text + QR from a public key */
static void set_address(const uint8_t pk[32])
{
    ck_b58_encode32(pk, s_addr_raw);
    int n = 0, d = 0;
    while (s_addr_raw[n]) {
        s_addr_disp[d++] = s_addr_raw[n];
        if ((n & 3) == 3 && s_addr_raw[n + 1]) {
            s_addr_disp[d++] = (((n >> 2) & 3) == 3) ? '\n' : ' ';
        }
        n++;
    }
    s_addr_disp[d] = 0;

    s_qr_n = 0;
    if (qrcodegen_encodeText(s_addr_raw, s_qr_tmp, s_qr, qrcodegen_Ecc_LOW,
                             1, 4, qrcodegen_Mask_AUTO, true))
        s_qr_n = qrcodegen_getSize(s_qr);
}

/* Picks VERIFY_COUNT distinct word positions, in ascending order, for the backup check. */
static void quiz_pick(void)
{
    int used[WORD_COUNT] = {0};
    for (int q = 0; q < VERIFY_COUNT; q++) {
        int p;
        do { p = (int)(rnd() % WORD_COUNT); } while (used[p]);
        used[p] = 1;
    }
    int k2 = 0;
    for (int p = 0; p < WORD_COUNT; p++) if (used[p]) s_qpos[k2++] = p;
}

/* entropy pool -> 16 bytes -> 12 words -> seed -> key pair; also picks the quiz positions */
static void make_real_wallet(void)
{
    uint8_t seed[64];
    uint16_t idx[WORD_COUNT];
    char mnem[160];
    uint8_t sk[32];

    ck_pool_add_u32(hb_time_uptime_us());
    ck_pool_extract(s_ent);
    ck_entropy_to_words(s_ent, idx);
    for (int i = 0; i < WORD_COUNT; i++) s_seed[i] = idx[i];

    ck_mnemonic_string(idx, mnem, sizeof mnem);
    ck_kdf_t k;
    ck_kdf_begin(&k, mnem, (size_t)strlen_(mnem), "mnemonic", 8, 2048);
    while (!ck_kdf_step(&k, 512)) {}
    ck_kdf_result(&k, seed);
    ck_solana_derive(seed, sk, s_pk);        /* m/44'/501'/0'/0' */
    set_address(s_pk);

    ck_wipe(&k, sizeof k); ck_wipe(seed, sizeof seed); ck_wipe(sk, sizeof sk);
    ck_wipe(mnem, sizeof mnem); ck_wipe(idx, sizeof idx);

    quiz_pick();
}

static void make_options(void)
{
    int correct = s_seed[s_qpos[s_q]];
    s_correct_slot = (int)(rnd() % OPT_COUNT);
    int decoy[OPT_COUNT];
    int nd = 0;
    while (nd < OPT_COUNT - 1) {
        int w = (int)(rnd() % (uint32_t)WORDS_N);
        bool bad = false;
        for (int i = 0; i < WORD_COUNT; i++) if (s_seed[i] == w) bad = true;
        for (int i = 0; i < nd; i++) if (decoy[i] == w) bad = true;
        if (!bad) decoy[nd++] = w;
    }
    int di = 0;
    for (int s = 0; s < OPT_COUNT; s++)
        s_opt[s] = (s == s_correct_slot) ? correct : decoy[di++];
}

/* ---------- Small string helpers (no libc) ---------- */

static int put_uint(char *out, uint32_t v)
{
    char tmp[12]; int n = 0, k = 0;
    if (v == 0) { out[0] = '0'; return 1; }
    while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) out[k++] = tmp[--n];
    return k;
}

static int put_str(char *out, const char *s)
{
    int k = 0;
    while (*s) out[k++] = *s++;
    return k;
}

/* ---------- Screens ---------- */

static void build_welcome(lv_obj_t *scr)
{
    make_header(scr, "Checker");
    make_text(scr, "Welcome", &lv_font_montserrat_36, C_TEXT, 92);
    make_text(scr, "Your Solana hardware wallet.", &lv_font_montserrat_16, C_DIM, 148);
    if (!s_has_wallet) {
        make_text(scr, "No wallet on this device yet.", &lv_font_montserrat_16, C_GREEN, 300);
        action_bar(scr, "Create wallet", ACT_CREATE, NULL, 0);
    } else {
        make_text(scr, "Wallet found on this device.", &lv_font_montserrat_16, C_GREEN, 300);
        action_bar(scr, "Unlock", ACT_LOCK, NULL, 0);
    }
}

/*
 * Entropy collection. The SDK offers no hardware random number generator, so the
 * user draws on a touch area: each accepted sample mixes the touch position, the
 * microsecond timer and the accelerometer into a SHA-512 pool. ENTROPY_GOAL
 * samples are required, each at least ENTROPY_MIN_D pixels from the previous one.
 */
static void ent_pad_cb(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active();
    if (!in || s_entropy_n >= ENTROPY_GOAL) return;
    lv_point_t p; lv_indev_get_point(in, &p);
    int32_t dx = p.x - s_last_x, dy = p.y - s_last_y;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    if (dx + dy < ENTROPY_MIN_D) return;
    s_last_x = p.x; s_last_y = p.y;

    int32_t acc[3];
    hb_accel_read_raw(acc);
    ck_pool_add_u32((uint32_t)p.x | ((uint32_t)p.y << 16));
    ck_pool_add_u32(hb_time_uptime_us());
    ck_pool_add(acc, sizeof acc);
    s_entropy_n++;

    int pct = s_entropy_n * 100 / ENTROPY_GOAL;
    progress_pill_set(s_ent_bar, pct);
    if (s_entropy_n >= ENTROPY_GOAL) {
        lv_label_set_text(s_ent_txt, "Creating wallet...");
        lv_obj_set_style_text_color(s_ent_txt, lv_color_hex(C_GREEN), 0);
    } else {
        char t[24];
        lv_snprintf(t, sizeof t, "Randomness %d%%", pct);
        lv_label_set_text(s_ent_txt, t);
    }
}

static void build_entropy(lv_obj_t *scr)
{
    /* Layout, top to bottom: one description, the drawing pad, the progress. */
    make_text(scr, "Draw inside the box with your finger to create your wallet.",
              &lv_font_montserrat_16, C_TEXT, 18);

    lv_obj_t *pad = ab_box(scr, CONTENT_W, 18);
    lv_obj_align(pad, LV_ALIGN_TOP_LEFT, PAD_X, 96);
    lv_obj_set_height(pad, 190);
    lv_obj_add_event_cb(pad, ent_pad_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_t *l = ab_label(pad, "Draw here", &lv_font_montserrat_16);
    lv_obj_set_style_text_color(l, lv_color_hex(C_DIM), 0);

    s_ent_bar = make_progress_pill(scr, 300, "Randomness 0%");
    s_ent_txt = lv_obj_get_child(s_ent_bar, 1);
    action_bar(scr, LV_SYMBOL_LEFT "  Back", ACT_ENTROPY_BACK, NULL, 0);
}

static void build_error(lv_obj_t *scr)
{
    make_header(scr, "Wallet");
    make_text(scr, "Problem", &lv_font_montserrat_28, C_RED, 92);
    make_text(scr, s_errmsg, &lv_font_montserrat_16, C_TEXT, 150);
    if (s_has_wallet || s_file_bad) return;   /* no action: a loaded or damaged wallet file must not be replaced */
    action_bar(scr, "Back", ACT_ERR_BACK, NULL, 0);
}

static void build_intro(lv_obj_t *scr)
{
    make_header(scr, "Create wallet");
    make_text(scr, "Back up your wallet", &lv_font_montserrat_28, C_TEXT, 76);
    make_text(scr, "You will see 12 words, one at a time. Write them down in order.",
              &lv_font_montserrat_16, C_DIM, 150);
    make_info(scr, "Anyone with these words can take your funds.", 262);
    action_bar_confirm(scr, ACT_TO_WELCOME, "Show words", ACT_SHOW_WORDS, false);
}

static void build_word(lv_obj_t *scr)
{
    make_header(scr, "Recovery phrase");
    char cap[24]; int k = put_str(cap, "Word ");
    k += put_uint(cap + k, (uint32_t)(s_word_idx + 1));
    k += put_str(cap + k, " of 12");
    cap[k] = 0;
    make_text(scr, cap, &lv_font_montserrat_16, C_DIM, 84);
    make_text(scr, WORD(s_seed[s_word_idx]), &lv_font_montserrat_36, C_TEXT, 116);
    make_text(scr, "Write it down.", &lv_font_montserrat_16, C_GREEN, 190);
    action_bar_confirm(scr, ACT_PREV,
                       s_word_idx == WORD_COUNT - 1 ? "Continue" : "Next",
                       ACT_NEXT, false);
}

/* All 12 words at once, two columns, numbered. Shown after the last word and before the backup check. */
static void build_review(lv_obj_t *scr)
{
    make_header(scr, "Recovery phrase");
    make_text(scr, "Check that you wrote down all 12 words in order.", &lv_font_montserrat_14, C_DIM, 46);
    for (int i = 0; i < WORD_COUNT; i++) {
        int col = i / (WORD_COUNT / 2), row = i % (WORD_COUNT / 2);
        int x = 12 + col * 112, y = 92 + row * 42;
        char num[4]; int k = put_uint(num, (uint32_t)(i + 1)); num[k] = 0;
        lv_obj_t *n = make_label(scr, num, &lv_font_montserrat_14, C_DIM);
        lv_obj_align(n, LV_ALIGN_TOP_LEFT, x, y + 3);
        lv_obj_t *w = make_label(scr, WORD(s_seed[i]), &lv_font_montserrat_16, C_TEXT);
        lv_obj_align(w, LV_ALIGN_TOP_LEFT, x + 22, y);
    }
    action_bar_confirm(scr, ACT_REVIEW_BACK, "Continue", ACT_REVIEW_OK, false);
}

static void build_verify(lv_obj_t *scr)
{
    make_options();
    make_header(scr, "Check backup");

    char cap[24]; int k = put_str(cap, "Question ");
    k += put_uint(cap + k, (uint32_t)(s_q + 1));
    k += put_str(cap + k, " of 3");
    cap[k] = 0;
    make_text(scr, cap, &lv_font_montserrat_16, C_DIM, 62);

    char title[24]; k = put_str(title, "Select word #");
    k += put_uint(title + k, (uint32_t)(s_qpos[s_q] + 1));
    title[k] = 0;
    make_text(scr, title, &lv_font_montserrat_28, C_TEXT, 96);

    for (int s = 0; s < OPT_COUNT; s++) make_option(scr, s);
    s_err = make_text(scr, s_verify_failed ? "Wrong word. New questions." : "Tap the correct word.",
                      &lv_font_montserrat_16, s_verify_failed ? C_RED : C_DIM, 326);

    action_bar(scr, LV_SYMBOL_LEFT "  Back", ACT_VERIFY_BACK, NULL, 0);
}

static void build_pin(lv_obj_t *scr)
{
    s_pp_busy = false; s_pp_done = false; s_pp_shaking = false;

    /* title */
    s_pp_title = make_label(scr, "", &lv_font_montserrat_14, C_TEXT);
    lv_obj_set_width(s_pp_title, SCR_W - 2 * PAD_X);
    lv_label_set_long_mode(s_pp_title, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_pp_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_pp_title, LV_ALIGN_TOP_MID, 0, PP_Y_TITLE);

    /* dots */
    s_pp_row = lv_obj_create(scr);
    lv_obj_remove_style_all(s_pp_row);
    lv_obj_set_size(s_pp_row, PP_DOTS_W, PP_DOT + 4);
    lv_obj_align(s_pp_row, LV_ALIGN_TOP_MID, 0, PP_Y_DOTS);
    lv_obj_clear_flag(s_pp_row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_pp_row, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < s_pin_n; i++) {
        lv_obj_t *d = lv_obj_create(s_pp_row);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, PP_DOT, PP_DOT);
        lv_obj_set_pos(d, i * PP_DOT_STEP, 2);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(d, 2, 0);
        lv_obj_set_style_border_color(d, lv_color_hex(C_TEXT), 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(C_TEXT), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_SCROLLABLE);
        s_dots[i] = d;
    }

    /* 3x4 grid: digits only, divider lines only between cells */
    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, PP_GRID_W, PP_GRID_H);
    lv_obj_align(grid, LV_ALIGN_TOP_MID, 0, PP_Y_GRID);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);

    for (int c = 1; c < 3; c++) pp_line(grid, c * PP_CELL_W, 0, 1, PP_GRID_H);
    for (int r = 1; r < 4; r++) pp_line(grid, 0, r * PP_CELL_H, PP_GRID_W, 1);

    static const char *const nums[10] = {"0","1","2","3","4","5","6","7","8","9"};
    for (int n = 1; n <= 9; n++)
        pp_key(grid, (n - 1) % 3, (n - 1) / 3, nums[n], n, &lv_font_montserrat_36);
    pp_key(grid, 1, 3, nums[0], 0, &lv_font_montserrat_36);
    lv_obj_t *aux = pp_key(grid, 2, 3, "", 10, &lv_font_montserrat_14);
    s_pp_aux = lv_obj_get_child(aux, 0);

    pp_title_refresh();
    pp_refresh();
}

static void build_creating(lv_obj_t *scr)
{
    make_header(scr, "Wallet");
    make_text(scr, s_busy_mode == 2 ? "Signing" : s_busy_mode == 4 ? "Changing PIN" : s_busy_mode ? "Unlocking" : "Encrypting", &lv_font_montserrat_28, C_TEXT, 92);
    const char *sub = (s_busy_mode && s_busy_mode != 4) ? "Checking your PIN." : "Protecting it with your PIN.";
    make_text(scr, sub, &lv_font_montserrat_16, C_DIM, 130);       /* right under the title */
    int pill_y = 130 + (strlen_(sub) > 22 ? 2 : 1) * 20 + 14;      /* loading pill below it; 16px text wraps after ~22 chars */

    s_bar = make_progress_pill(scr, pill_y, s_busy_mode == 2 ? "Signing..." : s_busy_mode == 4 ? "Encrypting..." : s_busy_mode ? "Unlocking..." : "Encrypting...");
    s_gen_start_ms = hb_time_uptime_ms();
    s_kdf_started = false;
}

/* ---------- Settings ---------- */

#define SET_CARD_BG    0x1F1F22   /* lighter cards */
#define SET_CARD_BORDER 0x2E2E32  /* separators inside cards */

/* 3 horizontal dots for the contextual button of the Settings action bar */
static void icon_dots(lv_obj_t *box)
{
    for (int i = 0; i < 3; i++) {
        lv_obj_t *d = lv_obj_create(box);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 4, 4);
        lv_obj_align(d, LV_ALIGN_CENTER, (i - 1) * 8, 0);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(d, lv_color_white(), 0);
    }
}

/*
 * Device page toggle icon, showing which history is listed:
 * battery (green) = iPod sessions, refresh (blue) = desktop syncs.
 */
static void icon_dev_ipod(lv_obj_t *box) { lv_obj_t *l = make_label(box, LV_SYMBOL_BATTERY_FULL, &lv_font_montserrat_24, C_GREEN); lv_obj_center(l); }
static void icon_dev_sync(lv_obj_t *box) { lv_obj_t *l = make_label(box, LV_SYMBOL_REFRESH, &lv_font_montserrat_24, C_BLUE); lv_obj_center(l); }

/* Rounded card used by Settings and by the Info pages */
static lv_obj_t *make_card(lv_obj_t *parent, int y, int h)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, CONTENT_W, h);
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, PAD_X, y);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(SET_CARD_BG), 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_border_opa(c, LV_OPA_10, 0);   /* almost invisible outline */
    return c;
}

/* Settings card: icon + title + short subtitle + chevron (tappable) */
static void settings_card(lv_obj_t *scr, int y, const char *icon, const char *title,
                          const char *sub, int act)
{
    lv_obj_t *c = make_card(scr, y, 62);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(c, lv_color_hex(AB_BG), LV_STATE_PRESSED);
    lv_obj_add_event_cb(c, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)act);

    int tx = 50;                                      /* text a bit further from the icon */
    if (icon && !icon[0]) {                           /* "" = no icon: text starts at the left edge */
        tx = 16;
    } else if (icon) {
        lv_obj_t *ic = make_label(c, icon, &lv_font_montserrat_20, C_TEXT);
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
        lv_obj_clear_flag(ic, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_t *ic = icon_info_circle(c, 22);
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
    }

    lv_obj_t *t = make_label(c, title, &lv_font_montserrat_16, C_TEXT);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, tx, 11);
    lv_obj_t *s = make_label(c, sub, &lv_font_montserrat_14, C_DIM);
    lv_obj_set_width(s, tx == 16 ? 150 : 120);
    lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    lv_obj_align(s, LV_ALIGN_TOP_LEFT, tx, 33);

    lv_obj_t *r = make_label(c, LV_SYMBOL_RIGHT, &lv_font_montserrat_14, C_DIM);
    lv_obj_align(r, LV_ALIGN_RIGHT_MID, -12, 0);
}

/* Row of the "..." sheet */
static void menu_row(lv_obj_t *sheet, int y, const char *text, int act, uint32_t color, int icon)
{
    lv_obj_t *b = lv_button_create(sheet);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, CONTENT_W - 2, 46);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, y);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, lv_color_hex(AB_BG), LV_STATE_PRESSED);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_add_event_cb(b, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)act);
    lv_obj_t *ic = icon == 1 ? icon_clock(b, 20, color) : icon == 2 ? icon_lock(b, 20, color) : NULL;
    if (ic) lv_obj_align(ic, LV_ALIGN_LEFT_MID, 16, 0);
    lv_obj_t *l = make_label(b, text, &lv_font_montserrat_16, color);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, ic ? 48 : 16, 0);
}

static void build_settings(lv_obj_t *scr)
{
    make_header(scr, "Settings");
    settings_card(scr,  56, LV_SYMBOL_EYE_CLOSE,     "Security", "PIN, wallet",      ACT_INFO_PIN);
    settings_card(scr, 126, LV_SYMBOL_BATTERY_FULL,  "Device",   "Sessions, files",  ACT_INFO_DEVICE);
    settings_card(scr, 196, LV_SYMBOL_WIFI,          "Sync",     "Link, QR code",    ACT_INFO_DESKTOP);
    settings_card(scr, 266, NULL,                    "About",    "Version, keys",    ACT_INFO_ABOUT);

    if (s_menu_open) {
        /* scrim: tap outside closes the sheet */
        lv_obj_t *sc = lv_obj_create(scr);
        lv_obj_remove_style_all(sc);
        lv_obj_set_size(sc, SCR_W, SCR_H);
        lv_obj_clear_flag(sc, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(sc, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_opa(sc, LV_OPA_60, 0);
        lv_obj_set_style_bg_color(sc, lv_color_black(), 0);
        lv_obj_add_event_cb(sc, on_btn, LV_EVENT_CLICKED, (void *)(uintptr_t)ACT_MENU);

        int h = 2 * 46 + 12;
        lv_obj_t *sh = make_card(scr, SCR_H - AB_BOTTOM - AB_H - 10 - h, h);
        lv_obj_t *in = lv_obj_create(sh);
        lv_obj_remove_style_all(in);
        lv_obj_set_size(in, CONTENT_W - 2, h - 2);
        lv_obj_align(in, LV_ALIGN_TOP_LEFT, 0, 5);
        lv_obj_clear_flag(in, LV_OBJ_FLAG_SCROLLABLE);
        menu_row(in, 0,  "Activity",    ACT_INFO_DIAG, C_TEXT, 1);
        menu_row(in, 46, "Lock wallet", ACT_LOCK,      C_RED,  2);
    }

    /* [ Back (wide) ][ ... (1:1 contextual) ] */
    action_bar(scr, LV_SYMBOL_LEFT "  Back", ACT_BACK_WALLET, icon_dots, ACT_MENU);
}

/* Info card: rows of dim label over white value, with hairline separators */
#define INFO_ROW_H 52
static lv_obj_t *s_info_card;
static int s_info_n;

static void info_card_begin_x(lv_obj_t *p, int *y, int rows, int gap)
{
    s_info_card = make_card(p, *y, rows * INFO_ROW_H + 4);
    s_info_n = 0;
    *y += rows * INFO_ROW_H + 4 + gap;
}

static void info_card_begin(lv_obj_t *p, int *y, int rows) { info_card_begin_x(p, y, rows, 12); }

static lv_obj_t *info_row(lv_obj_t *scr, int *y, const char *label, const char *value)
{
    (void)scr; (void)y;
    int ry = 4 + s_info_n * INFO_ROW_H;
    if (s_info_n > 0) {
        lv_obj_t *ln = lv_obj_create(s_info_card);
        lv_obj_remove_style_all(ln);
        lv_obj_set_size(ln, CONTENT_W - 32, 1);
        lv_obj_align(ln, LV_ALIGN_TOP_LEFT, 14, ry - 1);
        lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(ln, lv_color_hex(SET_CARD_BORDER), 0);
    }
    lv_obj_t *l = make_label(s_info_card, label, &lv_font_montserrat_14, C_DIM);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 14, ry + 5);
    lv_obj_t *v = make_label(s_info_card, value, &lv_font_montserrat_16, C_TEXT);
    lv_obj_set_width(v, CONTENT_W - 30);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_align(v, LV_ALIGN_TOP_LEFT, 14, ry + 24);
    s_info_n++;
    return v;
}

static void fmt_uptime(uint32_t ms, char *out, int n)
{
    uint32_t s = ms / 1000u, m = s / 60u, h = m / 60u;
    if (h) lv_snprintf(out, n, "%luh %lum %lus", (unsigned long)h, (unsigned long)(m % 60u), (unsigned long)(s % 60u));
    else   lv_snprintf(out, n, "%lum %lus", (unsigned long)m, (unsigned long)(s % 60u));
}

static void fmt_bytes(uint32_t b, char *out, int n)
{
    if (b < 1024u) lv_snprintf(out, n, "%lu B", (unsigned long)b);
    else           lv_snprintf(out, n, "%lu.%lu KB", (unsigned long)(b / 1024u), (unsigned long)((b % 1024u) * 10u / 1024u));
}

static void diag_set(int i, const char *t)
{
    if (s_diag_val[i]) lv_label_set_text(s_diag_val[i], t);
}

static void diag_update(void)
{
    if (!s_diag_val[0]) return;
    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    uint32_t used = (uint32_t)(mon.total_size - mon.free_size);
    char t[48];
    lv_snprintf(t, sizeof t, "%lu of %lu KB", (unsigned long)(mon.free_size / 1024u), (unsigned long)(mon.total_size / 1024u));
    diag_set(0, t);
    lv_snprintf(t, sizeof t, "%lu KB (%u%%)", (unsigned long)(used / 1024u), (unsigned)mon.used_pct);
    diag_set(1, t);
    uint32_t fb = hb_fs_size(WALLET_PATH) + hb_fs_size(PIN_PATH) + hb_fs_size(BAL_PATH) + hb_fs_size(LOG_PATH);
    fmt_bytes(fb, t, sizeof t);
    diag_set(2, t);
    lv_snprintf(t, sizeof t, "%lu", (unsigned long)s_st_unlock);
    diag_set(3, t);
    lv_snprintf(t, sizeof t, "%lu", (unsigned long)s_st_badpin);
    diag_set(4, t);
    if (s_diag_val[4]) lv_obj_set_style_text_color(s_diag_val[4], lv_color_hex(s_st_badpin ? C_RED : C_TEXT), 0);
    lv_snprintf(t, sizeof t, "%lu / %lu", (unsigned long)s_st_signed, (unsigned long)s_st_refused);
    diag_set(5, t);
    lv_snprintf(t, sizeof t, "%lu", (unsigned long)s_st_opens);
    diag_set(6, t);
    fmt_uptime(hb_time_uptime_ms(), t, sizeof t);
    diag_set(7, t);
}

/* "5m ago" from two local-seconds values (device clock vs computer clock, same base) */
static void fmt_ago(uint32_t now, uint32_t then, char *out, int n)
{
    uint32_t d = (now > then) ? now - then : 0;
    if (d < 60u)          lv_snprintf(out, n, "just now");
    else if (d < 3600u)   lv_snprintf(out, n, "%lum ago", (unsigned long)(d / 60u));
    else if (d < 86400u)  lv_snprintf(out, n, "%luh ago", (unsigned long)(d / 3600u));
    else                  lv_snprintf(out, n, "%lud ago", (unsigned long)(d / 86400u));
}

/*
 * Session card: date and duration, then start and end times.
 * App sessions use the iPod clock; sync sessions use the computer's clock.
 * end_lbl is "End" for a closed session and "Last" for an open sync, where the
 * end time is the latest contact from the desktop.
 */
static void session_card(lv_obj_t *p, int y, uint32_t w, uint32_t dur, const char *end_lbl, uint32_t dur_col)
{
    lv_obj_t *c = make_card(p, y, 58);
    char a[40], b[24], e[24], d[24], t[64];
    fmt_dur(dur, d, sizeof d);
    if (w) { fmt_date(w, a, sizeof a); fmt_hm(w, b, sizeof b); fmt_hm(w + dur, e, sizeof e); }
    else   { lv_snprintf(a, sizeof a, "Date unknown"); }
    lv_obj_t *l1 = make_label(c, a, &lv_font_montserrat_16, C_TEXT);
    lv_obj_align(l1, LV_ALIGN_TOP_LEFT, 14, 8);
    lv_obj_t *l2 = make_label(c, d, &lv_font_montserrat_14, dur_col);
    lv_obj_align(l2, LV_ALIGN_TOP_RIGHT, -14, 10);
    if (w) lv_snprintf(t, sizeof t, "Start %s   %s %s", b, end_lbl, e);
    else   lv_snprintf(t, sizeof t, "Device clock not set");
    lv_obj_t *l3 = make_label(c, t, &lv_font_montserrat_14, C_DIM);
    lv_obj_align(l3, LV_ALIGN_TOP_LEFT, 14, 33);
}

/* Desktop app download card: QR code, short explanation and address. Shared by Sync and onboarding. */
static void build_sync_promo(lv_obj_t *scr)
{
    if (!s_qr_site_n && qrcodegen_encodeText(SYNC_URL, s_qr_tmp, s_qr_site, qrcodegen_Ecc_MEDIUM,
                                             1, 4, qrcodegen_Mask_AUTO, true))
        s_qr_site_n = qrcodegen_getSize(s_qr_site);
    make_qr_static(scr, (SCR_W - 150) / 2, 48, 150, &s_src_site);
    lv_obj_t *dl = make_text(scr, "Download Now", &lv_font_montserrat_20, C_TEXT, 208);
    lv_obj_set_style_text_align(dl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *ds = make_text(scr, "Use the desktop app to sign transactions, send them to the network and receive your updated wallet balance.",
                             &lv_font_montserrat_14, C_DIM, 238);
    lv_obj_set_style_text_align(ds, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *dom = make_text(scr, "cchecker.xyz/nanoapp", &lv_font_montserrat_16, C_TEXT, 336);   /* one line, always; sits just above the action bar */
    lv_obj_set_style_text_align(dom, LV_TEXT_ALIGN_CENTER, 0);
}

static void build_info(lv_obj_t *scr)
{
    int y = 56;
    char t[64];
    for (int i = 0; i < 10; i++) s_diag_val[i] = NULL;

    /* Card pages scroll vertically between the title and the action bar.
     * Inside this area, y is relative to its top edge. */
    lv_obj_t *p = scr;
    if (s_info_page != INFO_DESKTOP && s_info_page != INFO_USB) {
        p = lv_obj_create(scr);
        lv_obj_remove_style_all(p);
        lv_obj_set_size(p, SCR_W, SCR_H - 48);          /* runs down to the screen edge: content scrolls under the action bar */
        lv_obj_align(p, LV_ALIGN_TOP_LEFT, 0, 48);
        lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(p, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_OFF);
        y = 8;
    }

    switch (s_info_page) {
    case INFO_PIN: {
        make_header(scr, "Security");
        char a[24]; int n = strlen_(s_addr_raw), j = 0;
        for (int i = 0; i < 6 && i < n; i++) a[j++] = s_addr_raw[i];
        a[j++] = '.'; a[j++] = '.'; a[j++] = '.';
        for (int i = (n > 6 ? n - 6 : 0); i < n; i++) a[j++] = s_addr_raw[i];
        a[j] = 0;
        info_card_begin(p, &y, 5);
        info_row(p, &y, "Address", a);
        info_row(p, &y, "Account", "m/44'/501'/0'/0'");
        lv_snprintf(t, sizeof t, "%d digits", s_pin_n);
        info_row(p, &y, "PIN", t);
        info_row(p, &y, "Wallet file", "Encrypted");
        info_row(p, &y, "Key in RAM", "Only to sign");
        settings_card(p, y, LV_SYMBOL_EDIT, "Change PIN", s_chg_msg ? s_chg_msg : "4 or 6 digits", ACT_CHANGE_PIN);
        s_chg_msg = NULL;
        y += 62;
        break; }
    case INFO_DEVICE:
        make_header(scr, "Device");
        info_card_begin_x(p, &y, 2, 14);
        lv_snprintf(t, sizeof t, "%d bytes", (int)CK_WALLET_SIZE);
        info_row(p, &y, "Wallet file size", t);
        /* Last synced: end of the newest desktop session and the time elapsed since */
        { char ls[40], ag[16]; ag[0] = 0;
          if (ck_sync_count() > 0) {
              const ck_sync_t *sy = ck_sync_get(0);
              char da[24], hm[12]; uint32_t now = rtc_secs();
              fmt_date(sy->end, da, sizeof da); fmt_hm(sy->end, hm, sizeof hm);
              lv_snprintf(ls, sizeof ls, "%s %s", da, hm);
              if (now) fmt_ago(now, sy->end, ag, sizeof ag);
          } else lv_snprintf(ls, sizeof ls, "Never");
          info_row(p, &y, "Last synced", ls);
          if (ag[0]) {                                   /* "5m ago" at the right of the row label (screen is only 208 px wide) */
              lv_obj_t *al = make_label(s_info_card, ag, &lv_font_montserrat_14, C_BLUE);
              lv_obj_align(al, LV_ALIGN_TOP_RIGHT, -14, 4 + (s_info_n - 1) * INFO_ROW_H + 5);
          } }
        if (!s_dev_sync) {
            /* sessions opened on the iPod (device clock) */
            make_text(p, "Opened on iPod", &lv_font_montserrat_14, C_DIM, y);
            y += 24;
            { int shown = 0;
              for (int i = 0; i < LOG_SESS_N && i < 3; i++) {
                  if (!s_sess_wall[i] && !s_sess_dur[i] && i >= (int)s_st_opens) break;
                  session_card(p, y, s_sess_wall[i], s_sess_dur[i], "End", C_GREEN); y += 58 + 8; shown++;
              }
              if (!shown) { make_text(p, "No sessions yet.", &lv_font_montserrat_14, C_DIM, y); y += 30; } }
        } else {
            /* sessions reported by the desktop app (computer clock) */
            make_text(p, "Synced with desktop", &lv_font_montserrat_14, C_DIM, y);
            y += 24;
            { int shown = 0;
              for (int i = 0; i < ck_sync_count() && i < 3; i++) {
                  const ck_sync_t *sy = ck_sync_get(i);
                  session_card(p, y, sy->start, sy->end - sy->start, sy->closed ? "End" : "Last", C_BLUE); y += 58 + 8; shown++;
              }
              if (!shown) { make_text(p, "No sync yet.", &lv_font_montserrat_14, C_DIM, y); y += 30; } }
        }
        break;
    case INFO_USB:
    case INFO_DESKTOP: {
        make_header(scr, "Sync");
        s_sync_conn = ck_usb_cable();
        if (s_sync_conn) {
            /* cable detected: show the connection status */
            make_text(scr, "Status", &lv_font_montserrat_16, C_DIM, 56);
            make_text(scr, "Connected", &lv_font_montserrat_36, C_GREEN, 80);
            make_text(scr, "Linked to the computer", &lv_font_montserrat_14, C_DIM, 128);
            draw_lightning_cable(scr, (SCR_W - 64) / 2, 172, SCR_H - AB_BOTTOM - AB_H + 12);
            break;
        }
        build_sync_promo(scr);
        break; }
    case INFO_ABOUT:
        make_header(scr, "About");
        info_card_begin(p, &y, 5);
        info_row(p, &y, "App", "Checker Nano");
        info_row(p, &y, "Version", CK_VERSION_TXT);
        info_row(p, &y, "Build", CK_BUILD_TXT);
        info_row(p, &y, "Keys", "BIP39, SLIP-0010");
        info_row(p, &y, "PIN protection", "PBKDF2, ChaCha20");
        break;
    case INFO_DIAG:
        make_header(scr, "Activity");
        info_card_begin(p, &y, 3);
        s_diag_val[0] = info_row(p, &y, "RAM available", "");
        s_diag_val[1] = info_row(p, &y, "App memory used", "");
        s_diag_val[2] = info_row(p, &y, "App data stored", "");
        info_card_begin(p, &y, 5);
        s_diag_val[3] = info_row(p, &y, "Unlocks", "");
        s_diag_val[4] = info_row(p, &y, "Wrong PINs", "");
        s_diag_val[5] = info_row(p, &y, "Signed / refused", "");
        s_diag_val[6] = info_row(p, &y, "App sessions", "");
        s_diag_val[7] = info_row(p, &y, "App open for", "");
        diag_update();
        s_diag_ms = hb_time_uptime_ms();
        break;
    }
    if (p != scr && y > 300) {                         /* long page: leave room so the last box clears the action bar */
        lv_obj_t *sp = lv_obj_create(p);
        lv_obj_remove_style_all(sp);
        lv_obj_set_size(sp, 1, 1);
        lv_obj_clear_flag(sp, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(sp, LV_ALIGN_TOP_LEFT, 0, y + 88);
    }
    if (s_info_page == INFO_DEVICE) action_bar(scr, LV_SYMBOL_LEFT "  Back", ACT_BACK_SETTINGS, s_dev_sync ? icon_dev_sync : icon_dev_ipod, ACT_DEV_TOGGLE);
    else                            action_bar(scr, LV_SYMBOL_LEFT "  Back", ACT_BACK_SETTINGS, NULL, 0);
}

/* First-run introduction. Shown once; "Let's start" on the last page records completion. */
static void build_onboard(lv_obj_t *scr)
{
    switch (s_onb_page) {
    case 0:
        make_text(scr, "Welcome to\nChecker Nano 7", &lv_font_montserrat_24, C_TEXT, 30);
        make_text(scr, "A concept, test and fun project. It does not aim to be a 100% secure hardware wallet.",
                  &lv_font_montserrat_14, C_DIM, 104);
        make_info(scr, "Deposit only small amounts you can afford to lose. Do not use it as a real hardware wallet.", 206);
        action_bar(scr, "Continue", ACT_ONB_NEXT, NULL, 0);
        break;
    case 1:
        make_header(scr, "How it works");
        build_sync_promo(scr);
        action_bar_confirm(scr, ACT_ONB_PREV, "Continue", ACT_ONB_NEXT, false);
        break;
    default:
        make_text(scr, "All set", &lv_font_montserrat_28, C_TEXT, 76);
        make_text(scr, "Use the desktop app to send the transactions you want signed to this wallet, and to refresh the wallet balance on your iPod.",
                  &lv_font_montserrat_16, C_DIM, 124);
        action_bar_confirm(scr, ACT_ONB_PREV, "Let's start", ACT_ONB_DONE, true);
        break;
    }
}

/* Change PIN, step 2: choose a 4 or 6 digit PIN */
static void build_pinlen(lv_obj_t *scr)
{
    make_header(scr, "Change PIN");
    make_text(scr, "Choose the length of your new PIN.", &lv_font_montserrat_16, C_TEXT, 56);
    settings_card(scr, 120, "", "4 digits", "Faster to enter", ACT_PINLEN4);
    settings_card(scr, 190, "", "6 digits", "More secure",    ACT_PINLEN6);
    action_bar(scr, LV_SYMBOL_LEFT "  Cancel", ACT_PINLEN_BACK, NULL, 0);
}

static void build_wallet(lv_obj_t *scr)
{
    make_header_settings(scr, "Wallet");

    make_text(scr, "Balance", &lv_font_montserrat_16, C_DIM, 76);
    s_bal_lbl = make_text(scr, "0.00 SOL", &lv_font_montserrat_36, C_TEXT, 100);
    /* "approx equal" sign: Montserrat has no U+2248, so it is two stacked "~" */
    s_usd_ap1 = make_label(scr, "~", &lv_font_montserrat_14, C_DIM); lv_obj_align(s_usd_ap1, LV_ALIGN_TOP_LEFT, PAD_X + 1, 141);
    s_usd_ap2 = make_label(scr, "~", &lv_font_montserrat_14, C_DIM); lv_obj_align(s_usd_ap2, LV_ALIGN_TOP_LEFT, PAD_X + 1, 145);
    s_usd_lbl = make_text(scr, "", &lv_font_montserrat_14, C_DIM, 142);
    lv_obj_set_width(s_usd_lbl, CONTENT_W - 18); lv_obj_align(s_usd_lbl, LV_ALIGN_TOP_LEFT, PAD_X + 18, 142);
    s_bal_dirty = true;

    make_text(scr, "Address", &lv_font_montserrat_16, C_DIM, 184);
    make_text(scr, s_addr_disp, &lv_font_montserrat_16, C_TEXT, 210);

    /* [ Lock (wide) ][ QR (1:1 contextual) ] */
    lv_obj_t *lk = action_bar(scr, "Lock", ACT_LOCK, icon_qr, ACT_DEPOSIT);
    lv_obj_t *lt = lv_obj_get_child(lk, 0);              /* the "Lock" label: shift right to make room for the padlock */
    if (lt) lv_obj_align(lt, LV_ALIGN_CENTER, 13, 0);
    lv_obj_t *pl = icon_lock(lk, 16, C_TEXT);
    lv_obj_align(pl, LV_ALIGN_CENTER, -22, 0);
}

static void build_deposit(lv_obj_t *scr)
{
    if (s_zoom) {
        /* Full-screen white card: maximum contrast for scanning. Tap to close. */
        make_qr_card(scr, 0, 0, SCR_W, SCR_H);
        return;
    }
    make_header(scr, "Deposit");
    make_qr_card(scr, PAD_X, 56, CONTENT_W, CONTENT_W);
    make_text(scr, "Address", &lv_font_montserrat_16, C_DIM, 282);      /* same label as the Wallet screen, close to the address */
    make_text(scr, s_addr_disp, &lv_font_montserrat_14, C_TEXT, 304);
    action_bar(scr, LV_SYMBOL_LEFT "  Back", ACT_BACK_WALLET, NULL, 0);
}

/* ---------- Signing screens ---------- */

static void group4(const char *in, char *out, int per_line)
{
    int n = 0, d = 0;
    while (in[n]) {
        out[d++] = in[n];
        if ((n & 3) == 3 && in[n + 1]) out[d++] = (((n >> 2) % per_line) == per_line - 1) ? '\n' : ' ';
        n++;
    }
    out[d] = 0;
}

static void build_sign(lv_obj_t *scr)
{
    make_header(scr, "Send");
    make_text(scr, "Amount", &lv_font_montserrat_14, C_DIM, 56);
    make_text(scr, s_amt_txt, &lv_font_montserrat_24, C_TEXT, 74);
    /* Montserrat 24 fits about 14 chars per line: push the rest down if the amount wraps */
    int y = 74 + ((int)strlen_(s_amt_txt) > 14 ? 2 : 1) * 28 + 8;
    make_text(scr, "Fee", &lv_font_montserrat_14, C_DIM, y);
    make_text(scr, s_fee_txt, &lv_font_montserrat_16, s_fee_have ? C_TEXT : C_DIM, y + 18);
    y += 18 + 22 + 8;
    make_text(scr, s_tx_info.n_spl && !s_tx_info.spl_to_is_owner ? "To (token account)" : "To",
              &lv_font_montserrat_14, C_DIM, y);
    make_text(scr, s_to_disp, &lv_font_montserrat_16, C_TEXT, y + 18);
    y += 18 + 3 * 20 + 8;                       /* address is at most 3 lines of 4 groups */
    if (s_tx_info.spl_has_mint) {
        make_text(scr, "Token mint", &lv_font_montserrat_14, C_DIM, y);
        make_text(scr, s_mint_disp, &lv_font_montserrat_14, C_TEXT, y + 18);
        y += 40;
    }
    if (s_tx_info.creates_ata) {
        make_text(scr, "Creates the recipient\ntoken account.", &lv_font_montserrat_14, C_DIM, y);
        y += 34;
    }
    /* hint sits 10 px above the action bar, bottom-aligned; skipped when the content reaches it */
    if (y <= 322) {
        lv_obj_t *hint = make_text(scr, "Check it matches your\ncomputer, then confirm.", &lv_font_montserrat_14, C_DIM, 0);
        lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, PAD_X, -(AB_BOTTOM + AB_H + 10));
    }
    action_bar(scr, "Reject", ACT_SIGN_REJECT, icon_check, ACT_SIGN_OK);
}

static void build_signwait(lv_obj_t *scr)
{
    make_header(scr, "Send");
    make_text(scr, "Status on-chain", &lv_font_montserrat_14, C_DIM, 60);
    make_text(scr, "Signed", &lv_font_montserrat_28, C_GREEN, 78);
}

static void build_signdone(lv_obj_t *scr)
{
    make_header(scr, "Send");
    if (s_res_status == 0) make_text(scr, "Sent", &lv_font_montserrat_28, C_GREEN, 76);
    else if (s_res_status == 2) make_text(scr, "Unknown", &lv_font_montserrat_28, PP_ORANGE, 76);
    else make_text(scr, "Failed", &lv_font_montserrat_28, C_RED, 76);
    make_text(scr, s_res_msg, &lv_font_montserrat_16, C_TEXT, 124);
    if (s_res_sig_disp[0]) {
        make_text(scr, "Transaction ID", &lv_font_montserrat_14, C_DIM, 190);
        make_text(scr, s_res_sig_disp, &lv_font_montserrat_14, C_TEXT, 208);
    }
    action_bar(scr, "Done", ACT_SIGN_DONE, NULL, 0);
}

/*
 * Screen switching. Screens are rebuilt only from the frame callback, never from
 * inside an event handler, so that deleting LVGL objects is safe.
 */

static void balance_refresh(void);

static void show(screen_id_t id)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    switch (id) {
    case SCR_WELCOME:  build_welcome(scr);  break;
    case SCR_ENTROPY:  build_entropy(scr); break;
    case SCR_INTRO:    build_intro(scr); break;
    case SCR_WORD:     build_word(scr);     break;
    case SCR_REVIEW:   build_review(scr);   break;
    case SCR_VERIFY:   build_verify(scr);   break;
    case SCR_PIN:      build_pin(scr);      break;
    case SCR_CREATING: build_creating(scr); break;
    case SCR_WALLET:   build_wallet(scr);   break;
    case SCR_DEPOSIT:  build_deposit(scr);  break;
    case SCR_ERROR:    build_error(scr);    break;
    case SCR_SIGN:     build_sign(scr);     break;
    case SCR_SIGNWAIT: build_signwait(scr); break;
    case SCR_SIGNDONE: build_signdone(scr); break;
    case SCR_SETTINGS: build_settings(scr); break;
    case SCR_INFO:     build_info(scr);     break;
    case SCR_PINLEN:   build_pinlen(scr);   break;
    case SCR_ONBOARD:  build_onboard(scr);  break;
    default: break;
    }
    s_cur = id;
    if (id == SCR_WALLET) balance_refresh();   /* fill balance before the first frame: no placeholder flash */
}

static void wipe_pin(void)
{
    for (int i = 0; i <= PIN_LEN; i++) { s_pin[i] = 0; s_pin_first[i] = 0; }
    s_pin_len = 0;
}

static void wipe_secrets(void)
{
    ck_wipe(s_ent, sizeof s_ent);
    ck_wipe(&s_kdf, sizeof s_kdf);
    ck_wipe(s_seed, sizeof s_seed);
    ck_wipe(s_opt, sizeof s_opt);
    s_kdf_started = false;
    wipe_pin();
}

/* leave the change-PIN flow without touching the wallet */
static void abort_change(void)
{
    wipe_secrets();
    s_pin_n = s_old_n; s_chg = false; s_pin_stage = 2; s_pin_mismatch = false;
    s_info_page = INFO_PIN; s_cur = SCR_NONE; s_next = SCR_INFO;
}

static bool write_pin_n(int n)
{
    uint8_t b = (uint8_t)n, c = 0;
    if (!hb_fs_write(PIN_PATH, &b, 1)) return false;
    return hb_fs_read(PIN_PATH, &c, 1) == 1 && c == b;
}

/* Writes s_file, reads it back and checks that it decrypts to s_ent */
static bool save_wallet(const uint8_t key[32])
{
    uint8_t chk[CK_WALLET_SIZE], back[CK_ENT_BYTES];
    ensure_dir();
    if (!hb_fs_write(WALLET_PATH, s_file, CK_WALLET_SIZE)) return false;
    if (hb_fs_read(WALLET_PATH, chk, CK_WALLET_SIZE) != CK_WALLET_SIZE) return false;
    for (int i = 0; i < CK_WALLET_SIZE; i++) if (chk[i] != s_file[i]) return false;
    if (!ck_wallet_open(chk, key, back)) return false;
    for (int i = 0; i < CK_ENT_BYTES; i++) if (back[i] != s_ent[i]) { ck_wipe(back, sizeof back); return false; }
    ck_wipe(back, sizeof back);
    return true;
}

static void sign_now(const uint8_t k64[64]);

/* True when the entropy buffer holds only zeros, i.e. it was wiped or never filled. */
static bool ent_is_zero(void)
{
    uint8_t acc = 0;
    for (int i = 0; i < CK_ENT_BYTES; i++) acc |= s_ent[i];
    return acc == 0;
}

/* Completes the operation selected by s_busy_mode once the PIN key is derived. */
static void kdf_finished(void)
{
    uint8_t k64[64];
    ck_kdf_result(&s_kdf, k64);
    ck_wipe(&s_kdf, sizeof s_kdf);
    s_kdf_started = false;

    if (s_busy_mode == 3) {                           /* change PIN, step 1: verify the current PIN; the entropy stays in RAM for re-encryption */
        bool ok = ck_wallet_open(s_file, k64, s_ent) != 0;
        ck_wipe(k64, sizeof k64);
        wipe_pin();
        if (ok) { lock_reset(); s_pin_mismatch = false; s_next = SCR_PINLEN; }
        else    { ck_wipe(s_ent, sizeof s_ent); (void)lock_fail(); s_pin_stage = 2; s_pin_mismatch = true; s_st_badpin++; log_save(); s_next = SCR_PIN; }
    } else if (s_busy_mode == 4) {                    /* change PIN, step 3: re-encrypt under the new PIN */
        bool ok = !ent_is_zero();                     /* never seal a wiped entropy buffer */
        if (ok) {
            ck_wallet_seal(s_file, k64, s_ent);
            ok = save_wallet(k64) && write_pin_n(s_pin_n);
        }
        ck_wipe(k64, sizeof k64);
        if (!ok) {                                    /* roll back so that the old PIN keeps working */
            for (int i = 0; i < CK_WALLET_SIZE; i++) s_file[i] = s_file_bak[i];
            hb_fs_write(WALLET_PATH, s_file, CK_WALLET_SIZE);
            s_pin_n = s_old_n; write_pin_n(s_pin_n);
        }
        for (int i = 0; i < CK_WALLET_SIZE; i++) s_file_bak[i] = 0;
        wipe_secrets();
        s_chg = false; s_pin_stage = 2; s_pin_mismatch = false;
        s_chg_msg = ok ? "PIN changed" : "Failed, old PIN kept";
        s_info_page = INFO_PIN; s_next = SCR_INFO;
    } else if (s_busy_mode == 0) {                    /* create: encrypt + save */
        bool ok = !ent_is_zero();                     /* never seal a wiped entropy buffer */
        if (ok) {
            ck_wallet_seal(s_file, k64, s_ent);
            ok = save_wallet(k64);
        }
        ck_wipe(k64, sizeof k64);
        wipe_secrets();                               /* phrase + PIN leave RAM */
        if (ok) {
            s_has_wallet = true;
            lock_reset();                             /* a new wallet starts with a clean attempt counter */
            s_next = SCR_WALLET;
        } else {
            /* the phrase has already been wiped from RAM */
            s_has_wallet = false;
            s_errmsg = "Could not save the\nwallet. Nothing was\nstored. Start over.";
            s_next = SCR_ERROR;
        }
    } else if (s_busy_mode == 2) {                    /* sign the accepted transaction */
        sign_now(k64);
        ck_wipe(k64, sizeof k64);
    } else {                                          /* unlock: PIN check */
        uint8_t ent[CK_ENT_BYTES];
        bool ok = ck_wallet_open(s_file, k64, ent) != 0;
        ck_wipe(k64, sizeof k64); ck_wipe(ent, sizeof ent);
        wipe_pin();
        if (ok) {
            set_address(s_file + 40);
            lock_reset();
            s_pin_mismatch = false;
            s_st_unlock++; log_save();
            s_next = SCR_WALLET;
        } else {
            (void)lock_fail();
            s_pin_stage = 2; s_pin_mismatch = true;
            s_st_badpin++; log_save();
            s_next = SCR_PIN;
        }
    }
}

/* ---------- Desktop link ---------- */

/* Publishes a signing result to the desktop (public data only, see ck_usb.h) */
static void send_sign_res(const char *id, uint8_t status, const uint8_t sig[64])
{
    ck_usb_publish(id, status, sig, hb_time_uptime_ms());
}

static void clear_tx(void)
{
    s_tx_len = 0; s_sign_pending = false;
    for (int i = 0; i < TX_MAX; i++) s_tx[i] = 0;
}

/* status: 1 = rejected, 2 = cancelled */
static void sign_reject(int status)
{
    if (s_tx_len) { send_sign_res(s_tx_id, (uint8_t)status, NULL); s_st_refused++; log_save(); }
    clear_tx();
}

static void sign_accept(void)
{
    s_sign_pending = true;
    s_pin_stage = 2; s_pin_mismatch = false; wipe_pin();
    s_next = SCR_PIN;
}

static screen_id_t after_sign(void)
{
    if (s_has_wallet && s_from_pin) {                   /* was locked: stay locked */
        s_from_pin = false; s_sign_pending = false;
        s_pin_stage = 2; s_pin_mismatch = false; wipe_pin();
        return SCR_PIN;
    }
    return SCR_WALLET;
}

static void show_result(int status, const char *msg)
{
    s_res_status = status; s_res_msg = msg;
    s_next = SCR_SIGNDONE;
}

/* Decrypts the entropy, re-derives the key, signs s_tx and wipes the secrets. */
static void sign_now(const uint8_t k64[64])
{
    uint8_t ent[CK_ENT_BYTES], seed[64], sk[32], pk[32], sig[64];
    uint16_t idx[WORD_COUNT];
    char mnem[160];

    if (!ck_wallet_open(s_file, k64, ent)) {
        wipe_pin();
        s_st_badpin++; log_save();
        if (lock_fail()) { sign_reject(2); s_next = after_sign(); return; }   /* locked out: cancel the request */
        s_pin_stage = 2; s_pin_mismatch = true; s_next = SCR_PIN;
        return;
    }
    lock_reset();
    ck_entropy_to_words(ent, idx);
    ck_mnemonic_string(idx, mnem, sizeof mnem);
    ck_kdf_t k;
    ck_kdf_begin(&k, mnem, (size_t)strlen_(mnem), "mnemonic", 8, 2048);
    while (!ck_kdf_step(&k, 512)) {}
    ck_kdf_result(&k, seed);
    ck_solana_derive(seed, sk, pk);

    bool same = true;                                   /* derived key must be the wallet's key */
    for (int i = 0; i < 32; i++) if (pk[i] != s_file[40 + i]) same = false;
    if (same) {
        ck_ed25519_sign(sk, pk, s_tx, s_tx_len, sig);
        send_sign_res(s_tx_id, 0, sig);
        s_st_signed++; log_save();
    }
    ck_wipe(&k, sizeof k); ck_wipe(seed, sizeof seed); ck_wipe(sk, sizeof sk);
    ck_wipe(mnem, sizeof mnem); ck_wipe(idx, sizeof idx); ck_wipe(ent, sizeof ent);
    ck_wipe(sig, sizeof sig);
    wipe_pin();
    clear_tx();
    if (same) { s_from_pin = false; s_wait_ms = hb_time_uptime_ms(); s_next = SCR_SIGNWAIT; }
    else show_result(1, "Key mismatch.\nNothing was signed.");
}

/* SIGN_REQ payload: id length (u8), id, message length (u16 LE), message,
 * and optionally the network fee in lamports (u64 LE) reported by the desktop. */
static void on_sign_req(const uint8_t *p, uint16_t n)
{
    bool can = s_has_wallet && !s_chg && !s_sign_pending && s_tx_len == 0 && lock_remaining() == 0 &&
               (s_cur == SCR_WALLET || s_cur == SCR_DEPOSIT || s_cur == SCR_SETTINGS || s_cur == SCR_INFO ||
                (s_cur == SCR_PIN && s_pin_stage == 2 && !s_pp_busy));
    /* trace: CKSREQ v1 = length | id length << 16, v2 = accepted | screen << 4 | PIN stage << 12 */
    hb_trace_log("CKSREQ  ", (uint32_t)n | ((uint32_t)(n ? p[0] : 0) << 16),
                 (can ? 1u : 0u) | ((uint32_t)s_cur << 4) | ((uint32_t)s_pin_stage << 12));
    if (n < 4) { hb_trace_log("CKDROP  ", 1, n); return; }
    int idl = p[0];
    if (idl < 1 || idl > 40 || n < (uint16_t)(1 + idl + 2)) { hb_trace_log("CKDROP  ", 2, (uint32_t)idl); return; }
    uint16_t ml = (uint16_t)(p[1 + idl] | (p[2 + idl] << 8));
    uint16_t base = (uint16_t)(3 + idl + ml);
    bool has_fee = (n == (uint16_t)(base + 8));
    if (ml == 0 || ml > TX_MAX || (n != base && !has_fee)) { hb_trace_log("CKDROP  ", 3, ml); return; }
    if (!can) {                                         /* busy: refuse, keep the pending request intact */
        char bid[41]; for (int i = 0; i < idl; i++) bid[i] = (char)p[1 + i];
        bid[idl] = 0; send_sign_res(bid, 1, NULL); return;
    }
    for (int i = 0; i < idl; i++) s_tx_id[i] = (char)p[1 + i];
    s_tx_id[idl] = 0;
    s_from_pin = (s_cur == SCR_PIN);

    for (int i = 0; i < ml; i++) s_tx[i] = p[3 + idl + i];
    s_tx_len = ml;
    if (!ck_tx_parse(s_tx, ml, s_file + 40, &s_tx_info)) {
        static char em[40];
        const char *e = s_tx_info.err ? s_tx_info.err : "Refused";
        int j = 0; while (e[j] && j < 38) { em[j] = e[j]; j++; } em[j] = 0;
        hb_trace_log("CKTXERR ", 1, 0);
        sign_reject(1);
        show_result(1, em);
        return;
    }
    char num[40], raw[48];
    s_fee_have = false;
    lv_snprintf(s_fee_txt, sizeof s_fee_txt, "Waiting for desktop");
    if (has_fee) {                                      /* fee read on-chain by the desktop */
        uint64_t fee = 0; for (int i = 7; i >= 0; i--) fee = (fee << 8) | p[base + i];
        if (fee > s_tx_info.fee_max_lamports) {         /* cannot exceed what the message itself allows */
            hb_trace_log("CKTXERR ", 2, 0);
            sign_reject(1);
            show_result(1, "Fee does not match\nthe transaction.");
            return;
        }
        ck_fmt_units(fee, 9, 9, 0, num, sizeof num);
        lv_snprintf(s_fee_txt, sizeof s_fee_txt, "%s SOL", num);
        s_fee_have = true;
    }
    hb_trace_log("CKSHOW  ", s_tx_len, 0);
    if (s_tx_info.n_sol) {
        ck_fmt_units(s_tx_info.sol_lamports, 9, 9, 2, num, sizeof num);
        int j = 0; for (int i = 0; num[i]; i++) s_amt_txt[j++] = num[i];
        const char *u = " SOL"; for (int i = 0; u[i]; i++) s_amt_txt[j++] = u[i];
        s_amt_txt[j] = 0;
        ck_b58_encode32(s_tx_info.sol_to, raw);
    } else {
        int dec = s_tx_info.spl_decimals < 0 ? 0 : s_tx_info.spl_decimals;
        ck_fmt_units(s_tx_info.spl_amount, dec, dec, 0, num, sizeof num);
        int j = 0; for (int i = 0; num[i]; i++) s_amt_txt[j++] = num[i];
        const char *u = s_tx_info.spl_decimals < 0 ? " units (raw)" : " tokens"; for (int i = 0; u[i]; i++) s_amt_txt[j++] = u[i];
        s_amt_txt[j] = 0;
        ck_b58_encode32(s_tx_info.spl_to, raw);
        if (s_tx_info.spl_has_mint) {
            char mr[48]; ck_b58_encode32(s_tx_info.spl_mint, mr);
            int q = 0; for (int i = 0; i < 6; i++) s_mint_disp[q++] = mr[i];
            s_mint_disp[q++] = '.'; s_mint_disp[q++] = '.'; s_mint_disp[q++] = '.';
            int L2 = strlen_(mr); for (int i = L2 - 6; i < L2; i++) s_mint_disp[q++] = mr[i];
            s_mint_disp[q] = 0;
        } else s_mint_disp[0] = 0;
    }
    group4(raw, s_to_disp, 4);
    s_next = SCR_SIGN;
}

/* RESULT payload: id length (u8), id, status (u8), text length (u8), signature text. */
static void on_result(const uint8_t *p, uint16_t n)
{
    if (n < 3) return;
    int idl = p[0];
    if (idl < 1 || idl > 40 || n < (uint16_t)(1 + idl + 2)) return;
    { char rid[41]; for (int i = 0; i < idl; i++) rid[i] = (char)p[1 + i]; rid[idl] = 0; ck_usb_ack(rid); }
    if (s_cur != SCR_SIGNWAIT) return;
    uint8_t st = p[1 + idl], sl = p[2 + idl];
    if (n < (uint16_t)(3 + idl + sl) || sl > 88) return;
    int i = 0; for (; i < sl; i++) s_res_sig[i] = (char)p[3 + idl + i];
    s_res_sig[i] = 0;
    group4(s_res_sig, s_res_sig_disp, 6);
    if (st == 0) show_result(0, "Confirmed on-chain.");
    else if (st == 2) show_result(2, "No confirmation yet.\nCheck your wallet.");
    else { s_res_sig_disp[0] = 0; show_result(1, "The network refused it."); }
}

/* Dispatches one CRC-checked frame from the desktop. */
static void on_frame(uint8_t type, const uint8_t *p, uint16_t n)
{
    hb_trace_log("CKFRM   ", type, n);
    switch (type) {
    case CK_T_BALANCE:
        if (n >= 13) {
            uint64_t v = 0; for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
            s_bal_lamports = v;
            s_bal_usd_cents = (uint32_t)p[8] | ((uint32_t)p[9] << 8) | ((uint32_t)p[10] << 16) | ((uint32_t)p[11] << 24);
            s_bal_live = (p[12] & 1) != 0; s_bal_have = true; s_bal_dirty = true; s_bal_ms = hb_time_uptime_ms();
            { uint8_t b[12]; for (int i = 0; i < 12; i++) b[i] = p[i]; (void)hb_fs_write(BAL_PATH, b, 12); }   /* persisted so it survives an app restart */
        }
        break;
    case CK_T_SYNC:     (void)ck_sync_apply(p, n); break;      /* desktop sync session, listed on the Device page */
    case CK_T_SIGN_REQ: on_sign_req(p, n); break;
    case CK_T_RESULT:   on_result(p, n); break;
    default: break;
    }
}

static void link_poll(void)
{
    uint32_t now = hb_time_uptime_ms();
    ck_usb_tick(now);                                    /* keeps pending results in the trace ring */
    if (s_bal_have && s_bal_live && now - s_bal_ms > BAL_FRESH_MS) { s_bal_live = false; s_bal_dirty = true; }
    if (!s_has_wallet) return;
    /* Read the inbox only on idle screens or while waiting for the computer. */
    bool idle = s_cur == SCR_WALLET || s_cur == SCR_DEPOSIT || s_cur == SCR_SETTINGS || s_cur == SCR_INFO || s_cur == SCR_SIGNWAIT ||
                (s_cur == SCR_PIN && s_pin_stage == 2 && !s_pp_busy);
    static int s_skip_logged = -1;
    if (!idle) {                                         /* trace once per screen why the inbox is skipped */
        if (s_skip_logged != (int)s_cur) { s_skip_logged = (int)s_cur; hb_trace_log("CKSKIP  ", (uint32_t)s_cur, (uint32_t)s_pin_stage); }
        return;
    }
    s_skip_logged = -1;
    int n = ck_usb_inbox_read(s_inbox, sizeof s_inbox, now);
    if (n <= 0) return;
    hb_trace_log("CKIN    ", (uint32_t)n, (uint32_t)s_cur);
    ck_link_init(&s_link, on_frame);                     /* every file is self-contained */
    for (int off = 0; off < n; off += 64)                /* feed in small chunks so the parser buffer cannot overflow */
        ck_link_push(&s_link, s_inbox + off, n - off > 64 ? 64 : n - off);
}

static void balance_refresh(void)
{
    if (!s_bal_dirty || s_cur != SCR_WALLET || !s_bal_lbl) return;
    s_bal_dirty = false;
    if (!s_bal_have) { lv_label_set_text(s_bal_lbl, "0.00 SOL"); lv_label_set_text(s_usd_lbl, "$0.00"); return; }
    char n[40], t[64]; int j = 0;
    if (s_bal_lamports == 0) { n[0] = '0'; n[1] = '.'; n[2] = '0'; n[3] = '0'; n[4] = 0; }
    else ck_fmt_sol3(s_bal_lamports, n, sizeof n);
    for (int i = 0; n[i]; i++) t[j++] = n[i];
    const char *u = " SOL"; for (int i = 0; u[i]; i++) t[j++] = u[i];
    t[j] = 0;
    lv_label_set_text(s_bal_lbl, t);
    char d[24]; ck_fmt_units(s_bal_usd_cents, 2, 2, 2, d, sizeof d);
    j = 0; t[j++] = '$'; for (int i = 0; d[i]; i++) t[j++] = d[i];
    t[j] = 0;
    lv_label_set_text(s_usd_lbl, t);
    { uint32_t col = s_bal_live ? C_GREEN : C_DIM;
      lv_obj_set_style_text_color(s_usd_lbl, lv_color_hex(col), 0);
      lv_obj_set_style_text_color(s_usd_ap1, lv_color_hex(col), 0);
      lv_obj_set_style_text_color(s_usd_ap2, lv_color_hex(col), 0); }
}

/* Frame callback: link polling, screen changes and time-based work. */
static void on_tick(void)
{
    link_poll();
    ck_usb_battery_tick(hb_time_uptime_ms());         /* battery % for the desktop, via the trace ring */
    ck_pool_add_u32(hb_time_uptime_us());             /* mix timer jitter into the entropy pool */

    if (s_next != s_cur) {
        show(s_next);
        return;
    }
    balance_refresh();
    log_beat();
    if (s_cur == SCR_INFO && (s_info_page == INFO_DESKTOP || s_info_page == INFO_USB) && ck_usb_cable() != s_sync_conn) {
        s_cur = SCR_NONE; s_next = SCR_INFO;               /* cable plugged/unplugged while on Sync: redraw */
        return;
    }
    if (s_cur == SCR_INFO && s_info_page == INFO_DIAG && hb_time_uptime_ms() - s_diag_ms >= 1000u) {
        s_diag_ms = hb_time_uptime_ms(); diag_update();
    }
    if (s_cur == SCR_SIGNWAIT && hb_time_uptime_ms() - s_wait_ms > 130000u) {
        s_res_sig_disp[0] = 0;
        show_result(2, "No reply from the\ncomputer.");
        return;
    }
    if (s_cur == SCR_PIN) {
        pp_tick();
        return;
    }
    if (s_cur == SCR_ENTROPY) {
        if (s_entropy_n >= ENTROPY_GOAL) {
            make_real_wallet();
            s_entropy_n = 0;
            s_next = SCR_INTRO;
        }
        return;
    }
    if (s_cur == SCR_CREATING) {
        if (!s_kdf_started) {
            if (s_busy_mode == 0 || s_busy_mode == 4) {
                uint8_t rnd28[32], pk[32];
                if (s_busy_mode == 4) {                  /* keep a copy for rollback if saving fails */
                    for (int i = 0; i < CK_WALLET_SIZE; i++) s_file_bak[i] = s_file[i];
                    for (int i = 0; i < 32; i++) pk[i] = s_file[40 + i];
                } else {
                    for (int i = 0; i < 32; i++) pk[i] = s_pk[i];
                }
                ck_pool_add_u32(hb_time_uptime_us());
                ck_pool_extract(rnd28);
                ck_pool_extract(rnd28 + 16);
                ck_wallet_header(s_file, rnd28, pk);     /* fresh salt and nonce from the entropy pool */
                ck_wipe(rnd28, sizeof rnd28);
            }
            ck_kdf_begin(&s_kdf, s_pin, (size_t)strlen_(s_pin), s_file + 12, 16,
                         ck_wallet_iters(s_file));
            s_kdf_started = true;
            return;
        }
        /* derive the key in ~25 ms slices to keep the UI responsive */
        uint32_t t0 = hb_time_uptime_ms();
        int fin = 0;
        do { fin = ck_kdf_step(&s_kdf, 200); } while (!fin && hb_time_uptime_ms() - t0 < 25);
        progress_pill_set(s_bar, (int)(s_kdf.done * 100u / s_kdf.total));
        if (fin) kdf_finished();
    }
}

static void load_wallet_file(void)
{
    s_has_wallet = false;
    if (!hb_fs_exists(WALLET_PATH)) { s_next = SCR_WELCOME; return; }
    uint32_t n = hb_fs_read(WALLET_PATH, s_file, CK_WALLET_SIZE);
    if (n == CK_WALLET_SIZE && ck_wallet_valid(s_file)) {
        s_has_wallet = true;
        set_address(s_file + 40);                     /* the public key is stored in clear, so it is available before unlock */
        s_pin_stage = 2; s_pin_mismatch = false;
        s_next = SCR_PIN;                             /* an existing wallet starts at the PIN pad */
    } else {
        s_file_bad = true;                            /* keep the file: creating a wallet would overwrite it */
        s_errmsg = "Wallet file is damaged\nor unreadable. It was\nnot touched.";
        s_next = SCR_ERROR;
    }
}

/* Entry point: restore persisted state, show the first screen, start the frame loop. */
HB_APP_ENTRY(payload_entry)
{
    hb_trace_init();
    s_rng = hb_time_uptime_ms() * 2654435761u + 12345u;
    ck_pool_init();
    ck_pool_add_u32(hb_time_uptime_us());
    ck_link_init(&s_link, on_frame);
    { uint8_t pb[1];
      if (hb_fs_size(PIN_PATH) == 1 && hb_fs_read(PIN_PATH, pb, 1) == 1 && (pb[0] == 4 || pb[0] == 6)) { s_pin_n = pb[0]; s_old_n = pb[0]; } }
    load_wallet_file();
    lock_load();
    s_onboarded = onboard_done();
    if (!s_onboarded) {                               /* first run: the introduction comes before anything else */
        s_after_onb = s_next; s_onb_page = 0; s_next = SCR_ONBOARD;
    }
    log_load();
    ck_sync_load();
    log_session_begin();
    { uint8_t b[12];                                  /* restore the last known balance (shown as not live until the next sync) */
      if (hb_fs_size(BAL_PATH) == 12 && hb_fs_read(BAL_PATH, b, 12) == 12) {
          uint64_t v = 0; for (int i = 7; i >= 0; i--) v = (v << 8) | b[i];
          s_bal_lamports = v; s_bal_usd_cents = (uint32_t)b[8] | ((uint32_t)b[9] << 8) | ((uint32_t)b[10] << 16) | ((uint32_t)b[11] << 24);
          s_bal_have = true; s_bal_live = false; s_bal_dirty = true;
      } }
    hb_trace_log("CKBOOT  ", s_has_wallet ? 1u : 0u, hb_time_uptime_ms());   /* boot marker in the trace ring */
    show(s_next);
    hb_lv_set_frame_cb(on_tick);
}
