'use strict';

const http = require('http');
const config = require('./config');
const logger = require('./utils/logger');
const { createApp } = require('./app');
const { initDb } = require('./db/init');
const pool = require('./db/pool');
const ws = require('./services/ws');
const poller = require('./services/poller');

const SHUTDOWN_TIMEOUT_MS = 10000;

async function main() {
  await initDb();

  const app = createApp();
  const server = http.createServer(app);
  // Longer than typical reverse-proxy idle timeouts, so the proxy never reuses a closed socket.
  server.keepAliveTimeout = 65000;
  server.headersTimeout = 70000;
  server.requestTimeout = 30000;

  const wss = ws.attach(server, `${config.basePath}/ws`, app.get('trust proxy fn'));

  if (config.trustProxyRaw === 'true') {
    logger.warn('TRUST_PROXY=true trusts every X-Forwarded-For hop and lets clients spoof their IP. Use a hop count or an IP list.');
  }
  if (!config.webhook.enabled) {
    logger.warn('Helius webhook is not configured: enable POLL_ENABLED=true or set HELIUS_WEBHOOK_ID, HELIUS_AUTH_HEADER and PUBLIC_URL');
  }

  await new Promise((resolve) => server.listen(config.port, resolve));
  logger.info(`Checker backend listening on :${config.port} (REST ${config.basePath}, WS ${config.basePath}/ws, trust proxy: ${config.trustProxyRaw})`);
  poller.start();

  let closing = false;
  async function shutdown(signal) {
    if (closing) return;
    closing = true;
    logger.info(`${signal} received, shutting down`);
    const force = setTimeout(() => process.exit(1), SHUTDOWN_TIMEOUT_MS);
    force.unref();

    poller.stop();
    for (const client of wss.clients) client.close(1001, 'server shutting down');
    server.close(async () => {
      await pool.end().catch(() => {});
      process.exit(0);
    });
    server.closeIdleConnections();
  }

  process.on('SIGTERM', () => shutdown('SIGTERM'));
  process.on('SIGINT', () => shutdown('SIGINT'));
}

process.on('unhandledRejection', (reason) => {
  logger.error('Unhandled rejection:', reason instanceof Error ? reason.message : reason);
});

main().catch((e) => {
  logger.error('Startup failed:', e.message);
  process.exit(1);
});
