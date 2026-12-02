/*
 * Checker Nano - self-contained cryptography for the iPod nano 7G.
 * No libc, no external libraries, no 64-bit division. Host tests in test/
 * compare the results with independent implementations.
 *
 *   BIP39 (12 words) -> seed -> SLIP-0010 ed25519 m/44'/501'/0'/0'
 *   -> Solana address (base58 of the public key)
 *
 * Only the 16 bytes of BIP39 entropy are stored, encrypted with
 * ChaCha20-Poly1305 under a key derived from the PIN (PBKDF2-HMAC-SHA512).
 */
#ifndef CK_CRYPTO_H
#define CK_CRYPTO_H

#include <stdint.h>
#include <stddef.h>

#define CK_WORDS        12
#define CK_ENT_BYTES    16
#define CK_KDF_ITERS    50000u      /* PBKDF2 iterations for PIN -> key; stored in the file header */
#define CK_WALLET_SIZE  104

/* ---- hashing ---- */
typedef struct { uint64_t h[8]; uint8_t buf[128]; uint32_t n; uint64_t len; } ck_sha512_t;
void ck_sha512_init(ck_sha512_t *c);
void ck_sha512_update(ck_sha512_t *c, const void *d, size_t n);
void ck_sha512_final(ck_sha512_t *c, uint8_t out[64]);
void ck_sha512(const void *d, size_t n, uint8_t out[64]);
void ck_sha256(const void *d, size_t n, uint8_t out[32]);

/* ---- Resumable PBKDF2-HMAC-SHA512 (one 64-byte output block) ---- */
typedef struct {
    ck_sha512_t ictx, octx;
    uint8_t u[64], t[64];
    uint32_t done, total;
} ck_kdf_t;
void     ck_kdf_begin(ck_kdf_t *k, const void *pw, size_t pwlen,
                      const void *salt, size_t saltlen, uint32_t iters);
/* runs up to `n` iterations; returns 1 when finished */
int      ck_kdf_step(ck_kdf_t *k, uint32_t n);
void     ck_kdf_result(const ck_kdf_t *k, uint8_t out[64]);

/* ---- Entropy pool (no hardware RNG API: the caller feeds touch and timing data) ---- */
void ck_pool_init(void);
void ck_pool_add(const void *d, size_t n);
void ck_pool_add_u32(uint32_t v);
void ck_pool_extract(uint8_t out[CK_ENT_BYTES]);   /* also re-seeds the pool */

/* ---- BIP39 ---- */
const char *ck_word(int idx);                              /* 0..2047 */
void ck_entropy_to_words(const uint8_t ent[CK_ENT_BYTES], uint16_t idx[CK_WORDS]);
/* space-separated phrase; the seed is PBKDF2 of it with 2048 iterations */
void ck_mnemonic_string(const uint16_t idx[CK_WORDS], char *out, size_t cap);

/* ---- Solana ---- */
/* SLIP-0010 ed25519, path m/44'/501'/0'/0'. sk = 32-byte seed, pk = pubkey. */
void ck_solana_derive(const uint8_t seed64[64], uint8_t sk[32], uint8_t pk[32]);
void ck_ed25519_pubkey(const uint8_t sk[32], uint8_t pk[32]);
/* Deterministic ed25519 signature (64 bytes) of m. sk = 32-byte seed, pk = its public key. */
void ck_ed25519_sign(const uint8_t sk[32], const uint8_t pk[32],
                     const uint8_t *m, size_t n, uint8_t sig[64]);
void ck_b58_encode32(const uint8_t in[32], char out[45]);

/* ---- AEAD ---- */
void ck_aead_seal(const uint8_t key[32], const uint8_t nonce[12],
                  const uint8_t *aad, size_t aadlen,
                  const uint8_t *pt, size_t n, uint8_t *ct, uint8_t tag[16]);
int  ck_aead_open(const uint8_t key[32], const uint8_t nonce[12],
                  const uint8_t *aad, size_t aadlen,
                  const uint8_t *ct, size_t n, const uint8_t tag[16], uint8_t *pt);

/* ---- wallet file (104 bytes) ----
 * 0   "CHKW" | 4 ver=1 | 5..7 reserved
 * 8   kdf iterations (u32 LE)
 * 12  salt[16] | 28 nonce[12]
 * 40  public key[32]  (clear text; authenticated as AAD)
 * 72  ciphertext[16]  (BIP39 entropy) | 88 poly1305 tag[16]
 */
void ck_wallet_header(uint8_t f[CK_WALLET_SIZE], const uint8_t rnd[28], const uint8_t pk[32]);
void ck_wallet_seal(uint8_t f[CK_WALLET_SIZE], const uint8_t key[32],
                    const uint8_t ent[CK_ENT_BYTES]);
int  ck_wallet_open(const uint8_t f[CK_WALLET_SIZE], const uint8_t key[32],
                    uint8_t ent[CK_ENT_BYTES]);
int  ck_wallet_valid(const uint8_t f[CK_WALLET_SIZE]);
uint32_t ck_wallet_iters(const uint8_t f[CK_WALLET_SIZE]);

void ck_wipe(void *p, size_t n);

#endif
