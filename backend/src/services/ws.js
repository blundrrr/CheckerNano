'use strict';

// WebSocket feed.
//   client -> { type: 'subscribe', address, deviceId? }
//   server -> { type: 'loading' } | { type: 'assets', assets } | { type: 'tx', tx } | { type: 'error', message }

const { WebSocketServer } = require('ws');
const config = require('../config');
const logger = require('../utils/logger');
const { isAddress } = require('../utils/validate');
const { clientIp } = require('../utils/clientIp');
const limiters = require('../middleware/limiters');
const hub = require('./hub');
const devices = require('../db/devices');
const { registerAddress } = require('./helius');
const { refreshAssets, getLastAssets, forget } = require('./updater');

const MAX_PAYLOAD_BYTES = 4 * 1024;
const MESSAGE_WINDOW_MS = 10 * 1000;
const INITIAL_LOAD_ATTEMPTS = 6;
const INITIAL_LOAD_RETRY_MS = 5000;

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const connectionsByIp = new Map();

async function initialLoad(ws, address) {
  for (let i = 0; i < INITIAL_LOAD_ATTEMPTS && ws.readyState === 1 && hub.has(address); i++) {
    const ok = await refreshAssets(address, true);
    if (ok) return;
    hub.send(ws, { type: 'error', message: 'Failed to load assets' });
    await sleep(INITIAL_LOAD_RETRY_MS);
  }
}

function rejectUpgrade(socket, status, reason) {
  socket.write(`HTTP/1.1 ${status} ${reason}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`);
  socket.destroy();
}

/**
 * @param {import('http').Server} server
 * @param {string} path
 * @param {(addr: string, hop: number) => boolean} [trustFn] Express trust-proxy function
 */
function attach(server, path, trustFn) {
  const wss = new WebSocketServer({ noServer: true, maxPayload: MAX_PAYLOAD_BYTES });

  server.on('upgrade', (req, socket, head) => {
    let pathname;
    try {
      pathname = new URL(req.url, 'http://localhost').pathname;
    } catch {
      return rejectUpgrade(socket, 400, 'Bad Request');
    }
    if (pathname !== path) return rejectUpgrade(socket, 404, 'Not Found');

    const ip = clientIp(req, trustFn);
    if ((connectionsByIp.get(ip) || 0) >= config.limits.wsConnectionsPerIp) {
      return rejectUpgrade(socket, 429, 'Too Many Requests');
    }

    wss.handleUpgrade(req, socket, head, (ws) => {
      ws.clientIp = ip;
      wss.emit('connection', ws, req);
    });
  });

  hub.startHeartbeat(wss);

  wss.on('connection', (ws) => {
    const ip = ws.clientIp;
    connectionsByIp.set(ip, (connectionsByIp.get(ip) || 0) + 1);

    let address = null;
    let windowStart = Date.now();
    let messagesInWindow = 0;
    ws.isAlive = true;
    ws.on('pong', () => { ws.isAlive = true; });

    ws.on('message', async (raw) => {
      const now = Date.now();
      if (now - windowStart > MESSAGE_WINDOW_MS) { windowStart = now; messagesInWindow = 0; }
      if (++messagesInWindow > config.limits.wsMessagesPer10s) return ws.close(1008, 'rate limit');

      let msg;
      try { msg = JSON.parse(raw); } catch { return; }
      if (!msg || msg.type !== 'subscribe' || typeof msg.address !== 'string') return;

      const next = msg.address.trim();
      if (!isAddress(next)) return hub.send(ws, { type: 'error', message: 'Invalid address' });
      if (next === address) return;
      if (!limiters.subscribe.consume(ip).allowed) {
        return hub.send(ws, { type: 'error', message: 'Too many subscriptions, slow down' });
      }

      if (address) hub.remove(address, ws);
      address = next;
      hub.add(address, ws);
      logger.debug(`[ws] subscribe ${address.slice(0, 8)} (clients: ${hub.count(address)})`);

      const deviceId = typeof msg.deviceId === 'string' ? msg.deviceId.slice(0, 64) : null;
      devices.upsertDevice(address, deviceId).catch((e) => logger.error('[db] upsertDevice:', e.message));
      registerAddress(address);

      const cached = getLastAssets(address);
      hub.send(ws, cached ? { type: 'assets', assets: cached } : { type: 'loading' });
      initialLoad(ws, address);
    });

    ws.on('close', () => {
      const left = (connectionsByIp.get(ip) || 1) - 1;
      if (left <= 0) connectionsByIp.delete(ip); else connectionsByIp.set(ip, left);

      if (!address) return;
      hub.remove(address, ws);
      if (!hub.has(address)) {
        devices.setInactive(address).catch(() => {});
        forget(address);
      }
    });

    ws.on('error', () => {});
  });

  return wss;
}

module.exports = { attach };
