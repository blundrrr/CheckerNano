'use strict';

const axios = require('axios');
const config = require('../config');
const logger = require('../utils/logger');
const { rpc } = require('./rpc');
const { getPrices } = require('./price');

const SOL_MINT = 'So11111111111111111111111111111111111111112';
const SOL_ICON = 'https://raw.githubusercontent.com/solana-labs/token-list/main/assets/mainnet/So11111111111111111111111111111111111111112/logo.png';

/** Returns SOL and fungible token balances for an address, priced in USD and sorted by value. */
async function fetchAssets(address) {
  const [balance, owned] = await Promise.all([
    rpc('getBalance', [address, { commitment: 'confirmed' }], 6000),
    rpc('getAssetsByOwner', {
      ownerAddress: address,
      page: 1,
      limit: 1000,
      displayOptions: { showFungible: true, showNativeBalance: false, showZeroBalance: false }
    }, 9000)
  ]);

  const assets = new Map();
  assets.set(SOL_MINT, {
    mint: SOL_MINT,
    amount: (balance?.value || 0) / 1e9,
    symbol: 'SOL',
    name: 'Solana',
    decimals: 9,
    priceUsd: null,
    imageUrl: SOL_ICON
  });

  for (const item of owned?.items || []) {
    if (item.interface !== 'FungibleToken' && item.interface !== 'FungibleAsset') continue;
    const info = item.token_info || {};
    const amount = parseFloat(info.balance || 0) / Math.pow(10, info.decimals || 0);
    if (!(amount > 0)) continue;
    const meta = item.content?.metadata || {};
    assets.set(item.id, {
      mint: item.id,
      amount,
      decimals: info.decimals || 0,
      symbol: info.symbol || meta.symbol || item.id.slice(0, 6),
      name: meta.name || item.id.slice(0, 8),
      priceUsd: parseFloat(info.price_info?.price_per_token || 0) || null,
      imageUrl: `https://img.jup.ag/t/${item.id}`
    });
  }

  const tokenMints = [...assets.keys()].filter((m) => m !== SOL_MINT);
  const prices = await getPrices(tokenMints);
  assets.get(SOL_MINT).priceUsd = prices.SOL || null;
  for (const mint of tokenMints) {
    if (prices[mint]) assets.get(mint).priceUsd = prices[mint];
  }

  return [...assets.values()]
    .map((a) => ({ ...a, valueUsd: a.amount * (a.priceUsd || 0) }))
    .sort((a, b) => b.valueUsd - a.valueUsd);
}

// Webhook address registration. Operations are serialized: two concurrent
// GET/PUT cycles would overwrite each other's address list.
const registered = new Set();
let queue = Promise.resolve();

function registerAddress(address) {
  if (!config.webhook.enabled || registered.has(address)) return Promise.resolve();

  queue = queue
    .then(async () => {
      if (registered.has(address)) return;
      const url = `https://api.helius.xyz/v0/webhooks/${config.webhook.id}`;
      const params = { 'api-key': config.helius.apiKey };
      const { data: current } = await axios.get(url, { params, timeout: 10000 });
      const list = current.accountAddresses || [];

      if (!list.includes(address)) {
        if (list.length >= config.webhook.maxAddresses) {
          logger.warn(`[helius] webhook address limit reached (${config.webhook.maxAddresses}); not registering`);
          return;
        }
        list.push(address);
        await axios.put(url, {
          webhookURL: `${config.webhook.publicUrl}${config.basePath}/webhook/helius`,
          transactionTypes: current.transactionTypes?.length ? current.transactionTypes : ['ANY'],
          accountAddresses: list,
          webhookType: 'enhanced',
          authHeader: config.webhook.authHeader
        }, { params, timeout: 10000 });
        logger.info(`[helius] registered ${address.slice(0, 8)} (${list.length} addresses)`);
      }
      registered.add(address);
    })
    .catch((e) => logger.error('[helius] register failed:', e.response?.data?.error || e.message));

  return queue;
}

module.exports = { fetchAssets, registerAddress, SOL_MINT };
