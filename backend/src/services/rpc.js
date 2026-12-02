'use strict';

const axios = require('axios');
const config = require('../config');

/**
 * JSON-RPC call against the configured Solana endpoint.
 * Throws an Error with the node's error object attached as `.rpc`.
 */
async function rpc(method, params, timeout = 8000) {
  const { data } = await axios.post(
    config.helius.rpcUrl,
    { jsonrpc: '2.0', id: 1, method, params },
    { timeout }
  );
  if (data.error) {
    const err = new Error(data.error.message || 'rpc error');
    err.rpc = data.error;
    throw err;
  }
  return data.result;
}

module.exports = { rpc };
