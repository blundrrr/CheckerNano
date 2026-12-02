# Checker Nano ↔ Desktop

NanoApps exposes no USB API and the iPod has no serial port, so the channel is the **disk** (PC → iPod)
and the **trace ring in DRAM** (iPod → PC). The PC mounts and ejects by itself; the user never has to choose anything.

## Flow
1. The iPod is plugged in with the app open → it stays on "Connected". The PC reads the address from `/Data/Checker/wallet.dat`
   (public key in the clear, bytes 40..72) and follows the balance.
2. `withdraw`: the PC builds the tx, writes `/Data/Checker/inbox.bin` (BALANCE + SIGN_REQ), runs `sync`, then **`diskutil eject`**.
3. The iPod takes its disk back, the app finds `inbox.bin` (polled every 1.5 s) and deletes it, parses the tx **on the device**,
   asks for the PIN, signs, wipes the secrets and publishes the signature in the trace ring.
4. The PC (cable still plugged in, iPod ejected, no "Connected" screen) reads the ring with `ipod_sg_raw auto c6 98 02`
   (peek, read-only), verifies the ed25519 signature and broadcasts it on-chain.
5. The PC reloads the disk (`1b 00 00 00 03 00`), writes `inbox.bin` with BALANCE + RESULT, and ejects again.
   When the desktop app quits: last balance + eject, so the iPod is free again.

## Frames (inside inbox.bin, one or more back to back)
`C4 4B | type | len (u16 LE) | payload | crc16-CCITT (u16 LE)` (the CRC covers type+len+payload).

| type | dir | payload |
|---|---|---|
| 0x10 BALANCE | PC→iPod | lamports u64, usd_cents u32, flags u8 (bit0 = synced just now) |
| 0x11 SYNC | PC→iPod | start u32, end u32 (seconds since 1970, the PC's LOCAL time), flags u8 (bit0 = session closed) |
| 0x20 SIGN_REQ | PC→iPod | idlen, id, msglen u16, msg (Solana message), optional fee u64 LE (lamports) |
| 0x22 RESULT | PC→iPod | idlen, id, status (0 ok / 1 failed / 2 unknown), siglen, sig base58 |
| 0x01/0x02/0x21/0x30/0x31 | — | HELLO/ACK/SIGN_RES/PING/PONG: no longer used (kept in the code for compatibility) |

## Network fee in SIGN_REQ
The Send screen on the iPod shows the network fee under the amount. The iPod cannot read the chain, so the desktop sends it as an
**optional last field of SIGN_REQ**: a `u64` little-endian in lamports, the real fee of the exact message (`getFeeForMessage`).
There is no later frame that updates it: if the field is missing the iPod shows "Waiting for desktop" for the whole request.

- The payload is accepted with exactly two lengths: `3 + idlen + msglen` (no fee) or that plus 8 (with fee). Any other length is dropped.
- The desktop is not trusted: the iPod computes an upper bound from the message, `5000 + ceil(computeUnitLimit * computeUnitPrice / 1e6)` lamports
  (limit defaults to 1,400,000 without `SetComputeUnitLimit`), and refuses the request ("Fee does not match the transaction.") if the reported fee is above it.
  A lower fee is accepted and shown. The bound is only a ceiling: the iPod does not verify the fee on-chain.
- Also enforced by the iPod: priority fee at most 0.005 SOL, compute unit limit at most 1,400,000, each compute budget instruction at most once.
  Messages that set a compute unit price should include `SetComputeUnitLimit` too.
- Where the desktop gets the fee: the backend returns `feeLamports` from `/checker/withdraw/prepare`
  (read with `getFeeForMessage`, `null` if it could not); if it is missing, `lib/fee.js` asks the RPC itself (`CHECKER_RPC`).
  If nobody can read it the request goes out without a fee. If the fee is above the bound the desktop does not send the request at all.
- Size limits: payload up to 1400 bytes including the fee, `inbox.bin` up to 1600 bytes.

## iPod → PC reply (trace ring, public data only)
The ring is the one from the NanoApps resident (fw 1.1.2): report at `0x086c9b84` (magic `0x32505452` at +0x2c), ring pointer at +0x150;
ring = 16-byte header (`HBTR`, idx, count, seq) + 256 entries of 16 bytes (tag[8], v1, v2). `tok` = crc16(id) as 4 hex digits.

| entry | tag | v1 | v2 |
|---|---|---|---|
| signature, 8 entries | `CK<tok>D0`…`D7` | 4 bytes LE of the signature | 4 bytes LE of the signature |
| header (written last) | `CK<tok>H<status>` (0 signed, 1 rejected, 2 cancelled) | crc16(signature) or 0 | `0x31524B43` ('CKR1') |

The group is republished every 2 s until the RESULT arrives (or 140 s pass), so noise in the ring or a late read can't lose it.

## Sync session (desktop → iPod)
A sync session runs from the moment the desktop recognises the iPod (cable in) to the moment it's unplugged. Only the desktop knows
those two instants, so it writes them to the iPod with a `SYNC` frame every time it writes to the disk (first connection, balance change, signature, app exit).
- While the session is open the frame carries the same `start` and a newer `end`: the iPod updates the entry instead of duplicating it.
- `end` = the last moment the iPod was seen (presence watcher, ~2.5 s). An unplugged cable can't be written to: the close
  (`flags` bit0 = 1) arrives on the next connection, or right away on app exit if the iPod is still attached.
- A session left open in the local file (app closed badly) is closed at its last known `end` on the next connection.
- The iPod keeps the last 5 in `/Data/Checker/sync.dat` (46 bytes, public data) and shows them in Settings > Device > "Synced with desktop".
  The sessions of the app being opened on the iPod (`log.dat`, device time) are a separate list: "Opened on iPod".

## Battery (iPod → desktop)
Same trace ring, `CKBATT` entry (8 characters, trailing spaces): `v1 = percent | charging<<8 | level(0..15)<<12 | 0x4254<<16`,
`v2 = millivolts | beat<<16`. The app publishes it at startup, when level/charging change, and every 10 s; the `beat` goes up on every publication:
if the desktop sees it stuck for ~35 s, the value is the last known one (app closed), not a live one. Read with a peek like the signature (also while the iPod is ejected).
Percentage = OS level 0..15 → `(level*100+7)/15` (steps of ~6.7 %).

## Security
The PC is untrusted for **transactions** (the iPod parses and displays them, whitelist in `ck_tx.c`, PIN on the device).
It is NOT untrusted for **confidentiality**: `peek` reads any DRAM address, so a compromised PC could read
the seed/PIN while they sit in memory during signing. See the [README](../README.md#security-model-and-known-limitations) and [SECURITY.md](../SECURITY.md):
for now, use test-only keys and negligible amounts.
