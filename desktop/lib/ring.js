'use strict';
// Reading results back from the iPod's trace ring (NanoApps hb_trace).
// The iPod can't talk to us over USB, so its app writes small tagged entries into a ring buffer in DRAM and we peek at it.
// The entry format is produced by ck_usb.c on the device; see PROTOCOL.md. Everything here is a pure function,
// so it can be tested without an iPod (test/fixtures/ring-from-c.bin is a ring dumped from the real C code).
const { crc16 } = require('./protocol');

const REPORT = 0x086c9b84;          // boot report of the NanoApps resident (fw 1.1.2), same address `./start trace` uses
const REPORT_MAGIC_AT = 0x2c, REPORT_MAGIC = 0x32505452, RING_PTR_AT = 0x150;
const RING_MAGIC = 0x48425452, RING_MAX = 256, RING_BYTES = 16 + 16 * RING_MAX;   // 16-byte header + 256 entries of 16 bytes
const PUB_MAGIC = 0x31524B43;       // 'CKR1': marks a signature header as published by the Checker app
const RING_LO = 0x08d00000, RING_HI = 0x0a000000;   // sanity window for the ring pointer; anything outside is garbage

// Finds the ring's address by reading the resident's boot report. Throws with a useful message if it isn't there.
function ringAddress(report) {
  if (report.length < 0x154 || report.readUInt32LE(REPORT_MAGIC_AT) !== REPORT_MAGIC)
    throw new Error('NanoApps boot report not found (is the NanoApps resident installed?)');
  const a = report.readUInt32LE(RING_PTR_AT);
  if (a < RING_LO || a >= RING_HI - RING_BYTES) throw new Error('the resident has not published a trace ring');
  return a;
}

// Ring (4112 bytes) -> entries in chronological order, oldest first.
// `idx` is the next slot to write and `count` the total ever written: once count >= RING_MAX the oldest entry is at idx.
function parseRing(buf) {
  if (buf.length < RING_BYTES || buf.readUInt32LE(0) !== RING_MAGIC) return [];
  const idx = buf.readUInt32LE(4), count = buf.readUInt32LE(8);
  if (idx >= RING_MAX) return [];
  const n = Math.min(count, RING_MAX), out = [];
  for (let k = 0; k < n; k++) {
    const slot = count >= RING_MAX ? (idx + k) % RING_MAX : k;
    const o = 16 + slot * 16;
    out.push({ tag: buf.toString('latin1', o, o + 8).replace(/[ \0]+$/, ''), v1: buf.readUInt32LE(o + 8), v2: buf.readUInt32LE(o + 12) });
  }
  return out;
}

// Request ids can be long, but a ring tag is only 8 chars, so tags carry a 4-hex-digit token: crc16 of the id.
const tokenOf = (id) => crc16(Buffer.from(id, 'ascii')).toString(16).padStart(4, '0');

// Looks for the most recent result for `id`.  -> null | { status, sig: Buffer|null }
// A signature takes 8 entries (D0..D7, 8 bytes each) followed by a header entry (H<status>) written last. The header
// carries the CRC of the signature, so a group that was partly overwritten or read mid-write is detected and skipped.
function findResult(entries, id) {
  const tok = tokenOf(id), head = new RegExp(`^CK${tok}H(\\d)$`);
  for (let h = entries.length - 1; h >= 0; h--) {
    const m = head.exec(entries[h].tag);
    if (!m || entries[h].v2 !== PUB_MAGIC) continue;
    const status = Number(m[1]);
    if (status !== 0) return { status, sig: null };       // rejected / cancelled on the device: no signature to collect
    const sig = Buffer.alloc(64), have = new Array(8).fill(false);
    for (let k = h - 1; k >= 0 && !have.every(Boolean); k--) {      // for each D<i>, take the most recent entry before the header
      const d = /^CK([0-9a-f]{4})D([0-7])$/.exec(entries[k].tag);
      if (!d || d[1] !== tok || have[+d[2]]) continue;
      sig.writeUInt32LE(entries[k].v1, +d[2] * 8); sig.writeUInt32LE(entries[k].v2, +d[2] * 8 + 4); have[+d[2]] = true;
    }
    if (have.every(Boolean) && crc16(sig) === entries[h].v1) return { status: 0, sig };
    // incomplete or overwritten group: try an older header (the device republishes a fresh group every 2 s)
  }
  return null;
}

// Battery published by ck_usb.c (ck_usb_battery_tick): tag "CKBATT",
//   v1 = pct | charging<<8 | level(0..15)<<12 | 'TB'<<16
//   v2 = millivolts | beat<<16
// The beat goes up on every publication, which is how we tell a live value from a stale one left over in the ring.
const BATT_TAG = 'CKBATT', BATT_MAGIC = 0x4254;
function findBattery(entries) {
  for (let i = entries.length - 1; i >= 0; i--) {
    const e = entries[i];
    if (e.tag !== BATT_TAG || (e.v1 >>> 16) !== BATT_MAGIC) continue;
    const percent = e.v1 & 0xFF;
    if (percent > 100) continue;
    return { percent, charging: ((e.v1 >>> 8) & 1) === 1, level: (e.v1 >>> 12) & 15, mv: e.v2 & 0xFFFF, beat: e.v2 >>> 16 };
  }
  return null;
}

module.exports = { findBattery, BATT_TAG, REPORT, RING_BYTES, ringAddress, parseRing, findResult, tokenOf, PUB_MAGIC, RING_MAGIC };
