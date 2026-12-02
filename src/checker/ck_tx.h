/*
 * On-device validation of Solana transaction messages.
 *
 * The desktop is untrusted. The iPod parses the exact bytes it is going to sign
 * and accepts only:
 *   - one required signature, with this wallet as fee payer
 *   - one transfer: either a System Program transfer from this wallet, or an
 *     SPL Token / Token-2022 Transfer or TransferChecked authorised by it
 *   - Associated Token Account creation funded by this wallet
 *   - Compute Budget SetComputeUnitLimit and SetComputeUnitPrice, at most one
 *     of each, with the resulting priority fee capped at CK_MAX_PRIO_LAMPORTS
 *
 * Everything else (approve, close account, set authority, unknown programs,
 * address lookup tables, trailing data) is refused.
 *
 * Fee: the parser computes an upper bound for the network fee from the message
 * alone (base fee plus priority fee). A fee reported by the desktop is accepted
 * for display only if it does not exceed that bound.
 *
 * Scope: the accounts of an ATA creation are not matched against the transfer
 * destination. See the "Security model and known limitations" section of the README.
 */
#ifndef CK_TX_H
#define CK_TX_H
#include <stdint.h>
#include <stddef.h>

#define CK_BASE_FEE_LAMPORTS   5000ULL       /* per signature; this wallet signs once */
#define CK_MAX_PRIO_LAMPORTS   5000000ULL    /* 0.005 SOL: largest accepted priority fee */
#define CK_MAX_CU_LIMIT        1400000u      /* protocol maximum compute units per transaction */

typedef struct {
    const char *err;            /* NULL when accepted */
    int      n_sol;             /* number of System transfers (max 1 accepted) */
    uint64_t sol_lamports;
    uint8_t  sol_to[32];
    int      n_spl;             /* number of token transfers (max 1 accepted) */
    uint64_t spl_amount;
    int      spl_decimals;      /* -1 if unknown (plain Transfer) */
    uint8_t  spl_to[32];        /* destination token account */
    int      spl_to_is_owner;        /* not set by the current parser: always 0 */
    uint8_t  spl_mint[32];
    int      spl_has_mint;
    int      creates_ata;
    uint64_t prio_lamports;     /* priority fee implied by the message (upper bound) */
    uint64_t fee_max_lamports;  /* base + priority: the most the network can charge for this message */
} ck_tx_info_t;

int  ck_tx_parse(const uint8_t *msg, size_t n, const uint8_t our_pk[32], ck_tx_info_t *out); /* 1 = ok */
/* v / 10^decimals as text, at most max_frac decimals (truncated), at least min_frac. */
void ck_fmt_units(uint64_t v, int decimals, int max_frac, int min_frac, char *out, size_t cap);
void ck_fmt_sol3(uint64_t lamports, char *out, size_t cap);   /* balance: rounded to 3 decimals */
#endif
