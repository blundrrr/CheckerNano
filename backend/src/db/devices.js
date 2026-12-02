'use strict';

const pool = require('./pool');

async function upsertDevice(address, deviceId = null) {
  await pool.query(
    `INSERT INTO devices (address, device_id, active, last_seen)
     VALUES ($1, $2, TRUE, now())
     ON CONFLICT (address) DO UPDATE
       SET active = TRUE, last_seen = now(),
           device_id = COALESCE(EXCLUDED.device_id, devices.device_id),
           updated_at = now()`,
    [address, deviceId]
  );
}

async function setInactive(address) {
  await pool.query('UPDATE devices SET active = FALSE, last_seen = now() WHERE address = $1', [address]);
}

async function saveBalance(address, assets) {
  const sol = assets.find((a) => a.symbol === 'SOL')?.amount || 0;
  const usd = assets.reduce((sum, a) => sum + (a.valueUsd || 0), 0);
  await pool.query(
    'UPDATE devices SET sol_balance = $2, usd_balance = $3, assets = $4::jsonb, updated_at = now() WHERE address = $1',
    [address, sol, usd, JSON.stringify(assets)]
  );
}

async function getDevice(address) {
  const { rows } = await pool.query('SELECT * FROM devices WHERE address = $1', [address]);
  return rows[0] || null;
}

async function filterRegistered(addresses) {
  if (!addresses.length) return new Set();
  const { rows } = await pool.query('SELECT address FROM devices WHERE address = ANY($1)', [addresses]);
  return new Set(rows.map((r) => r.address));
}

module.exports = { upsertDevice, setInactive, saveBalance, getDevice, filterRegistered };
