'use strict';

const hub = require('./hub');
const logger = require('../utils/logger');
const devices = require('../db/devices');
const txdb = require('../db/transactions');
const { fetchAssets } = require('./helius');
const { slim } = require('./slim');
const { parseForAddress, involvedAddresses } = require('./txParser');

const RECONCILE_DELAY_MS = 8000;

const inflight = new Map();     // address -> Promise<boolean>
const pending = new Map();      // address -> force flag for a refresh requested while one was running
const lastJson = new Map();     // address -> last pushed payload, to skip identical pushes
const lastAssets = new Map();   // address -> last known assets, sent immediately to new subscribers
const timers = new Map();

const getLastAssets = (address) => lastAssets.get(address) || null;

function forget(address) {
  lastJson.delete(address);
  lastAssets.delete(address);
}

/**
 * Fetches assets, stores them and pushes them to every subscriber of the address
 * (only when changed, unless forced). A request that arrives during a running
 * fetch is not lost: it triggers another refresh right after.
 */
function refreshAssets(address, force = false) {
  if (inflight.has(address)) {
    pending.set(address, pending.get(address) || force);
    return inflight.get(address);
  }

  const job = (async () => {
    let ok = false;
    try {
      const assets = slim(await fetchAssets(address));
      lastAssets.set(address, assets);
      devices.saveBalance(address, assets).catch((e) => logger.error('[db] saveBalance:', e.message));

      const json = JSON.stringify(assets);
      if (force || lastJson.get(address) !== json) {
        lastJson.set(address, json);
        hub.broadcast(address, { type: 'assets', assets });
        logger.debug(`[push] assets -> ${address.slice(0, 8)} (${assets.length})`);
      }
      ok = true;
    } catch (e) {
      logger.error(`[refresh] ${address.slice(0, 8)}:`, e.response?.data?.error?.message || e.message);
    } finally {
      inflight.delete(address);
      if (pending.has(address)) {
        const forced = pending.get(address);
        pending.delete(address);
        refreshAssets(address, forced);
      }
    }
    return ok;
  })();

  inflight.set(address, job);
  return job;
}

/** Refreshes right away, then again after a delay because RPC nodes can lag behind. */
function scheduleRefresh(address) {
  clearTimeout(timers.get(address));
  refreshAssets(address);
  const timer = setTimeout(() => {
    timers.delete(address);
    refreshAssets(address);
  }, RECONCILE_DELAY_MS);
  timer.unref();
  timers.set(address, timer);
}

/** Processes enhanced transactions delivered by Helius. Only registered wallets are stored. */
async function handleWebhook(transactions) {
  const all = new Set();
  for (const tx of transactions) involvedAddresses(tx).forEach((a) => all.add(a));
  const mine = await devices.filterRegistered([...all]);

  for (const tx of transactions) {
    if (!tx.signature) continue;
    for (const address of involvedAddresses(tx)) {
      if (!mine.has(address)) continue;
      const parsed = parseForAddress(tx, address);
      try {
        const isNew = await txdb.saveTx(address, parsed);
        if (isNew) hub.broadcast(address, { type: 'tx', tx: parsed });
      } catch (e) {
        logger.error('[db] saveTx:', e.message);
      }
      scheduleRefresh(address);
    }
  }
}

module.exports = { handleWebhook, scheduleRefresh, refreshAssets, getLastAssets, forget };
