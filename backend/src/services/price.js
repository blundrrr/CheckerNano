'use strict';

const axios = require('axios');
const logger = require('../utils/logger');

const TTL_MS = 10000;
const DEXSCREENER_BATCH = 30;

let solCache = { value: 0, at: 0 };
const tokenCache = new Map();

async function getSol() {
  if (solCache.value && Date.now() - solCache.at < TTL_MS) return solCache.value;
  try {
    const { data } = await axios.get('https://api.binance.com/api/v3/ticker/price?symbol=SOLUSDT', { timeout: 4000 });
    const price = parseFloat(data.price);
    if (Number.isFinite(price) && price > 0) solCache = { value: price, at: Date.now() };
  } catch (e) {
    logger.warn('[price] SOL price unavailable:', e.message);
  }
  return solCache.value;
}

async function getTokens(mints) {
  const out = {};
  const missing = [];
  for (const mint of mints) {
    const cached = tokenCache.get(mint);
    if (cached && Date.now() - cached.at < TTL_MS) out[mint] = cached.value;
    else missing.push(mint);
  }

  for (let i = 0; i < missing.length; i += DEXSCREENER_BATCH) {
    const chunk = missing.slice(i, i + DEXSCREENER_BATCH);
    try {
      const { data } = await axios.get(`https://api.dexscreener.com/latest/dex/tokens/${chunk.join(',')}`, { timeout: 5000 });
      const best = {};
      for (const pair of data?.pairs || []) {
        const mint = pair.baseToken?.address;
        const liquidity = pair.liquidity?.usd || 0;
        if (mint && (!best[mint] || liquidity > best[mint].liquidity)) {
          best[mint] = { liquidity, price: parseFloat(pair.priceUsd) };
        }
      }
      for (const mint of chunk) {
        if (best[mint]?.price) {
          out[mint] = best[mint].price;
          tokenCache.set(mint, { value: best[mint].price, at: Date.now() });
        }
      }
    } catch (e) {
      logger.warn('[price] token prices unavailable:', e.message);
    }
  }
  return out;
}

async function getPrices(mints = []) {
  const [SOL, tokens] = await Promise.all([getSol(), getTokens(mints)]);
  return { SOL, ...tokens };
}

module.exports = { getPrices };
