'use strict';

const pool = require('./pool');

/** Stores a compact transaction record. Returns true when the row is new. */
async function saveTx(address, t) {
  const r = await pool.query(
    `INSERT INTO transactions (address, signature, type, ts, fee, sol_change, token_changes)
     VALUES ($1, $2, $3, $4, $5, $6, $7::jsonb)
     ON CONFLICT (address, signature) DO NOTHING`,
    [address, t.signature, t.type, t.ts, t.fee, t.solChange, JSON.stringify(t.tokenChanges)]
  );
  return r.rowCount > 0;
}

module.exports = { saveTx };
