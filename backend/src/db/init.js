'use strict';

const pool = require('./pool');
const logger = require('../utils/logger');

async function initDb() {
  await pool.query('SELECT 1');
  logger.info('[db] connected');
}

module.exports = { initDb };
