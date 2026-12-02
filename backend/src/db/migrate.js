'use strict';

require('../config');
const fs = require('fs');
const path = require('path');
const pool = require('./pool');

async function main() {
  const sql = fs.readFileSync(path.join(__dirname, '..', '..', 'sql', 'schema.sql'), 'utf8');
  await pool.query(sql);
  console.log('Schema applied.');
}

main()
  .catch((e) => { console.error('Migration failed:', e.message); process.exitCode = 1; })
  .finally(() => pool.end());
