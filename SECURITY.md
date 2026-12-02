# Security — Checker Nano 7

[Back to the project README](README.md) · [The security challenge](CHALLENGE.md)

> [!CAUTION]
> Lite Beta v0.1.0 is a test-only release. It is not a production hardware wallet and has not been independently security-audited. Never deposit funds you cannot afford to lose.

## Security model and known limitations

### What the implementation is designed to do

Checker implements established formats and algorithms in its own C code (`src/checker/ck_crypto.c` and `ck_crypto.h`), rather than using a proprietary format for blockchain keys. These are Checker implementations, not cryptographic services provided or certified by NanoApps:

| Component | Current implementation |
| --- | --- |
| Recovery phrase | [BIP39](https://github.com/bitcoin/bips/blob/master/bip-0039.mediawiki), 12 words derived from a 16-byte pool output; actual entropy is not established |
| Derivation | BIP39 seed and [SLIP-0010](https://github.com/satoshilabs/slips/blob/master/slip-0010.md) Ed25519, `m/44'/501'/0'/0'` |
| Signing | Ed25519, locally on the iPod, over the serialized [Solana transaction message](https://solana.com/developers/docs/core/transactions/transaction-structure) |
| PIN-based key derivation | PBKDF2-HMAC-SHA512, 50,000 iterations |
| PIN attempt limiting | Persistent lockout ladder (1, 3, 5, 15, 30, 60, 90, 120 minutes), then shorter cycles with 25% longer lockouts |
| Encrypted wallet storage | ChaCha20-Poly1305 ([RFC 8439](https://www.rfc-editor.org/rfc/rfc8439)), encrypted recovery entropy with public-key header |
| Transaction review | Device-side message parsing with restricted supported instruction types, a capped priority fee and an upper bound for the network fee |
| Signature verification | Desktop and backend verify before broadcast |

The normal protocol transfers only public wallet data, unsigned messages, signatures and status. The iPod does not need a direct internet connection to sign. The implementation attempts to clear sensitive buffers after use. The standard recovery format is intended to allow recovery outside Checker Nano 7, in compatible Solana wallet software supporting the same derivation path. External recovery has to be verified separately with disposable test keys; do not assume that a backup guarantees successful recovery.

Keeping the iPod under your control, protecting the recovery phrase and PIN, and using a trusted computer reduce some risks. However, **physical possession and standard Solana-compatible cryptography do not establish security against remote or local attackers**. The design is experimental and the cryptographic implementation, entropy source, device runtime and full transport have not been independently audited.

### Known risks

- **USB debug access — critical:** The [NanoApps debugging documentation](https://github.com/nfzerox/NanoApps#debugging) describes raw DRAM reads at arbitrary addresses. Checker uses this mechanism to retrieve public signatures, but the capability is not restricted to the signature ring. A malicious or compromised USB host may read PINs, recovery material or private keys while they are present in memory. The upstream development tools also support memory writes and executing development code, which further undermine the trust boundary. The iPod must not be regarded as an isolated secure signer.
- **Entropy quality:** Checker does not use a hardware random-number generator, and no dedicated cryptographic RNG API was identified in the public [NanoApps SDK header](https://github.com/nfzerox/NanoApps/blob/main/sdk/hb_sdk.h) reviewed for this release. This is not a claim that the hardware lacks an RNG. The app mixes touch coordinates, the uptime counter (`hb_time_uptime_us()`) and raw accelerometer readings (`hb_accel_read_raw()`) in a SHA-512 pool. It requires 120 qualifying touch samples and extracts 16 bytes from the pool. Neither the sample count nor the output length establishes 128 bits of unpredictable entropy. The sensor readings may be correlated or predictable; entropy estimation and validation remain necessary.
- **PIN protection:** the PIN is 6 digits by default and can be set to 4, so the search space is small (10^6 or 10^4 combinations). An attacker who copies the encrypted wallet file may attempt offline guessing; PBKDF2 slows such attempts but does not prevent them. The attempt limiter is enforced only by the app: its state is kept in a plain file (`lock.dat`) with no integrity protection, so anyone with filesystem access can reset it, and it does not apply to offline guessing. The lockout countdown uses the device uptime and advances only while Checker is open.
- **No verified secure hardware boundary:** secure element isolation, secure boot guarantees for this modified environment, tamper resistance, side-channel protection and hardware-backed key storage have not been established.
- **Transaction parsing and review:** the parser rejects unknown instructions, unsupported messages, additional signers and address lookup tables in supported versioned messages, but this is not a complete transaction security policy. The accounts of an Associated Token Account creation are not matched against the transfer destination. The displayed fee comes from the desktop and is only checked against an upper bound computed from the message. Account relationships, ancillary instructions, precision and the information displayed to the user require further review. A compromised backend or desktop could attempt to exploit these limitations.
- **Storage and recovery:** buffer wiping and encrypted storage are best-effort software protections. Flash wear leveling, filesystem caches, runtime copies and crashes may leave recoverable data. Deleting a file is not verified secure erasure. Lost or corrupted data may be unrecoverable without a valid recovery phrase.
- **USB and runtime reliability:** native connection screens, mounting/ejecting, cached filesystem entries, timeouts, firmware differences or crashes may interrupt operations. A device may hang or need recovery; confirmation feedback may be delayed or unknown.
- **Open source is transparency, not proof:** source availability permits inspection and independent builds, but does not establish that a distributed binary, hosted service or dependency is trustworthy or free of vulnerabilities.

### Responsible use

Treat Lite Beta v0.1.0 exclusively as a test environment for Solana transaction signing and a fun homebrew research experiment, not as a device for keeping funds. Generate a fresh disposable seed, preferably on devnet once properly configured. If you experiment on mainnet, use only a negligible amount whose total loss would have no financial impact on you, and do not leave funds on the device for ongoing custody. Keep your recovery words offline and private. Never type them into Checker Desktop, the backend, a website or a support chat.

These restrictions apply to the current release regardless of the project's future ambitions. Successful test transfers demonstrate functionality, not security.

This software is provided **AS IS**, without warranties, including warranties of security, reliability, merchantability or fitness for a particular purpose. To the maximum extent permitted by applicable law, the author and contributors disclaim liability for loss of funds, data loss, unauthorized transactions, device damage or other harm arising from use of the software. You are responsible for deciding whether to use it and for safeguarding your own keys and funds. Nothing in this notice excludes rights or liabilities that cannot lawfully be excluded.

If you discover a vulnerability, please contact the [maintainer privately](README.md#author-and-contact) before publishing exploit details. Do not use other people's devices or funds to demonstrate it.

