'use strict';

const { Pool } = require('pg');
const logger = require('../utils/logger');

// Connection settings come from the standard PG* environment variables.
const pool = new Pool({
  max: 10,
  idleTimeoutMillis: 30000,
  connectionTimeoutMillis: 5000,
  statement_timeout: 10000
});

pool.on('error', (e) => logger.error('[db] pool error:', e.message));

module.exports = pool;
