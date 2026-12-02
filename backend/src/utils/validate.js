'use strict';

const BASE58_ADDRESS = /^[1-9A-HJ-NP-Za-km-z]{32,44}$/;
const REQUEST_ID = /^[0-9a-f]{32}$/;

module.exports = {
  isAddress: (v) => typeof v === 'string' && BASE58_ADDRESS.test(v),
  isRequestId: (v) => typeof v === 'string' && REQUEST_ID.test(v)
};
