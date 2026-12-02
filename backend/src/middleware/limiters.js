'use strict';

const config = require('../config');
const { createRateLimiter } = require('./rateLimit');

const MINUTE = 60 * 1000;

module.exports = {
  global: createRateLimiter({ windowMs: MINUTE, max: config.limits.globalPerMin }),
  withdraw: createRateLimiter({ windowMs: MINUTE, max: config.limits.withdrawPerMin }),
  subscribe: createRateLimiter({ windowMs: MINUTE, max: config.limits.subscribePerMin })
};
