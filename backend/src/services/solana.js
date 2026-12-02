'use strict';

// Dependency-free Solana primitives: base58, legacy messages (SOL / SPL transfers), associated token
// accounts, ed25519 signature verification and transaction assembly.
// The backend never holds a private key: it builds the message, the device signs it, the backend verifies and sends.
const crypto = require('crypto');

const ALPHABET = '123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz';
const B58_MAP = new Map([...ALPHABET].map((c, i) => [c, BigInt(i)]));

function b58encode(buf) {
  let n = 0n;
  for (const b of buf) n = (n << 8n) | BigInt(b);
  let s = '';
  while (n > 0n) { s = ALPHABET[Number(n % 58n)] + s; n /= 58n; }
  for (const b of buf) { if (b === 0) s = '1' + s; else break; }
  return s;
}

function b58decode(str) {
  let n = 0n;
  for (const c of str) {
    const v = B58_MAP.get(c);
    if (v === undefined) throw new Error('bad base58');
    n = n * 58n + v;
  }
  const bytes = [];
  while (n > 0n) { bytes.unshift(Number(n & 0xffn)); n >>= 8n; }
  let zeros = 0;
  for (const c of str) { if (c === '1') zeros++; else break; }
  return Buffer.from([...new Array(zeros).fill(0), ...bytes]);
}

function pubkey(str) {
  const b = b58decode(str);
  if (b.length !== 32) throw new Error('bad pubkey');
  return b;
}

const SYSTEM_PROGRAM = Buffer.alloc(32);                                   // 111...1
const TOKEN_PROGRAM = pubkey('TokenkegQfeZyiNwAJbNbGKPFXCWuBvf9Ss623VQ5DA');
const TOKEN_2022_PROGRAM = pubkey('TokenzQdBNbLqP5VEhdkAS6EPFLC1PHnBqCXEpPxuEb');
const ATA_PROGRAM = pubkey('ATokenGPvbdGVxr1b2hvZbsiqW5xWH25efTNsLJA8knL');

const compactU16 = n => (n < 0x80 ? Buffer.from([n]) : Buffer.from([(n & 0x7f) | 0x80, n >> 7]));
const u64le = n => { const b = Buffer.alloc(8); b.writeBigUInt64LE(BigInt(n)); return b; };

// Decimal string ("1.5") to integer base units as BigInt, without floating point. Returns null when invalid.
function toRaw(amountStr, decimals) {
  if (typeof amountStr !== 'string' || !/^\d{1,20}(\.\d{1,20})?$/.test(amountStr)) return null;
  const [i, f = ''] = amountStr.split('.');
  if (f.length > decimals) return null;
  const raw = BigInt(i + f.padEnd(decimals, '0'));
  return raw > 0n && raw < (1n << 64n) ? raw : null;
}

// ed25519 curve check, used to tell whether a hash is off-curve (a valid PDA).
const P = (1n << 255n) - 19n;
const mod = a => ((a % P) + P) % P;
function pow(b, e) { let r = 1n; b = mod(b); while (e > 0n) { if (e & 1n) r = mod(r * b); b = mod(b * b); e >>= 1n; } return r; }
const inv = a => pow(a, P - 2n);
const D = mod(-121665n * inv(121666n));
function isOnCurve(buf) {
  const b = Buffer.from(buf); b[31] &= 0x7f;
  let y = 0n; for (let i = 31; i >= 0; i--) y = (y << 8n) | BigInt(b[i]);
  if (y >= P) return false;
  const y2 = mod(y * y), u = mod(y2 - 1n), v = mod(D * y2 + 1n);
  const x2 = mod(u * inv(v));
  if (x2 === 0n) return true;
  const x = pow(x2, (P + 3n) / 8n);
  const xx = mod(x * x);
  return xx === x2 || xx === mod(-x2);
}

function findPda(seeds, programId) {
  for (let bump = 255; bump >= 0; bump--) {
    const h = crypto.createHash('sha256')
      .update(Buffer.concat([...seeds, Buffer.from([bump]), programId, Buffer.from('ProgramDerivedAddress')])).digest();
    if (!isOnCurve(h)) return h;
  }
  throw new Error('no pda');
}
const deriveAta = (owner, mint, tokenProgram) => findPda([owner, tokenProgram, mint], ATA_PROGRAM);

// Legacy message serializer. keys: [{ key, signer, writable }], already ordered as Solana requires.
function serializeMessage(keys, blockhash, instrs) {
  const nSig = keys.filter(k => k.signer).length;
  const roSigned = keys.filter(k => k.signer && !k.writable).length;
  const roUnsigned = keys.filter(k => !k.signer && !k.writable).length;
  const idx = k => keys.findIndex(x => x.key.equals(k));
  const parts = [Buffer.from([nSig, roSigned, roUnsigned]), compactU16(keys.length), ...keys.map(k => k.key), blockhash, compactU16(instrs.length)];
  for (const ins of instrs) {
    parts.push(Buffer.from([idx(ins.program)]), compactU16(ins.accounts.length), Buffer.from(ins.accounts.map(idx)),
               compactU16(ins.data.length), ins.data);
  }
  return Buffer.concat(parts);
}

function assertUnique(keys) {
  const s = new Set(keys.map(k => k.key.toString('hex')));
  if (s.size !== keys.length) throw new Error('duplicate keys');
}

function buildSolTransfer({ from, to, lamports, blockhash }) {
  const keys = [{ key: from, signer: true, writable: true }, { key: to, signer: false, writable: true },
                { key: SYSTEM_PROGRAM, signer: false, writable: false }];
  assertUnique(keys);
  const data = Buffer.concat([Buffer.from([2, 0, 0, 0]), u64le(lamports)]);   // SystemInstruction::Transfer
  return serializeMessage(keys, blockhash, [{ program: SYSTEM_PROGRAM, accounts: [from, to], data }]);
}

// Two instructions: ATA createIdempotent for the recipient, then TransferChecked. Creating an existing ATA is free.
function buildTokenTransfer({ from, to, mint, srcAccount, dstAta, tokenProgram, amount, decimals, blockhash }) {
  const keys = [
    { key: from, signer: true, writable: true },
    { key: srcAccount, signer: false, writable: true },
    { key: dstAta, signer: false, writable: true },
    { key: to, signer: false, writable: false },
    { key: mint, signer: false, writable: false },
    { key: SYSTEM_PROGRAM, signer: false, writable: false },
    { key: tokenProgram, signer: false, writable: false },
    { key: ATA_PROGRAM, signer: false, writable: false }
  ];
  assertUnique(keys);
  return serializeMessage(keys, blockhash, [
    { program: ATA_PROGRAM, accounts: [from, dstAta, to, mint, SYSTEM_PROGRAM, tokenProgram], data: Buffer.from([1]) },
    { program: tokenProgram, accounts: [srcAccount, mint, dstAta, from],
      data: Buffer.concat([Buffer.from([12]), u64le(amount), Buffer.from([decimals])]) }
  ]);
}

// Only the holder of the `from` key can produce a signature that verifies against this exact message.
const SPKI_ED25519 = Buffer.from('302a300506032b6570032100', 'hex');
function verifySignature(pubkeyBuf, message, sig) {
  if (sig.length !== 64) return false;
  try {
    const key = crypto.createPublicKey({ key: Buffer.concat([SPKI_ED25519, pubkeyBuf]), format: 'der', type: 'spki' });
    return crypto.verify(null, message, key, sig);
  } catch { return false; }
}

const assembleTx = (sig, message) => Buffer.concat([compactU16(1), sig, message]);

module.exports = {
  b58encode, b58decode, pubkey, toRaw, deriveAta, findPda, serializeMessage, assertUnique, u64le, isOnCurve, buildSolTransfer, buildTokenTransfer,
  verifySignature, assembleTx, TOKEN_PROGRAM, TOKEN_2022_PROGRAM, ATA_PROGRAM, SYSTEM_PROGRAM
};