/* Checker Nano cryptography. See ck_crypto.h. Freestanding, no 64-bit division. */
#include "ck_crypto.h"
#include "ck_consts.h"
#include "ck_words.h"

/* Zeroes memory through a volatile pointer so the compiler cannot drop the writes. */
void ck_wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}
static void cpy(void *d, const void *s, size_t n)
{ uint8_t *a = d; const uint8_t *b = s; while (n--) *a++ = *b++; }
static void set0(void *d, size_t n) { uint8_t *a = d; while (n--) *a++ = 0; }

static uint32_t rd32le(const uint8_t *p)
{ return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void wr32le(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr32be(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* ======================= SHA-512 ======================= */
#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static void sha512_block(ck_sha512_t *c, const uint8_t *p)
{
    uint64_t w[80], a, b, cc, d, e, f, g, h;
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int j = 0; j < 8; j++) v = (v << 8) | p[i * 8 + j];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = ROR64(w[i-15], 1) ^ ROR64(w[i-15], 8) ^ (w[i-15] >> 7);
        uint64_t s1 = ROR64(w[i-2], 19) ^ ROR64(w[i-2], 61) ^ (w[i-2] >> 6);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
    e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + S1 + ch + CK_K512[i] + w[i];
        uint64_t S0 = ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39);
        uint64_t mj = (a & b) ^ (a & cc) ^ (b & cc);
        uint64_t t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
    ck_wipe(w, sizeof w);
}

void ck_sha512_init(ck_sha512_t *c)
{
    static const uint64_t iv[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
        0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
        0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };
    for (int i = 0; i < 8; i++) c->h[i] = iv[i];
    c->n = 0; c->len = 0;
}

void ck_sha512_update(ck_sha512_t *c, const void *d, size_t n)
{
    const uint8_t *p = d;
    c->len += n;
    while (n) {
        uint32_t take = 128 - c->n;
        if (take > n) take = (uint32_t)n;
        cpy(c->buf + c->n, p, take);
        c->n += take; p += take; n -= take;
        if (c->n == 128) { sha512_block(c, c->buf); c->n = 0; }
    }
}

void ck_sha512_final(ck_sha512_t *c, uint8_t out[64])
{
    uint64_t bits_lo = c->len << 3;
    c->buf[c->n++] = 0x80;
    if (c->n > 112) {
        while (c->n < 128) c->buf[c->n++] = 0;
        sha512_block(c, c->buf); c->n = 0;
    }
    while (c->n < 120) c->buf[c->n++] = 0;
    for (int i = 0; i < 8; i++) c->buf[120 + i] = (uint8_t)(bits_lo >> (56 - 8 * i));
    sha512_block(c, c->buf);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 8; j++) out[i * 8 + j] = (uint8_t)(c->h[i] >> (56 - 8 * j));
}

void ck_sha512(const void *d, size_t n, uint8_t out[64])
{ ck_sha512_t c; ck_sha512_init(&c); ck_sha512_update(&c, d, n); ck_sha512_final(&c, out); ck_wipe(&c, sizeof c); }

/* ======================= SHA-256 (BIP39 checksum only) ======================= */
#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
void ck_sha256(const void *d, size_t n, uint8_t out[32])
{
    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    uint8_t blk[128];                      /* message and padding; inputs here are very short */
    size_t total = (n + 9 + 63) & ~(size_t)63;
    if (total > sizeof blk) { set0(out, 32); return; }
    set0(blk, sizeof blk);
    cpy(blk, d, n);
    blk[n] = 0x80;
    uint32_t bits = (uint32_t)n * 8;
    wr32be(blk + total - 4, bits);
    for (size_t off = 0; off < total; off += 64) {
        uint32_t w[64], a, b, c, dd, e, f, g, hh;
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)blk[off+i*4] << 24) | ((uint32_t)blk[off+i*4+1] << 16) |
                   ((uint32_t)blk[off+i*4+2] << 8) | blk[off+i*4+3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ROR32(w[i-15], 7) ^ ROR32(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = ROR32(w[i-2], 17) ^ ROR32(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        a = h[0]; b = h[1]; c = h[2]; dd = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25);
            uint32_t t1 = hh + S1 + ((e & f) ^ (~e & g)) + CK_K256[i] + w[i];
            uint32_t S0 = ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22);
            uint32_t t2 = S0 + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = dd + t1; dd = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += dd; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    for (int i = 0; i < 8; i++) wr32be(out + i * 4, h[i]);
}

/* ======================= HMAC / PBKDF2 ======================= */
static void hmac_init(ck_sha512_t *ictx, ck_sha512_t *octx, const void *key, size_t klen)
{
    uint8_t k[128], pad[128];
    set0(k, sizeof k);
    if (klen > 128) ck_sha512(key, klen, k); else cpy(k, key, klen);
    for (int i = 0; i < 128; i++) pad[i] = k[i] ^ 0x36;
    ck_sha512_init(ictx); ck_sha512_update(ictx, pad, 128);
    for (int i = 0; i < 128; i++) pad[i] = k[i] ^ 0x5c;
    ck_sha512_init(octx); ck_sha512_update(octx, pad, 128);
    ck_wipe(k, sizeof k); ck_wipe(pad, sizeof pad);
}

static void hmac_prf(const ck_sha512_t *ictx, const ck_sha512_t *octx,
                     const uint8_t in[64], uint8_t out[64])
{
    ck_sha512_t c = *ictx;
    uint8_t inner[64];
    ck_sha512_update(&c, in, 64);
    ck_sha512_final(&c, inner);
    c = *octx;
    ck_sha512_update(&c, inner, 64);
    ck_sha512_final(&c, out);
}

static void hmac512(const void *key, size_t klen, const void *data, size_t dlen, uint8_t out[64])
{
    ck_sha512_t i, o, c; uint8_t inner[64];
    hmac_init(&i, &o, key, klen);
    c = i; ck_sha512_update(&c, data, dlen); ck_sha512_final(&c, inner);
    c = o; ck_sha512_update(&c, inner, 64); ck_sha512_final(&c, out);
    ck_wipe(&i, sizeof i); ck_wipe(&o, sizeof o); ck_wipe(&c, sizeof c);
}

void ck_kdf_begin(ck_kdf_t *k, const void *pw, size_t pwlen,
                  const void *salt, size_t saltlen, uint32_t iters)
{
    ck_sha512_t c; uint8_t inner[64], one[4] = { 0, 0, 0, 1 };
    hmac_init(&k->ictx, &k->octx, pw, pwlen);
    c = k->ictx;
    ck_sha512_update(&c, salt, saltlen);
    ck_sha512_update(&c, one, 4);
    ck_sha512_final(&c, inner);
    c = k->octx;
    ck_sha512_update(&c, inner, 64);
    ck_sha512_final(&c, k->u);
    cpy(k->t, k->u, 64);
    k->done = 1; k->total = iters;
    ck_wipe(&c, sizeof c); ck_wipe(inner, sizeof inner);
}

int ck_kdf_step(ck_kdf_t *k, uint32_t n)
{
    uint8_t nu[64];
    while (n-- && k->done < k->total) {
        hmac_prf(&k->ictx, &k->octx, k->u, nu);
        cpy(k->u, nu, 64);
        for (int i = 0; i < 64; i++) k->t[i] ^= nu[i];
        k->done++;
    }
    ck_wipe(nu, sizeof nu);
    return k->done >= k->total;
}

void ck_kdf_result(const ck_kdf_t *k, uint8_t out[64]) { cpy(out, k->t, 64); }

/* ======================= Entropy pool ======================= */
static ck_sha512_t s_pool;
static uint32_t s_pool_ctr;

void ck_pool_init(void) { ck_sha512_init(&s_pool); s_pool_ctr = 0; }
void ck_pool_add(const void *d, size_t n) { ck_sha512_update(&s_pool, d, n); }
void ck_pool_add_u32(uint32_t v) { uint8_t b[4]; wr32le(b, v); ck_pool_add(b, 4); }

void ck_pool_extract(uint8_t out[CK_ENT_BYTES])
{
    ck_sha512_t c = s_pool;
    uint8_t d[64], b[4];
    wr32le(b, ++s_pool_ctr);
    ck_sha512_update(&c, b, 4);
    ck_sha512_final(&c, d);
    cpy(out, d, CK_ENT_BYTES);
    ck_pool_init();                         /* re-seed with what was not output */
    ck_pool_add(d + 32, 32);
    ck_wipe(d, sizeof d); ck_wipe(&c, sizeof c);
}

/* ======================= BIP39 ======================= */
const char *ck_word(int idx) { return ck_wordlist[idx & 2047]; }

void ck_entropy_to_words(const uint8_t ent[CK_ENT_BYTES], uint16_t idx[CK_WORDS])
{
    uint8_t h[32], bits[17];
    ck_sha256(ent, CK_ENT_BYTES, h);
    cpy(bits, ent, 16);
    bits[16] = h[0] & 0xF0;                /* 4 checksum bits */
    for (int w = 0; w < CK_WORDS; w++) {
        uint32_t v = 0;
        for (int b = 0; b < 11; b++) {
            int pos = w * 11 + b;
            v = (v << 1) | ((bits[pos >> 3] >> (7 - (pos & 7))) & 1u);
        }
        idx[w] = (uint16_t)v;
    }
    ck_wipe(bits, sizeof bits);
}

void ck_mnemonic_string(const uint16_t idx[CK_WORDS], char *out, size_t cap)
{
    size_t k = 0;
    for (int w = 0; w < CK_WORDS; w++) {
        const char *s = ck_wordlist[idx[w] & 2047];
        if (w && k + 1 < cap) out[k++] = ' ';
        while (*s && k + 1 < cap) out[k++] = *s++;
    }
    out[k] = 0;
}

/* ======================= Ed25519 (TweetNaCl-style) ======================= */
typedef int64_t gf[16];
static const gf gf0, gf1 = { 1 };
static const gf D2 = { 0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
                       0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406 };
static const gf GX = { 0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
                       0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169 };
static const gf GY = { 0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                       0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666 };

static void gset(gf r, const gf a) { for (int i = 0; i < 16; i++) r[i] = a[i]; }
static void car(gf o)
{
    for (int i = 0; i < 16; i++) {
        o[i] += (int64_t)1 << 16;
        int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c * 65536;
    }
}
static void sel(gf p, gf q, int64_t b)
{
    int64_t c = ~(b - 1);
    for (int i = 0; i < 16; i++) { int64_t t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}
static void pack25519(uint8_t *o, const gf n)
{
    gf m, t;
    gset(t, n);
    car(t); car(t); car(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i-1] >> 16) & 1);
            m[i-1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) { o[2*i] = (uint8_t)(t[i] & 0xff); o[2*i+1] = (uint8_t)(t[i] >> 8); }
}
static uint8_t par25519(const gf a) { uint8_t d[32]; pack25519(d, a); return d[0] & 1; }
static void fA(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void fZ(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
static void fM(gf o, const gf a, const gf b)
{
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++) for (int j = 0; j < 16; j++) t[i+j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i+16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    car(o); car(o);
}
static void inv25519(gf o, const gf i)
{
    gf c; gset(c, i);
    for (int a = 253; a >= 0; a--) { fM(c, c, c); if (a != 2 && a != 4) fM(c, c, i); }
    gset(o, c);
}
static void pt_add(gf p[4], gf q[4])
{
    gf a, b, c, d, t, e, f, g, h;
    fZ(a, p[1], p[0]); fZ(t, q[1], q[0]); fM(a, a, t);
    fA(b, p[0], p[1]); fA(t, q[0], q[1]); fM(b, b, t);
    fM(c, p[3], q[3]); fM(c, c, D2);
    fM(d, p[2], q[2]); fA(d, d, d);
    fZ(e, b, a); fZ(f, d, c); fA(g, d, c); fA(h, b, a);
    fM(p[0], e, f); fM(p[1], h, g); fM(p[2], g, f); fM(p[3], e, h);
}
static void pt_cswap(gf p[4], gf q[4], uint8_t b) { for (int i = 0; i < 4; i++) sel(p[i], q[i], b); }
static void pt_pack(uint8_t *r, gf p[4])
{
    gf tx, ty, zi;
    inv25519(zi, p[2]); fM(tx, p[0], zi); fM(ty, p[1], zi);
    pack25519(r, ty);
    r[31] ^= (uint8_t)(par25519(tx) << 7);
}
static void scalarbase(gf p[4], const uint8_t *s)
{
    gf q[4];
    gset(p[0], gf0); gset(p[1], gf1); gset(p[2], gf1); gset(p[3], gf0);
    gset(q[0], GX); gset(q[1], GY); gset(q[2], gf1); fM(q[3], GX, GY);
    for (int i = 255; i >= 0; --i) {
        uint8_t b = (s[i / 8] >> (i & 7)) & 1;
        pt_cswap(p, q, b); pt_add(q, p); pt_add(p, p); pt_cswap(p, q, b);
    }
}

void ck_ed25519_pubkey(const uint8_t sk[32], uint8_t pk[32])
{
    uint8_t h[64]; gf p[4];
    ck_sha512(sk, 32, h);
    h[0] &= 248; h[31] &= 127; h[31] |= 64;
    scalarbase(p, h);
    pt_pack(pk, p);
    ck_wipe(h, sizeof h); ck_wipe(p, sizeof p);
}

/* ---- Deterministic signing (RFC 8032), reduction mod L as in TweetNaCl ---- */
static const int64_t Lq[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2,
                                0xde, 0xf9, 0xde, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10 };

static void modL(uint8_t *r, int64_t x[64])
{
    int64_t carry, i, j;
    for (i = 63; i >= 32; --i) {
        carry = 0;
        for (j = i - 32; j < i - 12; ++j) {
            x[j] += carry - 16 * x[i] * Lq[j - (i - 32)];
            carry = (x[j] + 128) >> 8;
            x[j] -= carry * 256;
        }
        x[j] += carry;
        x[i] = 0;
    }
    carry = 0;
    for (j = 0; j < 32; j++) {
        x[j] += carry - (x[31] >> 4) * Lq[j];
        carry = x[j] >> 8;
        x[j] &= 255;
    }
    for (j = 0; j < 32; j++) x[j] -= carry * Lq[j];
    for (i = 0; i < 32; i++) {
        x[i + 1] += x[i] >> 8;
        r[i] = (uint8_t)(x[i] & 255);
    }
}

static void reduce64(uint8_t r[64])
{
    int64_t x[64];
    for (int i = 0; i < 64; i++) { x[i] = r[i]; r[i] = 0; }
    modL(r, x);
}

void ck_ed25519_sign(const uint8_t sk[32], const uint8_t pk[32],
                     const uint8_t *m, size_t n, uint8_t sig[64])
{
    uint8_t d[64], r[64], h[64];
    gf p[4];
    int64_t x[64];
    ck_sha512_t c;

    ck_sha512(sk, 32, d);
    d[0] &= 248; d[31] &= 127; d[31] |= 64;

    ck_sha512_init(&c); ck_sha512_update(&c, d + 32, 32); ck_sha512_update(&c, m, n);
    ck_sha512_final(&c, r); reduce64(r);
    scalarbase(p, r); pt_pack(sig, p);                       /* R */

    ck_sha512_init(&c); ck_sha512_update(&c, sig, 32); ck_sha512_update(&c, pk, 32);
    ck_sha512_update(&c, m, n); ck_sha512_final(&c, h); reduce64(h);

    for (int i = 0; i < 64; i++) x[i] = 0;
    for (int i = 0; i < 32; i++) x[i] = r[i];
    for (int i = 0; i < 32; i++)
        for (int j = 0; j < 32; j++) x[i + j] += (int64_t)h[i] * (int64_t)d[j];
    modL(sig + 32, x);                                        /* S */

    ck_wipe(d, sizeof d); ck_wipe(r, sizeof r); ck_wipe(h, sizeof h);
    ck_wipe(x, sizeof x); ck_wipe(p, sizeof p); ck_wipe(&c, sizeof c);
}

/* ======================= SLIP-0010 / Solana ======================= */
void ck_solana_derive(const uint8_t seed64[64], uint8_t sk[32], uint8_t pk[32])
{
    static const uint32_t path[4] = { 44, 501, 0, 0 };       /* all hardened */
    uint8_t I[64], data[37];
    hmac512("ed25519 seed", 12, seed64, 64, I);
    for (int i = 0; i < 4; i++) {
        data[0] = 0;
        cpy(data + 1, I, 32);
        wr32be(data + 33, path[i] | 0x80000000u);
        uint8_t chain[32];
        cpy(chain, I + 32, 32);
        hmac512(chain, 32, data, 37, I);
        ck_wipe(chain, sizeof chain);
    }
    cpy(sk, I, 32);
    ck_ed25519_pubkey(sk, pk);
    ck_wipe(I, sizeof I); ck_wipe(data, sizeof data);
}

void ck_b58_encode32(const uint8_t in[32], char out[45])
{
    static const char A[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
    uint8_t dg[48]; int nd = 0, zeros = 0;
    while (zeros < 32 && in[zeros] == 0) zeros++;
    for (int i = zeros; i < 32; i++) {
        uint32_t carry = in[i];
        for (int j = 0; j < nd; j++) { carry += (uint32_t)dg[j] << 8; dg[j] = (uint8_t)(carry % 58); carry /= 58; }
        while (carry) { dg[nd++] = (uint8_t)(carry % 58); carry /= 58; }
    }
    int k = 0;
    for (int i = 0; i < zeros; i++) out[k++] = '1';
    for (int j = nd - 1; j >= 0; j--) out[k++] = A[dg[j]];
    out[k] = 0;
}

/* ======================= ChaCha20-Poly1305 (RFC 8439) ======================= */
#define ROL32(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
#define QR(a, b, c, d) \
    a += b; d ^= a; d = ROL32(d, 16); c += d; b ^= c; b = ROL32(b, 12); \
    a += b; d ^= a; d = ROL32(d, 8);  c += d; b ^= c; b = ROL32(b, 7);

static void chacha_block(const uint8_t key[32], uint32_t ctr, const uint8_t nonce[12], uint8_t out[64])
{
    uint32_t s[16], x[16];
    s[0] = 0x61707865; s[1] = 0x3320646e; s[2] = 0x79622d32; s[3] = 0x6b206574;
    for (int i = 0; i < 8; i++) s[4 + i] = rd32le(key + 4 * i);
    s[12] = ctr;
    for (int i = 0; i < 3; i++) s[13 + i] = rd32le(nonce + 4 * i);
    for (int i = 0; i < 16; i++) x[i] = s[i];
    for (int r = 0; r < 10; r++) {
        QR(x[0], x[4], x[8],  x[12]) QR(x[1], x[5], x[9],  x[13])
        QR(x[2], x[6], x[10], x[14]) QR(x[3], x[7], x[11], x[15])
        QR(x[0], x[5], x[10], x[15]) QR(x[1], x[6], x[11], x[12])
        QR(x[2], x[7], x[8],  x[13]) QR(x[3], x[4], x[9],  x[14])
    }
    for (int i = 0; i < 16; i++) wr32le(out + 4 * i, x[i] + s[i]);
    ck_wipe(x, sizeof x); ck_wipe(s, sizeof s);
}

static void chacha_xor(const uint8_t key[32], uint32_t ctr, const uint8_t nonce[12],
                       const uint8_t *in, uint8_t *out, size_t n)
{
    uint8_t ks[64];
    while (n) {
        size_t take = n > 64 ? 64 : n;
        chacha_block(key, ctr++, nonce, ks);
        for (size_t i = 0; i < take; i++) out[i] = in[i] ^ ks[i];
        in += take; out += take; n -= take;
    }
    ck_wipe(ks, sizeof ks);
}

typedef struct { uint32_t r[5], h[5], pad[4]; uint8_t buf[16]; uint32_t left; } poly_t;

static void poly_blocks(poly_t *st, const uint8_t *m, size_t n, uint32_t hibit)
{
    const uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
    const uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
    while (n >= 16) {
        uint64_t d0, d1, d2, d3, d4; uint32_t c;
        h0 += rd32le(m) & 0x3ffffff;
        h1 += (rd32le(m + 3) >> 2) & 0x3ffffff;
        h2 += (rd32le(m + 6) >> 4) & 0x3ffffff;
        h3 += (rd32le(m + 9) >> 6) & 0x3ffffff;
        h4 += (rd32le(m + 12) >> 8) | hibit;
        d0 = (uint64_t)h0*r0 + (uint64_t)h1*s4 + (uint64_t)h2*s3 + (uint64_t)h3*s2 + (uint64_t)h4*s1;
        d1 = (uint64_t)h0*r1 + (uint64_t)h1*r0 + (uint64_t)h2*s4 + (uint64_t)h3*s3 + (uint64_t)h4*s2;
        d2 = (uint64_t)h0*r2 + (uint64_t)h1*r1 + (uint64_t)h2*r0 + (uint64_t)h3*s4 + (uint64_t)h4*s3;
        d3 = (uint64_t)h0*r3 + (uint64_t)h1*r2 + (uint64_t)h2*r1 + (uint64_t)h3*r0 + (uint64_t)h4*s4;
        d4 = (uint64_t)h0*r4 + (uint64_t)h1*r3 + (uint64_t)h2*r2 + (uint64_t)h3*r1 + (uint64_t)h4*r0;
        c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffff;
        d1 += c; c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffff;
        d2 += c; c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffff;
        d3 += c; c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffff;
        d4 += c; c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffff;
        h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
        m += 16; n -= 16;
    }
    st->h[0] = h0; st->h[1] = h1; st->h[2] = h2; st->h[3] = h3; st->h[4] = h4;
}

static void poly_init(poly_t *st, const uint8_t key[32])
{
    st->r[0] = rd32le(key) & 0x3ffffff;
    st->r[1] = (rd32le(key + 3) >> 2) & 0x3ffff03;
    st->r[2] = (rd32le(key + 6) >> 4) & 0x3ffc0ff;
    st->r[3] = (rd32le(key + 9) >> 6) & 0x3f03fff;
    st->r[4] = (rd32le(key + 12) >> 8) & 0x00fffff;
    for (int i = 0; i < 5; i++) st->h[i] = 0;
    for (int i = 0; i < 4; i++) st->pad[i] = rd32le(key + 16 + 4 * i);
    st->left = 0;
}

static void poly_update(poly_t *st, const uint8_t *m, size_t n)
{
    while (n) {
        uint32_t take = 16 - st->left;
        if (take > n) take = (uint32_t)n;
        cpy(st->buf + st->left, m, take);
        st->left += take; m += take; n -= take;
        if (st->left == 16) { poly_blocks(st, st->buf, 16, 1u << 24); st->left = 0; }
    }
}

static void poly_pad16(poly_t *st)
{
    if (st->left) {
        while (st->left < 16) st->buf[st->left++] = 0;
        poly_blocks(st, st->buf, 16, 1u << 24);
        st->left = 0;
    }
}

static void poly_finish(poly_t *st, uint8_t tag[16])
{
    uint32_t h0, h1, h2, h3, h4, c, g0, g1, g2, g3, g4, mask;
    uint64_t f;
    if (st->left) {                                   /* not used by AEAD (always padded) */
        st->buf[st->left++] = 1;
        while (st->left < 16) st->buf[st->left++] = 0;
        poly_blocks(st, st->buf, 16, 0);
    }
    h0 = st->h[0]; h1 = st->h[1]; h2 = st->h[2]; h3 = st->h[3]; h4 = st->h[4];
    c = h1 >> 26; h1 &= 0x3ffffff; h2 += c; c = h2 >> 26; h2 &= 0x3ffffff;
    h3 += c; c = h3 >> 26; h3 &= 0x3ffffff; h4 += c; c = h4 >> 26; h4 &= 0x3ffffff;
    h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
    g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;
    g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
    g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
    g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
    g4 = h4 + c - (1u << 26);
    mask = (g4 >> 31) - 1;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1; h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;
    h0 = (h0 | (h1 << 26)); h1 = ((h1 >> 6) | (h2 << 20));
    h2 = ((h2 >> 12) | (h3 << 14)); h3 = ((h3 >> 18) | (h4 << 8));
    f = (uint64_t)h0 + st->pad[0]; wr32le(tag, (uint32_t)f);
    f = (uint64_t)h1 + st->pad[1] + (f >> 32); wr32le(tag + 4, (uint32_t)f);
    f = (uint64_t)h2 + st->pad[2] + (f >> 32); wr32le(tag + 8, (uint32_t)f);
    f = (uint64_t)h3 + st->pad[3] + (f >> 32); wr32le(tag + 12, (uint32_t)f);
}

static void aead_tag(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadlen,
                     const uint8_t *ct, size_t n, uint8_t tag[16])
{
    uint8_t blk[64], lens[16]; poly_t st;
    chacha_block(key, 0, nonce, blk);
    poly_init(&st, blk);
    poly_update(&st, aad, aadlen); poly_pad16(&st);
    poly_update(&st, ct, n);       poly_pad16(&st);
    set0(lens, 16);
    wr32le(lens, (uint32_t)aadlen); wr32le(lens + 8, (uint32_t)n);
    poly_update(&st, lens, 16);
    poly_finish(&st, tag);
    ck_wipe(blk, sizeof blk); ck_wipe(&st, sizeof st);
}

void ck_aead_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadlen,
                  const uint8_t *pt, size_t n, uint8_t *ct, uint8_t tag[16])
{
    chacha_xor(key, 1, nonce, pt, ct, n);
    aead_tag(key, nonce, aad, aadlen, ct, n, tag);
}

/* The tag is compared in constant time, before anything is decrypted. */
int ck_aead_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadlen,
                 const uint8_t *ct, size_t n, const uint8_t tag[16], uint8_t *pt)
{
    uint8_t t[16]; uint8_t diff = 0;
    aead_tag(key, nonce, aad, aadlen, ct, n, t);
    for (int i = 0; i < 16; i++) diff |= t[i] ^ tag[i];
    if (diff) return 0;
    chacha_xor(key, 1, nonce, ct, pt, n);
    return 1;
}

/* ======================= Wallet file ======================= */
void ck_wallet_header(uint8_t f[CK_WALLET_SIZE], const uint8_t rnd[28], const uint8_t pk[32])
{
    set0(f, CK_WALLET_SIZE);
    f[0] = 'C'; f[1] = 'H'; f[2] = 'K'; f[3] = 'W'; f[4] = 1;
    wr32le(f + 8, CK_KDF_ITERS);
    cpy(f + 12, rnd, 16);          /* salt */
    cpy(f + 28, rnd + 16, 12);     /* nonce */
    cpy(f + 40, pk, 32);
}

void ck_wallet_seal(uint8_t f[CK_WALLET_SIZE], const uint8_t key[32], const uint8_t ent[CK_ENT_BYTES])
{
    ck_aead_seal(key, f + 28, f, 72, ent, CK_ENT_BYTES, f + 72, f + 88);
}

int ck_wallet_open(const uint8_t f[CK_WALLET_SIZE], const uint8_t key[32], uint8_t ent[CK_ENT_BYTES])
{
    return ck_aead_open(key, f + 28, f, 72, f + 72, CK_ENT_BYTES, f + 88, ent);
}

int ck_wallet_valid(const uint8_t f[CK_WALLET_SIZE])
{
    return f[0] == 'C' && f[1] == 'H' && f[2] == 'K' && f[3] == 'W' && f[4] == 1;
}

uint32_t ck_wallet_iters(const uint8_t f[CK_WALLET_SIZE]) { return rd32le(f + 8); }
