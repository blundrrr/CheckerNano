'use strict';
// Network fee of a transaction message, for the iPod's Send screen.
//
// The iPod shows the fee next to the amount, but it cannot read the chain. The desktop reads it (the backend does it
// first, see backend.prepare, and this module is the fallback) and sends it as the optional last field of SIGN_REQ.
// The iPod accepts a fee only if it does not exceed what the message itself allows:
//   max = 5000 lamports per signature (the wallet signs once) + ceil(computeUnitLimit * computeUnitPrice / 1e6)
// with the compute unit limit defaulting to 1,400,000 when the message has no SetComputeUnitLimit.
// maxFeeLamports() mirrors that rule (ck_tx.c on the device), so the desktop never sends a fee the iPod would refuse.
const BASE_FEE = 5000n;
const MAX_PRIO = 5000000n;          // 0.005 SOL: largest priority fee the iPod accepts
const MAX_CU_LIMIT = 1400000n;      // protocol maximum compute units per transaction
const RPC = process.env.CHECKER_RPC || 'https://api.mainnet-beta.solana.com';

const ALPHABET = '123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz';
function b58decode(s) {
  let n = 0n; for (const c of s) n = n * 58n + BigInt(ALPHABET.indexOf(c));
  let hex = n.toString(16); if (hex.length % 2) hex = '0' + hex;
  let zeros = 0; for (const c of s) { if (c === '1') zeros++; else break; }
  return Buffer.concat([Buffer.alloc(zeros), Buffer.from(hex === '00' ? '' : hex, 'hex')]);
}
const COMPUTE_BUDGET = b58decode('ComputeBudget111111111111111111111111111111');

// Reads a Solana compact-u16 at offset o: returns [value, bytesUsed].
function cu16(b, o) {
  let v = 0, shift = 0;
  for (let i = 0; i < 3; i++) {
    if (o + i >= b.length) throw new Error('truncated');
    const x = b[o + i]; v |= (x & 0x7f) << shift;
    if (!(x & 0x80)) return [v, i + 1];
    shift += 7;
  }
  throw new Error('bad compact-u16');
}

// Largest fee (BigInt lamports) the network can charge for a legacy message, or null if the message cannot be
// understood or breaks the iPod's rules (versioned message, other than one signature, duplicate or oversized
// compute budget settings, priority fee above 0.005 SOL). In every null case the iPod would refuse it on its own.
function maxFeeLamports(msg) {
  try {
    if (!Buffer.isBuffer(msg) || msg.length < 4 || msg[0] & 0x80 || msg[0] !== 1) return null;
    let o = 3; let [nKeys, u] = cu16(msg, o); o += u;
    const keys = []; for (let i = 0; i < nKeys; i++) { keys.push(msg.subarray(o, o + 32)); o += 32; }
    o += 32;                                            // recent blockhash
    const [nIx, u2] = cu16(msg, o); o += u2;
    let limit = null, price = null;
    for (let i = 0; i < nIx; i++) {
      const prog = msg[o++]; const [nAcc, u3] = cu16(msg, o); o += u3 + nAcc;
      const [nData, u4] = cu16(msg, o); o += u4; const d = msg.subarray(o, o + nData); o += nData;
      if (!keys[prog] || !keys[prog].equals(COMPUTE_BUDGET)) continue;
      if (nData === 5 && d[0] === 2) { if (limit !== null) return null; limit = BigInt(d.readUInt32LE(1)); }
      else if (nData === 9 && d[0] === 3) { if (price !== null) return null; price = d.readBigUInt64LE(1); }
    }
    if (limit !== null && limit > MAX_CU_LIMIT) return null;
    const units = limit === null ? MAX_CU_LIMIT : limit;
    let prio = 0n;
    if (price) {
      const micro = price * units;
      if (micro > MAX_PRIO * 1000000n) return null;
      prio = (micro + 999999n) / 1000000n;              // rounded up
    }
    return BASE_FEE + prio;
  } catch { return null; }
}

// Fallback: ask the RPC for the fee of this exact message. Returns BigInt lamports or null.
async function feeOnChain(msg, url = RPC) {
  const r = await fetch(url, { method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'getFeeForMessage', params: [msg.toString('base64'), { commitment: 'confirmed' }] }) });
  const j = await r.json();
  const v = j && j.result && j.result.value;
  return Number.isSafeInteger(v) && v >= 0 ? BigInt(v) : null;
}

// Decides which fee goes into SIGN_REQ.
//   reported: what the backend returned (decimal string or number) or null/undefined.
//   fetchFee: fallback reader, injectable for tests.
// Returns { fee: BigInt|null, max: BigInt|null }. fee is null when nobody could read it: the request is then sent
// without a fee and the iPod shows "Waiting for desktop". Throws if the fee exceeds what the message allows, because
// the iPod would refuse the whole request and the user would only see a generic rejection.
async function resolveFee(msg, reported, fetchFee = feeOnChain) {
  const max = maxFeeLamports(msg);
  if (max === null) return { fee: null, max };          // cannot verify against the message: never send an unchecked fee
  let fee = null;
  if (reported !== null && reported !== undefined && /^\d{1,19}$/.test(String(reported))) fee = BigInt(reported);
  if (fee === null) { try { fee = await fetchFee(msg); } catch { fee = null; } }
  if (fee === null) return { fee: null, max };
  if (fee > max) throw new Error('Network fee does not match the transaction');
  return { fee, max };
}

module.exports = { maxFeeLamports, resolveFee, feeOnChain, b58decode, BASE_FEE };
