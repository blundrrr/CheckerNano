'use strict';
// On-chain transaction history for the wallet address: public Solana RPC, read-only, no keys involved.
// Cluster: CHECKER_RPC (defaults to mainnet-beta). For devnet: CHECKER_RPC=https://api.devnet.solana.com
const RPC = process.env.CHECKER_RPC || 'https://api.mainnet-beta.solana.com';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function rpc(method, params, url = RPC) {
  const r = await fetch(url, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ jsonrpc: '2.0', id: 1, method, params }) });
  const j = await r.json();
  if (j.error) throw new Error(j.error.message || 'rpc error');
  return j.result;
}

// Merges by signature: a local entry (to/amount, written by this app at withdraw time) gets enriched by the
// on-chain one, and the on-chain fields win on conflict. Newest first, capped at `cap` entries.
function mergeTxs(oldList, incoming, cap = 50) {
  const by = new Map();
  for (const t of [...(oldList || []), ...(incoming || [])]) { if (!t || !t.sig) continue; by.set(t.sig, { ...(by.get(t.sig) || {}), ...t }); }
  return [...by.values()].sort((a, b) => (b.time || 0) - (a.time || 0)).slice(0, cap);
}

// SOL delta for `address` in a getTransaction result (jsonParsed): post balance minus pre balance, in SOL.
function solDelta(tx, address) {
  const keys = tx.transaction.message.accountKeys.map((k) => (typeof k === 'string' ? k : k.pubkey));
  const i = keys.indexOf(address); if (i < 0 || !tx.meta) return 0;
  return (tx.meta.postBalances[i] - tx.meta.preBalances[i]) / 1e9;
}

// `known` = signatures we already have complete data for: we skip the (slow, rate-limited) getTransaction call for those.
// `gapMs` spaces the calls out so the public RPC doesn't throttle us.
async function fetchChain(address, known = new Set(), { limit = 15, url = RPC, gapMs = 150 } = {}) {
  const sigs = await rpc('getSignaturesForAddress', [address, { limit }], url), out = [];
  for (const s of sigs) {
    const base = { sig: s.signature, time: (s.blockTime || 0) * 1000, status: s.err ? 'failed' : 'ok' };
    if (known.has(s.signature)) { out.push(base); continue; }
    try {
      const tx = await rpc('getTransaction', [s.signature, { encoding: 'jsonParsed', maxSupportedTransactionVersion: 0 }], url);
      if (tx) { const d = solDelta(tx, address); out.push({ ...base, sol: d, dir: d < 0 ? 'out' : 'in' }); } else out.push(base);
    } catch { out.push(base); }
    await sleep(gapMs);
  }
  return out;
}
module.exports = { fetchChain, mergeTxs, solDelta };
