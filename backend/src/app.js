'use strict';

const express = require('express');
const cors = require('cors');
const config = require('./config');
const logger = require('./utils/logger');
const limiters = require('./middleware/limiters');
const { securityHeaders } = require('./middleware/security');

function createApp() {
  const app = express();

  app.disable('x-powered-by');
  app.set('trust proxy', config.trustProxy);

  app.use(securityHeaders);
  if (config.corsOrigins.length) {
    app.use(cors({ origin: config.corsOrigins, methods: ['GET', 'POST'], maxAge: 600 }));
  }

  app.use((req, res, next) => {
    const startedAt = Date.now();
    res.on('finish', () => {
      if (req.path.endsWith('/health')) return;
      logger.info(`${req.ip} ${req.method} ${req.originalUrl.split('?')[0]} ${res.statusCode} ${Date.now() - startedAt}ms`);
    });
    next();
  });

  const api = express.Router();
  // The webhook authenticates with a shared secret and is not subject to the per-IP limiter.
  api.use('/webhook', require('./routes/webhook'));
  api.use(limiters.global);
  api.use(express.json({ limit: '16kb' }));
  api.use('/health', require('./routes/health'));
  api.use('/withdraw', require('./routes/withdraw'));
  app.use(config.basePath, api);

  app.use((req, res) => res.status(404).json({ error: 'not_found' }));

  // eslint-disable-next-line no-unused-vars
  app.use((err, req, res, next) => {
    if (err.type === 'entity.too.large') return res.status(413).json({ error: 'payload_too_large' });
    if (err.status >= 400 && err.status < 500) return res.status(err.status).json({ error: 'bad_request' });
    logger.error(`${req.method} ${req.originalUrl.split('?')[0]}:`, err.message);
    res.status(500).json({ error: 'internal' });
  });

  return app;
}

module.exports = { createApp };
