'use strict';

// Optional fallback for real-time updates, enabled with POLL_ENABLED=true. It is
// useful during development or when the Helius webhook cannot be reached.
//  - every POLL_SOL_MS:  cheap getBalance; a change triggers a full refresh
//  - every POLL_FULL_MS: full refresh (tokens, prices); pushes only on change

const config = require('../config');
const logger = require('../utils/logger');
const hub = require('./hub');
const { rpc } = require('./rpc');
const { refreshAssets } = require('./updater');

const lamports = new Map();
const timers = [];

async function getLamports(address) {
  const result = await rpc('getBalance', [address, { commitment: 'confirmed' }], 4000);
  return result?.value;
}

function start() {
  if (!config.features.poll) {
    logger.info('[poller] disabled: updates come from the Helius webhook');
    return;
  }

  timers.push(setInterval(async () => {
    for (const address of hub.addresses()) {
      try {
        const current = await getLamports(address);
        if (typeof current !== 'number') continue;
        const previous = lamports.get(address);
        lamports.set(address, current);
        if (previous !== undefined && previous !== current) {
          logger.debug(`[poller] balance changed ${address.slice(0, 8)}`);
          refreshAssets(address);
        }
      } catch { /* retry on the next tick */ }
    }
    for (const address of [...lamports.keys()]) if (!hub.has(address)) lamports.delete(address);
  }, config.poll.solMs));

  timers.push(setInterval(() => {
    for (const address of hub.addresses()) refreshAssets(address);
  }, config.poll.fullMs));

  timers.forEach((t) => t.unref());
  logger.info(`[poller] SOL every ${config.poll.solMs}ms, full refresh every ${config.poll.fullMs}ms`);
}

function stop() {
  timers.forEach(clearInterval);
  timers.length = 0;
}

module.exports = { start, stop };
