'use strict';

/** Reduces an enhanced Helius transaction to a compact record for one address. */
function parseForAddress(tx, address) {
  let solChange = 0;
  const account = (tx.accountData || []).find((a) => a.account === address);
  if (account && typeof account.nativeBalanceChange === 'number') {
    solChange = account.nativeBalanceChange;
  } else {
    for (const t of tx.nativeTransfers || []) {
      if (t.toUserAccount === address) solChange += t.amount;
      if (t.fromUserAccount === address) solChange -= t.amount;
    }
  }

  const tokens = new Map();
  for (const t of tx.tokenTransfers || []) {
    let delta = 0;
    if (t.toUserAccount === address) delta += t.tokenAmount;
    if (t.fromUserAccount === address) delta -= t.tokenAmount;
    if (delta) tokens.set(t.mint, (tokens.get(t.mint) || 0) + delta);
  }

  return {
    signature: tx.signature,
    type: tx.type || 'UNKNOWN',
    ts: tx.timestamp || Math.floor(Date.now() / 1000),
    fee: tx.fee ?? null,
    solChange,
    tokenChanges: [...tokens].map(([mint, amount]) => ({ mint, amount }))
  };
}

/** Every address that takes part in a transaction. */
function involvedAddresses(tx) {
  const set = new Set();
  if (tx.feePayer) set.add(tx.feePayer);
  for (const t of tx.tokenTransfers || []) {
    if (t.fromUserAccount) set.add(t.fromUserAccount);
    if (t.toUserAccount) set.add(t.toUserAccount);
  }
  for (const t of tx.nativeTransfers || []) {
    if (t.fromUserAccount) set.add(t.fromUserAccount);
    if (t.toUserAccount) set.add(t.toUserAccount);
  }
  for (const a of tx.accountData || []) if (a.nativeBalanceChange) set.add(a.account);
  return [...set];
}

module.exports = { parseForAddress, involvedAddresses };
