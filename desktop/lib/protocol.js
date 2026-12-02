'use strict';
// PC <-> iPod framing. Binary and deliberately simple, so the C side on the iPod can parse it without any JSON.
// frame = C4 4B | type u8 | len u16 LE | payload[len] | crc16 u16 LE (CCITT, over type+len+payload)
// The authoritative description lives in PROTOCOL.md; keep the two in sync.
const MAGIC = Buffer.from([0xC4, 0x4B]);
const T = {
  HELLO: 0x01,      // iPod -> PC : pubkey[32], proto u8
  HELLO_ACK: 0x02,  // PC -> iPod : proto u8
  BALANCE: 0x10,    // PC -> iPod : lamports u64 LE, usd_cents u32 LE, flags u8 (bit0 = live)
  SYNC: 0x11,       // PC -> iPod : start u32 LE, end u32 LE (seconds since 1970, the PC's LOCAL time), flags u8 (bit0 = session closed)
  SIGN_REQ: 0x20,   // PC -> iPod : idlen u8, id, msglen u16 LE, msg (serialized Solana message), optional fee u64 LE (lamports)
  SIGN_RES: 0x21,   // iPod -> PC : idlen u8, id, status u8, sig[64]  (status 0=ok 1=rejected 2=cancelled)
  RESULT: 0x22,     // PC -> iPod : idlen u8, id, status u8 (0=confirmed 1=failed 2=unknown), siglen u8, sig base58
  PING: 0x30, PONG: 0x31,
};
// HELLO/HELLO_ACK/SIGN_RES/PING/PONG are no longer used on the wire (the answer now comes back through the trace ring);
// they stay here for compatibility.
const PROTO = 1;
const MAX_PAYLOAD = 1400;

function crc16(buf) {
  let c = 0xFFFF;
  for (const b of buf) { c ^= b << 8; for (let i = 0; i < 8; i++) c = (c & 0x8000) ? ((c << 1) ^ 0x1021) & 0xFFFF : (c << 1) & 0xFFFF; }
  return c;
}
function encode(type, payload = Buffer.alloc(0)) {
  if (payload.length > MAX_PAYLOAD) throw new Error('payload too large');
  const h = Buffer.alloc(3); h[0] = type; h.writeUInt16LE(payload.length, 1);
  const body = Buffer.concat([h, payload]);
  const crc = Buffer.alloc(2); crc.writeUInt16LE(crc16(body));
  return Buffer.concat([MAGIC, body, crc]);
}
// Streaming parser: resynchronises by itself after lost bytes or a bad CRC (it just skips past the magic and keeps scanning).
class Decoder {
  constructor(onFrame) { this.buf = Buffer.alloc(0); this.onFrame = onFrame; }
  push(chunk) {
    this.buf = Buffer.concat([this.buf, chunk]);
    for (;;) {
      const i = this.buf.indexOf(MAGIC);
      if (i < 0) { this.buf = this.buf.subarray(Math.max(0, this.buf.length - 1)); return; }   // keep the last byte: it might be half a magic
      if (i > 0) this.buf = this.buf.subarray(i);
      if (this.buf.length < 5) return;
      const len = this.buf.readUInt16LE(3);
      if (len > MAX_PAYLOAD) { this.buf = this.buf.subarray(2); continue; }
      const total = 2 + 3 + len + 2;
      if (this.buf.length < total) return;
      const body = this.buf.subarray(2, 5 + len);
      if (crc16(body) === this.buf.readUInt16LE(5 + len)) {
        this.onFrame(this.buf[2], Buffer.from(this.buf.subarray(5, 5 + len)));
        this.buf = this.buf.subarray(total);
      } else this.buf = this.buf.subarray(2);
    }
  }
}
// ms (UTC) -> seconds since 1970 on the PC's LOCAL clock. The iPod reads its own RTC as local time, so using the same
// base here keeps the "synced at" times on the device consistent with what the user sees on their wall clock.
const localSecs = (ms) => Math.max(0, Math.floor(ms / 1000) - new Date(ms).getTimezoneOffset() * 60);
const idBuf = (id) => { const b = Buffer.from(id, 'ascii'); return Buffer.concat([Buffer.from([b.length]), b]); };
const msgs = {
  helloAck: () => encode(T.HELLO_ACK, Buffer.from([PROTO])),
  balance(lamports, usdCents, live = true) {
    const p = Buffer.alloc(13); p.writeBigUInt64LE(BigInt(lamports), 0); p.writeUInt32LE(Math.min(usdCents, 0xFFFFFFFF), 8); p[12] = live ? 1 : 0;
    return encode(T.BALANCE, p);
  },
  // Sync session: from the moment the iPod is recognised (start) to the moment it's unplugged (end, closed=true).
  // While it's open we keep resending the same start with a newer end, so the iPod updates the entry instead of duplicating it.
  sync(startMs, endMs, closed = false) {
    const p = Buffer.alloc(9); p.writeUInt32LE(localSecs(startMs), 0); p.writeUInt32LE(localSecs(Math.max(startMs, endMs)), 4); p[8] = closed ? 1 : 0;
    return encode(T.SYNC, p);
  },
  // fee (lamports, optional) goes at the very end of the payload. The iPod accepts exactly two payload lengths,
  // 3 + idlen + msglen without the fee and 8 bytes more with it, and shows "Waiting for desktop" when it is absent.
  signReq(id, msg, fee = null) {
    const l = Buffer.alloc(2); l.writeUInt16LE(msg.length);
    const parts = [idBuf(id), l, msg];
    if (fee !== null && fee !== undefined) {
      const f = BigInt(fee); if (f < 0n || f >= 1n << 64n) throw new RangeError('fee out of range');
      const b = Buffer.alloc(8); b.writeBigUInt64LE(f); parts.push(b);
    }
    return encode(T.SIGN_REQ, Buffer.concat(parts));
  },
  result(id, status, sig = '') { return encode(T.RESULT, Buffer.concat([idBuf(id), Buffer.from([status, sig.length]), Buffer.from(sig, 'ascii')])); },
};
function parse(type, p) {
  if (type === T.HELLO) return { pubkey: p.subarray(0, 32), proto: p[32] };
  if (type === T.SYNC) return { start: p.readUInt32LE(0), end: p.readUInt32LE(4), closed: (p[8] & 1) === 1 };
  if (type === T.SIGN_REQ) {                          // same length rule as the iPod: anything else is dropped
    const n = p[0], ml = p.readUInt16LE(1 + n), base = 3 + n + ml;
    if (p.length !== base && p.length !== base + 8) return null;
    return { id: p.subarray(1, 1 + n).toString('ascii'), msg: p.subarray(3 + n, base), fee: p.length === base + 8 ? p.readBigUInt64LE(base) : null };
  }
  if (type === T.SIGN_RES) { const n = p[0]; return { id: p.subarray(1, 1 + n).toString('ascii'), status: p[1 + n], sig: p.subarray(2 + n, 66 + n) }; }
  return {};
}
module.exports = { T, PROTO, Decoder, encode, msgs, parse, crc16, localSecs };
