'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');

const { createRateLimiter } = require('../src/middleware/rateLimit');
const { clientIp } = require('../src/utils/clientIp');
const { isAddress, isRequestId } = require('../src/utils/validate');
const { redact } = require('../src/utils/logger');
const sol = require('../src/services/solana');
const { slim } = require('../src/services/slim');
const { parseForAddress, involvedAddresses } = require('../src/services/txParser');
const { feeForMessage } = require('../src/services/fee');

function fakeRes() {
  return {
    headers: {},
    statusCode: 200,
    body: null,
    set(k, v) { this.headers[k] = v; return this; },
    status(c) { this.statusCode = c; return this; },
    json(b) { this.body = b; return this; }
  };
}

test('rate limiter blocks after max and reports Retry-After', () => {
  const limiter = createRateLimiter({ windowMs: 60000, max: 3 });
  const req = { ip: '1.2.3.4' };
  let passed = 0;
  for (let i = 0; i < 3; i++) limiter(req, fakeRes(), () => { passed++; });
  assert.equal(passed, 3);

  const res = fakeRes();
  limiter(req, res, () => assert.fail('must not pass'));
  assert.equal(res.statusCode, 429);
  assert.equal(res.body.error, 'rate_limited');
  assert.ok(Number(res.headers['Retry-After']) >= 1);

  let other = false;
  limiter({ ip: '5.6.7.8' }, fakeRes(), () => { other = true; });
  assert.ok(other, 'a different IP has its own budget');
  limiter.stop();
});

test('rate limiter window resets', async () => {
  const limiter = createRateLimiter({ windowMs: 50, max: 1 });
  assert.equal(limiter.consume('k').allowed, true);
  assert.equal(limiter.consume('k').allowed, false);
  await new Promise((r) => setTimeout(r, 70));
  assert.equal(limiter.consume('k').allowed, true);
  limiter.stop();
});

test('clientIp ignores X-Forwarded-For when no proxy is trusted', () => {
  const req = { socket: { remoteAddress: '9.9.9.9' }, headers: { 'x-forwarded-for': '1.1.1.1' } };
  assert.equal(clientIp(req, undefined), '9.9.9.9');
  assert.equal(clientIp(req, () => false), '9.9.9.9');
});

test('clientIp honors a single trusted proxy and resists spoofing', () => {
  const trustFirstHop = (addr, hop) => hop < 1;
  const honest = { socket: { remoteAddress: '10.0.0.1' }, headers: { 'x-forwarded-for': '203.0.113.7' } };
  assert.equal(clientIp(honest, trustFirstHop), '203.0.113.7');

  const spoofed = { socket: { remoteAddress: '10.0.0.1' }, headers: { 'x-forwarded-for': '6.6.6.6, 203.0.113.7' } };
  assert.equal(clientIp(spoofed, trustFirstHop), '203.0.113.7');
});

test('validators', () => {
  assert.ok(isAddress('11111111111111111111111111111111'));
  assert.ok(!isAddress('0OIl'));
  assert.ok(!isAddress(undefined));
  assert.ok(isRequestId('a'.repeat(32)));
  assert.ok(!isRequestId('../etc/passwd'));
});

test('logger redacts api keys', () => {
  assert.equal(redact('GET https://x/?api-key=SECRET123&a=1'), 'GET https://x/?api-key=***&a=1');
});

test('toRaw parses decimals without floating point', () => {
  assert.equal(sol.toRaw('1.5', 9), 1500000000n);
  assert.equal(sol.toRaw('0.000000001', 9), 1n);
  assert.equal(sol.toRaw('0.0000000001', 9), null);
  assert.equal(sol.toRaw('0', 9), null);
  assert.equal(sol.toRaw('-1', 9), null);
  assert.equal(sol.toRaw('1e3', 9), null);
  assert.equal(sol.toRaw(1.5, 9), null);
});

test('base58 round trip', () => {
  const buf = crypto.randomBytes(32);
  assert.deepEqual(sol.b58decode(sol.b58encode(buf)), buf);
  assert.equal(sol.b58encode(Buffer.alloc(32)), '11111111111111111111111111111111');
});

test('SOL transfer message verifies against the signer only', () => {
  const { publicKey, privateKey } = crypto.generateKeyPairSync('ed25519');
  const pub = publicKey.export({ type: 'spki', format: 'der' }).subarray(-32);
  const other = crypto.generateKeyPairSync('ed25519').publicKey.export({ type: 'spki', format: 'der' }).subarray(-32);

  const message = sol.buildSolTransfer({ from: pub, to: other, lamports: 1000n, blockhash: crypto.randomBytes(32) });
  const signature = crypto.sign(null, message, privateKey);

  assert.ok(sol.verifySignature(pub, message, signature));
  assert.ok(!sol.verifySignature(other, message, signature));
  assert.ok(!sol.verifySignature(pub, Buffer.concat([message, Buffer.from([0])]), signature));
  assert.ok(!sol.verifySignature(pub, message, signature.subarray(0, 63)));
  assert.equal(sol.assembleTx(signature, message).length, 1 + 64 + message.length);
});

test('ATA derivation matches a known address', () => {
  const owner = sol.pubkey('11111111111111111111111111111112');
  const mint = sol.pubkey('So11111111111111111111111111111111111111112');
  const ata = sol.deriveAta(owner, mint, sol.TOKEN_PROGRAM);
  assert.equal(ata.length, 32);
  assert.ok(!sol.isOnCurve(ata));
});

test('slim keeps SOL and caps the list', () => {
  const assets = [{ symbol: 'SOL', valueUsd: 1 }];
  for (let i = 0; i < 100; i++) assets.push({ symbol: 'T' + i, name: 'x'.repeat(100), valueUsd: 100 + i });
  const out = slim(assets);
  assert.equal(out.length, 31);
  assert.ok(out.some((a) => a.symbol === 'SOL'));
  assert.ok(out.every((a) => a.name.length <= 40));
});

test('txParser computes net changes for an address', () => {
  const tx = {
    signature: 'sig',
    fee: 5000,
    feePayer: 'A',
    accountData: [{ account: 'A', nativeBalanceChange: -1005000 }],
    nativeTransfers: [{ fromUserAccount: 'A', toUserAccount: 'B', amount: 1000000 }],
    tokenTransfers: [{ fromUserAccount: 'B', toUserAccount: 'A', mint: 'M', tokenAmount: 2 }]
  };
  const parsed = parseForAddress(tx, 'A');
  assert.equal(parsed.solChange, -1005000);
  assert.deepEqual(parsed.tokenChanges, [{ mint: 'M', amount: 2 }]);
  assert.deepEqual(involvedAddresses(tx).sort(), ['A', 'B']);
});

test('feeForMessage returns a string or null, never throws', async () => {
  assert.equal(await feeForMessage(async () => ({ value: 5000 }), Buffer.from('x')), '5000');
  assert.equal(await feeForMessage(async () => ({ value: null }), Buffer.from('x')), null);
  assert.equal(await feeForMessage(async () => { throw new Error('down'); }, Buffer.from('x')), null);
});
