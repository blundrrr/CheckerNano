'use strict';

const MAX_ASSETS = 31;

/**
 * Reduces an asset list to the fields clients render, capped in size and string
 * length so a wallet holding many tokens cannot produce an oversized message.
 * SOL is always included.
 */
function slim(assets) {
  const sorted = [...assets].sort((a, b) => (b.valueUsd || 0) - (a.valueUsd || 0));
  const sol = sorted.find((a) => a.symbol === 'SOL');
  const rest = sorted.filter((a) => a !== sol).slice(0, MAX_ASSETS - (sol ? 1 : 0));

  return [sol, ...rest]
    .filter(Boolean)
    .sort((a, b) => (b.valueUsd || 0) - (a.valueUsd || 0))
    .map((a) => ({
      mint: a.mint,
      symbol: String(a.symbol || '').slice(0, 12),
      name: String(a.name || '').slice(0, 40),
      amount: a.amount,
      priceUsd: a.priceUsd || 0,
      valueUsd: a.valueUsd || 0,
      decimals: a.decimals || 0,
      imageUrl: a.imageUrl || ''
    }));
}

module.exports = { slim };
