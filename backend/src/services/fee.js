'use strict';

const logger = require('../utils/logger');

/**
 * Network fee of a prepared message, read on-chain with getFeeForMessage.
 *
 * The value travels to the desktop app, which forwards it to the device so it
 * can be shown next to the amount. It must be the real fee of the exact bytes
 * the device will sign.
 *
 * @returns {Promise<string|null>} fee in lamports as a decimal string, or null
 *   when the node cannot answer (for example the blockhash just expired).
 *   null is not an error: the client falls back to its own RPC.
 */
async function feeForMessage(rpc, message) {
  try {
    const result = await rpc('getFeeForMessage', [message.toString('base64'), { commitment: 'confirmed' }]);
    const value = result && result.value;
    return Number.isSafeInteger(value) && value >= 0 ? String(value) : null;
  } catch (e) {
    logger.warn('[fee] getFeeForMessage failed:', e.message);
    return null;
  }
}

module.exports = { feeForMessage };
