'use strict';

// Non-custodial transfers. The backend prepares the message, the device signs it
// (the key never leaves the device), then the backend verifies the signature,
// broadcasts the transaction and waits for confirmation.

const crypto = require('crypto');
const config = require('../config');
const logger = require('../utils/logger');
const { isAddress } = require('../utils/validate');
const devices = require('../db/devices');
const sol = require('./solana');
const { rpc } = require('./rpc');
const { feeForMessage } = require('./fee');

const SOL_MINT = 'So11111111111111111111111111111111111111112';
const FEE_LAMPORTS = 5000;          // one signature, no priority fee
const RENT_MIN = 890880;            // rent-exempt minimum of an account without data
const ATA_RENT = 2039280;           // classic associated token account (Token-2022 extensions can cost more)
const TTL_MS = 50 * 1000;           // blockhash lives ~60-80 s; signing must finish early enough to leave time to send and confirm
const MAX_WAIT_MS = 75 * 1000;
const RECORD_RETENTION_MS = 15 * 60 * 1000;

const records = new Map();          // id -> record
const activeByAddress = new Map();  // address -> id (one pending transfer per wallet)

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

class WdError extends Error {
  constructor(code, message, http = 422, extra = {}) {
    super(message);
    this.code = code;
    this.http = http;
    this.extra = extra;
  }
}

setInterval(() => {
  const now = Date.now();
  for (const [id, r] of records) {
    if (now - r.createdAt > RECORD_RETENTION_MS) {
      records.delete(id);
      if (activeByAddress.get(r.from) === id) activeByAddress.delete(r.from);
    }
  }
}, 60 * 1000).unref();

const view = (r) => ({ ok: r.status === 'confirmed', status: r.status, signature: r.signature, error: r.error });

async function prepare({ address, to, mint, amount }) {
  if (!config.features.withdraw) throw new WdError('disabled', 'Withdraw disabled', 503);
  if (!isAddress(address) || !isAddress(to)) throw new WdError('bad_address', 'Invalid address', 400);
  if (mint && !isAddress(mint)) throw new WdError('bad_mint', 'Invalid token', 400);
  if (address === to) throw new WdError('same_address', 'Cannot send to yourself', 400);

  let from;
  let toKey;
  try {
    from = sol.pubkey(address);
    toKey = sol.pubkey(to);
  } catch {
    throw new WdError('bad_address', 'Invalid address', 400);
  }
  if (!(await devices.getDevice(address))) throw new WdError('unknown_device', 'Device not registered', 403);

  const latest = (await rpc('getLatestBlockhash', [{ commitment: 'confirmed' }])).value || {};
  const { blockhash, lastValidBlockHeight } = latest;
  if (!blockhash) throw new WdError('rpc', 'Network busy, retry', 503);
  const blockhashBytes = sol.b58decode(blockhash);

  const balance = BigInt((await rpc('getBalance', [address, { commitment: 'confirmed' }])).value);
  let message;
  let ataRent = 0;

  if (!mint || mint === SOL_MINT) {
    const lamports = sol.toRaw(amount, 9);
    if (!lamports) throw new WdError('bad_amount', 'Invalid amount', 400);

    const needed = lamports + BigInt(FEE_LAMPORTS);
    if (balance < needed) {
      throw new WdError('insufficient_balance', 'Insufficient balance', 422, { have: String(balance), need: String(needed) });
    }
    const remaining = balance - needed;
    if (remaining > 0n && remaining < BigInt(RENT_MIN)) {
      throw new WdError('rent', 'Leaves too little SOL. Send less or max', 422);
    }
    if (lamports < BigInt(RENT_MIN)) {
      const destination = (await rpc('getBalance', [to, { commitment: 'confirmed' }])).value;
      if (destination === 0) throw new WdError('amount_too_low', 'Min 0.00089 SOL to a new address', 422);
    }
    message = sol.buildSolTransfer({ from, to: toKey, lamports, blockhash: blockhashBytes });
  } else {
    const mintKey = sol.pubkey(mint);
    const mintInfo = (await rpc('getAccountInfo', [mint, { encoding: 'jsonParsed', commitment: 'confirmed' }])).value;
    if (!mintInfo || !mintInfo.data?.parsed?.info) throw new WdError('bad_mint', 'Unknown token', 422);

    const tokenProgram = sol.pubkey(mintInfo.owner);
    if (!tokenProgram.equals(sol.TOKEN_PROGRAM) && !tokenProgram.equals(sol.TOKEN_2022_PROGRAM)) {
      throw new WdError('bad_mint', 'Unsupported token', 422);
    }
    const decimals = mintInfo.data.parsed.info.decimals;
    const raw = sol.toRaw(amount, decimals);
    if (!raw) throw new WdError('bad_amount', 'Invalid amount', 400);

    const accounts = (await rpc('getTokenAccountsByOwner', [address, { mint }, { encoding: 'jsonParsed', commitment: 'confirmed' }])).value || [];
    const best = accounts
      .map((a) => ({ pubkey: a.pubkey, amount: BigInt(a.account.data.parsed.info.tokenAmount.amount) }))
      .sort((a, b) => (b.amount > a.amount ? 1 : -1))[0];
    if (!best || best.amount < raw) {
      throw new WdError('insufficient_balance', 'Insufficient balance', 422, { have: String(best ? best.amount : 0n), need: String(raw) });
    }

    const destinationAta = sol.deriveAta(toKey, mintKey, tokenProgram);
    const destinationExists = (await rpc('getAccountInfo', [sol.b58encode(destinationAta), { encoding: 'base64', commitment: 'confirmed' }])).value !== null;
    ataRent = destinationExists ? 0 : ATA_RENT;

    const neededSol = BigInt(FEE_LAMPORTS + ataRent);
    if (balance < neededSol) {
      throw new WdError('insufficient_fee', 'Not enough SOL for fees', 422, { have: String(balance), need: String(neededSol) });
    }
    message = sol.buildTokenTransfer({
      from,
      to: toKey,
      mint: mintKey,
      srcAccount: sol.pubkey(best.pubkey),
      dstAta: destinationAta,
      tokenProgram,
      amount: raw,
      decimals,
      blockhash: blockhashBytes
    });
  }

  const feeLamports = await feeForMessage(rpc, message);
  const id = crypto.randomBytes(16).toString('hex');
  records.set(id, {
    id,
    from: address,
    message,
    lastValidBlockHeight,
    createdAt: Date.now(),
    expiresAt: Date.now() + TTL_MS,
    status: 'pending',
    signature: null,
    error: null
  });

  const previous = activeByAddress.get(address);
  if (previous && records.get(previous)?.status === 'pending') records.get(previous).status = 'cancelled';
  activeByAddress.set(address, id);

  return { ok: true, id, message: message.toString('base64'), ataRentLamports: ataRent, feeLamports, ttl: TTL_MS / 1000 };
}

async function submit(id, signatureB64) {
  const r = records.get(id);
  if (!r) throw new WdError('not_found', 'Unknown transaction', 404);

  // Idempotent: a repeated submission never broadcasts twice.
  if (r.status !== 'pending') return r.promise ? r.promise : view(r);
  if (Date.now() > r.expiresAt) {
    r.status = 'failed';
    r.error = 'Expired';
    return view(r);
  }

  const signature = Buffer.from(String(signatureB64 || ''), 'base64');
  if (!sol.verifySignature(sol.pubkey(r.from), r.message, signature)) {
    throw new WdError('bad_signature', 'Invalid signature', 400);
  }

  // Do not broadcast when the blockhash is about to expire.
  try {
    const height = await rpc('getBlockHeight', [{ commitment: 'confirmed' }]);
    if (height > r.lastValidBlockHeight - 10) {
      r.status = 'failed';
      r.error = 'Expired. Try again';
      return view(r);
    }
  } catch { /* transient RPC error: attempt the broadcast anyway */ }

  r.status = 'sending';
  r.signature = sol.b58encode(signature);
  r.promise = broadcast(r, signature).finally(() => { r.promise = null; });
  return r.promise;
}

async function broadcast(r, signature) {
  const txBase64 = sol.assembleTx(signature, r.message).toString('base64');

  try {
    await rpc('sendTransaction', [txBase64, { encoding: 'base64', skipPreflight: false, preflightCommitment: 'confirmed', maxRetries: 3 }]);
  } catch (e) {
    r.status = 'failed';
    r.error = /blockhash/i.test(e.rpc?.message || '')
      ? 'Expired. Try again'
      : (e.rpc?.data?.err ? 'Rejected by network' : 'Send failed');
    logger.error('[withdraw] send failed', r.id.slice(0, 8), e.rpc?.message || e.message);
    return view(r);
  }
  logger.info(`[withdraw] sent ${r.signature.slice(0, 10)}...`);

  const startedAt = Date.now();
  for (let i = 0; Date.now() - startedAt < MAX_WAIT_MS; i++) {
    await sleep(1000);
    try {
      const status = (await rpc('getSignatureStatuses', [[r.signature]])).value[0];
      if (status) {
        if (status.err) {
          r.status = 'failed';
          r.error = 'Failed on-chain';
          return view(r);
        }
        if (status.confirmationStatus === 'confirmed' || status.confirmationStatus === 'finalized') {
          r.status = 'confirmed';
          require('./updater').scheduleRefresh(r.from);
          return view(r);
        }
      } else if (i % 4 === 3) {
        // Rebroadcast the same transaction, then check whether the blockhash can still land.
        await rpc('sendTransaction', [txBase64, { encoding: 'base64', skipPreflight: true, maxRetries: 0 }]).catch(() => {});
        const height = await rpc('getBlockHeight', [{ commitment: 'confirmed' }]);
        if (height > r.lastValidBlockHeight) {
          const last = (await rpc('getSignatureStatuses', [[r.signature]])).value[0];
          if (!last) {
            r.status = 'failed';
            r.error = 'Expired';
            return view(r);
          }
        }
      }
    } catch { /* transient RPC error: retry on the next tick */ }
  }

  // Never report "failed" for a transaction that might still land.
  r.status = 'unknown';
  r.error = 'Not confirmed yet';
  return view(r);
}

function status(id) {
  const r = records.get(id);
  return r ? view(r) : null;
}

module.exports = { prepare, submit, status, WdError };
