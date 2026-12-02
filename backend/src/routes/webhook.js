'use strict';

const crypto = require('crypto');
const express = require('express');
const config = require('../config');
const logger = require('../utils/logger');
const { handleWebhook } = require('../services/updater');

const router = express.Router();

const digest = (value) => crypto.createHash('sha256').update(String(value)).digest();

function authenticate(req, res, next) {
  if (!config.webhook.authHeader) return res.sendStatus(404);
  const provided = req.get('authorization') || '';
  if (!crypto.timingSafeEqual(digest(provided), digest(config.webhook.authHeader))) {
    return res.sendStatus(401);
  }
  next();
}

// POST /webhook/helius: authenticated before the (large) body is parsed.
router.post('/helius', authenticate, express.json({ limit: '5mb' }), (req, res) => {
  res.sendStatus(200);
  const transactions = req.body;
  if (!Array.isArray(transactions) || !transactions.length) return;
  logger.debug(`[webhook] ${transactions.length} transactions`);
  handleWebhook(transactions).catch((e) => logger.error('[webhook] processing failed:', e.message));
});

module.exports = router;
