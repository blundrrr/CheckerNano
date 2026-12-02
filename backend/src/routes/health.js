'use strict';

const router = require('express').Router();
const pool = require('../db/pool');

// Liveness: the process is up.
router.get('/', (req, res) => res.json({ ok: true, ts: Date.now() }));

// Readiness: the database answers.
router.get('/ready', async (req, res) => {
  try {
    await pool.query('SELECT 1');
    res.json({ ok: true, ts: Date.now() });
  } catch {
    res.status(503).json({ ok: false, error: 'database_unavailable' });
  }
});

module.exports = router;
