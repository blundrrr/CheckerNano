#include "ck_tx.h"

/* Allowed program IDs, as raw 32-byte public keys: Token, Token-2022,
 * Associated Token Account and Compute Budget. The System Program is all zeros. */
static const uint8_t ID_TOKEN[32] = { 0x06, 0xdd, 0xf6, 0xe1, 0xd7, 0x65, 0xa1, 0x93, 0xd9, 0xcb, 0xe1, 0x46, 0xce, 0xeb, 0x79, 0xac, 0x1c, 0xb4, 0x85, 0xed, 0x5f, 0x5b, 0x37, 0x91, 0x3a, 0x8c, 0xf5, 0x85, 0x7e, 0xff, 0x00, 0xa9 };
static const uint8_t ID_TOKEN22[32] = { 0x06, 0xdd, 0xf6, 0xe1, 0xee, 0x75, 0x8f, 0xde, 0x18, 0x42, 0x5d, 0xbc, 0xe4, 0x6c, 0xcd, 0xda, 0xb6, 0x1a, 0xfc, 0x4d, 0x83, 0xb9, 0x0d, 0x27, 0xfe, 0xbd, 0xf9, 0x28, 0xd8, 0xa1, 0x8b, 0xfc };
static const uint8_t ID_ATA[32] = { 0x8c, 0x97, 0x25, 0x8f, 0x4e, 0x24, 0x89, 0xf1, 0xbb, 0x3d, 0x10, 0x29, 0x14, 0x8e, 0x0d, 0x83, 0x0b, 0x5a, 0x13, 0x99, 0xda, 0xff, 0x10, 0x84, 0x04, 0x8e, 0x7b, 0xd8, 0xdb, 0xe9, 0xf8, 0x59 };
static const uint8_t ID_CB[32] = { 0x03, 0x06, 0x46, 0x6f, 0xe5, 0x21, 0x17, 0x32, 0xff, 0xec, 0xad, 0xba, 0x72, 0xc3, 0x9b, 0xe7, 0xbc, 0x8c, 0xe5, 0xbb, 0xc5, 0xf7, 0x12, 0x6b, 0x2c, 0x43, 0x9b, 0x3a, 0x40, 0x00, 0x00, 0x00 };
static int eq32(const uint8_t *a, const uint8_t *b) { for (int i = 0; i < 32; i++) if (a[i] != b[i]) return 0; return 1; }
static int is_zero32(const uint8_t *a) { for (int i = 0; i < 32; i++) if (a[i]) return 0; return 1; }
static void cp32(uint8_t *d, const uint8_t *s) { for (int i = 0; i < 32; i++) d[i] = s[i]; }
static uint64_t rd64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static uint32_t divmod10(uint64_t *v);

/* ceil(v / 1,000,000) without a 64-bit divide: the device has none. */
static uint64_t ceil_div_1e6(uint64_t v)
{
    int rest = 0;
    for (int i = 0; i < 6; i++) if (divmod10(&v)) rest = 1;
    return v + (uint64_t)rest;
}

/* compact-u16; returns bytes used or 0 on error */
static int cu16(const uint8_t *p, size_t left, uint32_t *v)
{
    uint32_t r = 0;
    for (int i = 0; i < 3 && (size_t)i < left; i++) {
        r |= (uint32_t)(p[i] & 0x7f) << (7 * i);
        if (!(p[i] & 0x80)) { *v = r; return i + 1; }
    }
    return 0;
}

#define FAIL(m) do { o->err = (m); return 0; } while (0)

int ck_tx_parse(const uint8_t *m, size_t n, const uint8_t our[32], ck_tx_info_t *o)
{
    uint8_t *z = (uint8_t *)o;
    for (size_t i = 0; i < sizeof *o; i++) z[i] = 0;
    o->spl_decimals = -1;

    uint32_t cu_limit = 0; uint64_t cu_price = 0;       /* Compute Budget settings, if present */
    int have_limit = 0, have_price = 0;

    size_t p = 0;
    if (n < 4) FAIL("Malformed tx");
    if (m[0] & 0x80) {                                  /* versioned message: only version 0 is accepted */
        if ((m[0] & 0x7f) != 0) FAIL("Unsupported tx version");
        p = 1;
    }
    if (n < p + 3) FAIL("Malformed tx");
    uint8_t nsig = m[p], nro_s = m[p + 1], nro_u = m[p + 2];
    (void)nro_s; (void)nro_u;
    p += 3;
    if (nsig != 1) FAIL("Extra signers");

    uint32_t nacc; int u = cu16(m + p, n - p, &nacc);
    if (!u || nacc < 1 || nacc > 64) FAIL("Malformed tx");
    p += (size_t)u;
    if (n < p + (size_t)nacc * 32 + 32) FAIL("Malformed tx");
    const uint8_t *acc = m + p;
    p += (size_t)nacc * 32;
    if (!eq32(acc, our)) FAIL("Wrong fee payer");
    p += 32;                                            /* recent blockhash */

    uint32_t nin; u = cu16(m + p, n - p, &nin);
    if (!u || nin < 1 || nin > 12) FAIL("Malformed tx");
    p += (size_t)u;

    for (uint32_t i = 0; i < nin; i++) {
        if (p >= n) FAIL("Malformed tx");
        uint8_t pid = m[p++];
        if (pid >= nacc) FAIL("Bad program index");
        const uint8_t *prog = acc + (size_t)pid * 32;

        uint32_t na; u = cu16(m + p, n - p, &na);
        if (!u || na > 16) FAIL("Malformed tx");
        p += (size_t)u;
        if (p + na > n) FAIL("Malformed tx");
        const uint8_t *ai = m + p;
        for (uint32_t k = 0; k < na; k++) if (ai[k] >= nacc) FAIL("Bad account index");
        p += na;

        uint32_t nd; u = cu16(m + p, n - p, &nd);
        if (!u) FAIL("Malformed tx");
        p += (size_t)u;
        if (p + nd > n) FAIL("Malformed tx");
        const uint8_t *d = m + p;
        p += nd;
#define A(k) (acc + (size_t)ai[k] * 32)

        if (is_zero32(prog)) {                          /* System Program */
            if (nd != 12 || rd32(d) != 2 || na != 2) FAIL("Unsupported instruction");
            if (!eq32(A(0), our)) FAIL("Transfer not from you");
            if (++o->n_sol > 1) FAIL("Multiple transfers");
            o->sol_lamports = rd64(d + 4);
            cp32(o->sol_to, A(1));
        } else if (eq32(prog, ID_TOKEN) || eq32(prog, ID_TOKEN22)) {
            if (nd == 9 && d[0] == 3 && na == 3) {                    /* Transfer */
                if (!eq32(A(2), our)) FAIL("Token authority");
                if (++o->n_spl > 1) FAIL("Multiple transfers");
                o->spl_amount = rd64(d + 1);
                cp32(o->spl_to, A(1));
            } else if (nd == 10 && d[0] == 12 && na == 4) {           /* TransferChecked */
                if (!eq32(A(3), our)) FAIL("Token authority");
                if (++o->n_spl > 1) FAIL("Multiple transfers");
                o->spl_amount = rd64(d + 1);
                o->spl_decimals = d[9];
                cp32(o->spl_mint, A(1)); o->spl_has_mint = 1;
                cp32(o->spl_to, A(2));
            } else FAIL("Unsupported token op");
        } else if (eq32(prog, ID_ATA)) {                // ATA program: Create (no data or 0) and CreateIdempotent (1)
            if (!(nd == 0 || (nd == 1 && d[0] <= 1)) || na < 6) FAIL("Unsupported instruction");
            if (!eq32(A(0), our)) FAIL("Funder not you");
            o->creates_ata = 1;
        } else if (eq32(prog, ID_CB)) {
            if (nd == 5 && d[0] == 2) {                 /* SetComputeUnitLimit(u32) */
                if (have_limit++) FAIL("Duplicate fee setting");
                cu_limit = rd32(d + 1);
                if (cu_limit > CK_MAX_CU_LIMIT) FAIL("Fee limit too high");
            } else if (nd == 9 && d[0] == 3) {          /* SetComputeUnitPrice(u64 micro-lamports per unit) */
                if (have_price++) FAIL("Duplicate fee setting");
                cu_price = rd64(d + 1);
            } else FAIL("Unsupported instruction");
        } else {
            FAIL("Unknown program");
        }
    }
    /* v0 messages must not use address lookup tables */
    if (m[0] & 0x80) {
        uint32_t nl; u = cu16(m + p, n - p, &nl);
        if (!u || nl != 0) FAIL("Lookup tables");
        p += (size_t)u;
    }
    if (p != n) FAIL("Trailing data");
    if (o->n_sol + o->n_spl < 1) FAIL("Nothing to send");
    if (o->n_sol && o->n_spl) FAIL("Mixed transfer");

    /* Priority fee = limit * price / 1e6 lamports. Without an explicit limit the
     * protocol maximum is assumed, so the bound can only be too high, never too low. */
    uint32_t limit = have_limit ? cu_limit : CK_MAX_CU_LIMIT;
    if (cu_price) {
        if (cu_price >= ((uint64_t)1 << 43)) FAIL("Fee too high");    /* keeps the product below 2^64 */
        uint64_t micro = cu_price * (uint64_t)limit;
        if (micro > CK_MAX_PRIO_LAMPORTS * 1000000ULL) FAIL("Fee too high");
        o->prio_lamports = ceil_div_1e6(micro);
    }
    o->fee_max_lamports = CK_BASE_FEE_LAMPORTS + o->prio_lamports;
    return 1;
}

static uint32_t divmod10(uint64_t *v)           /* no 64-bit division on the nano */
{
    uint64_t q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((*v >> i) & 1);
        if (r >= 10) { r -= 10; q |= (uint64_t)1 << i; }
    }
    *v = q;
    return (uint32_t)r;
}

void ck_fmt_units(uint64_t v, int dec, int max_frac, int min_frac, char *out, size_t cap)
{
    char dg[24]; int n = 0;
    do { dg[n++] = (char)('0' + divmod10(&v)); } while (v && n < 20);
    while (n < dec + 1) dg[n++] = '0';                 /* dg[0] = least significant digit */
    int ip = n - dec;                                   /* digits in the integer part */
    int frac = dec < max_frac ? dec : max_frac;
    while (frac > min_frac && dg[dec - frac] == '0') frac--;   /* trim zeros */
    size_t o = 0;
    for (int i = n - 1; i >= n - ip && o + 2 < cap; i--) out[o++] = dg[i];
    if (frac > 0 && o + 2 < cap) {
        out[o++] = '.';
        for (int i = 0; i < frac && o + 1 < cap; i++) out[o++] = dg[dec - 1 - i];
    }
    out[o] = 0;
}

/* Rounds half-up to 3 decimals (0.0009 -> 0.001). Used for the balance only; the signing screen shows exact amounts. */
void ck_fmt_sol3(uint64_t lamports, char *out, size_t cap)
{
    uint64_t r = lamports > UINT64_MAX - 500000ULL ? lamports : lamports + 500000ULL;
    r = r / 1000000ULL * 1000000ULL;
    ck_fmt_units(r, 9, 3, 3, out, cap);
}
