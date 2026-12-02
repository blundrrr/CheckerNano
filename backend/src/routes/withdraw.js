'use strict';

const router = require('express').Router();
const logger = require('../utils/logger');
const { isRequestId } = require('../utils/validate');
const limiters = require('../middleware/limiters');
const { prepare, submit, status, WdError } = require('../services/withdraw');

router.use(limiters.withdraw);

function fail(res, e) {
  if (e instanceof WdError) {
    return res.status(e.http).json({ ok: false, error: e.code, message: e.message, ...e.extra });
  }
  logger.error('[withdraw] unexpected error:', e.response?.data?.error?.message || e.message);
  return res.status(500).json({ ok: false, error: 'internal', message: 'Server error' });
}

// POST /withdraw/prepare  { address, to, mint?, amount: "1.5" }
//   -> { ok, id, message (base64), ataRentLamports, feeLamports, ttl }
router.post('/prepare', async (req, res) => {
  try {
    res.json(await prepare(req.body || {}));
  } catch (e) {
    fail(res, e);
  }
});

// POST /withdraw/:id/signature  { signature: base64 (64 bytes) }
//   Verifies the signature, broadcasts the transaction and answers once it is confirmed or has failed.
//   -> { ok, status: "confirmed" | "failed" | "unknown", signature, error }
router.post('/:id/signature', async (req, res) => {
  if (!isRequestId(req.params.id)) return res.status(404).json({ ok: false, error: 'not_found' });
  try {
    res.json(await submit(req.params.id, req.body?.signature));
  } catch (e) {
    fail(res, e);
  }
});

// GET /withdraw/:id -> current status, for clients that lose the connection while waiting
router.get('/:id', (req, res) => {
  const result = isRequestId(req.params.id) ? status(req.params.id) : null;
  return result ? res.json(result) : res.status(404).json({ ok: false, error: 'not_found' });
});

module.exports = router;
