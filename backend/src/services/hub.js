'use strict';

const WebSocket = require('ws');

const byAddress = new Map();
const HEARTBEAT_MS = 20000;

function add(address, ws) {
  if (!byAddress.has(address)) byAddress.set(address, new Set());
  byAddress.get(address).add(ws);
}

function remove(address, ws) {
  const sockets = byAddress.get(address);
  if (!sockets) return;
  sockets.delete(ws);
  if (!sockets.size) byAddress.delete(address);
}

const has = (address) => byAddress.has(address);
const addresses = () => [...byAddress.keys()];
const count = (address) => (byAddress.get(address) || new Set()).size;

function send(ws, payload) {
  if (ws.readyState === WebSocket.OPEN) ws.send(JSON.stringify(payload));
}

function broadcast(address, payload) {
  const sockets = byAddress.get(address);
  if (!sockets) return;
  const message = JSON.stringify(payload);
  for (const ws of sockets) if (ws.readyState === WebSocket.OPEN) ws.send(message);
}

/** Pings every client periodically and terminates sockets that stop answering. */
function startHeartbeat(wss) {
  const timer = setInterval(() => {
    for (const ws of wss.clients) {
      if (ws.isAlive === false) { ws.terminate(); continue; }
      ws.isAlive = false;
      try { ws.ping(); } catch { /* socket already closing */ }
    }
  }, HEARTBEAT_MS);
  timer.unref();
  return timer;
}

module.exports = { add, remove, has, addresses, count, send, broadcast, startHeartbeat };
