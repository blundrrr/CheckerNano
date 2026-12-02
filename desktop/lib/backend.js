'use strict';
// Client for the Checker backend (balance feed and withdrawal preparation/broadcast).
// The backend is open source and lives in the `backend/` folder of this repository.

const EventEmitter = require('events');
// Host of the Checker backend. Defaults to the public instance; set CHECKER_API_HOST to point the app at your own
// self-hosted backend. It must serve HTTPS and WSS, and the value is a bare hostname (optionally with a port),
// no scheme and no path.
const HOST = process.env.CHECKER_API_HOST || 'checkerapi.live';

// Live balance over a websocket. Emits 'assets' ({ assets, sol, usd, price }) and 'status' ('connected' | 'offline').
// Reconnects by itself every 3 s until stop() is called.
class BalanceFeed extends EventEmitter {
  constructor() { super(); this.ws = null; this.address = null; this.timer = null; this.stopped = true; }
  start(address) { this.address = address; this.stopped = false; this._open(); }
  stop() { this.stopped = true; clearTimeout(this.timer); if (this.ws) try { this.ws.close(); } catch {} this.ws = null; }
  _open() {
    if (this.stopped) return;
    const WebSocket = require('ws'); const ws = this.ws = new WebSocket(`wss://${HOST}/checker/ws`);
    ws.on('open', () => { this.emit('status', 'connected'); ws.send(JSON.stringify({ type: 'subscribe', address: this.address, deviceId: 'checker-desktop' })); });
    ws.on('message', (d) => {
      let m; try { m = JSON.parse(d.toString()); } catch { return; }
      if (m.type !== 'assets' || !Array.isArray(m.assets)) return;
      const sol = m.assets.find((a) => a.symbol === 'SOL');
      const usd = m.assets.reduce((s, a) => s + (Number.isFinite(a.valueUsd) && a.valueUsd > 0 ? a.valueUsd : 0), 0);
      const amt = sol ? Number(sol.amount) : 0;
      let price = null;                                   // USD per 1 SOL, used for the "≈ $" estimate on the Withdraw screen
      if (sol) {
        // The backend isn't consistent about the price field name, so try the known ones and fall back to value / amount.
        const p = [sol.priceUsd, sol.price, sol.usdPrice].find((x) => Number.isFinite(x) && x > 0);
        price = p || (amt > 0 && Number.isFinite(sol.valueUsd) && sol.valueUsd > 0 ? sol.valueUsd / amt : null);
      }
      this.emit('assets', { assets: m.assets, sol: amt, usd, price });
    });
    const retry = () => { this.emit('status', 'offline'); if (!this.stopped) this.timer = setTimeout(() => this._open(), 3000); };
    ws.on('close', retry); ws.on('error', () => {});
  }
}
async function post(path, body) {
  const r = await fetch(`https://${HOST}${path}`, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
  return { code: r.status, json: await r.json().catch(() => ({})) };
}
// Withdrawals are a two-step handshake, so the private key never leaves the iPod:
// 1) the backend builds the message to sign (and checks the balance)
async function prepare(from, to, amount, mint = '') {
  const body = { address: from, to, amount: String(amount).replace(',', '.') };
  if (mint) body.mint = mint;
  const { code, json } = await post('/checker/withdraw/prepare', body);
  if (code !== 200 || !json.ok) throw new Error(json.message || 'Rejected');
  // feeLamports: the network fee read on-chain by the backend for these exact bytes (null if it could not).
  return { id: json.id, message: Buffer.from(json.message, 'base64'), ataRent: json.ataRentLamports || 0, feeLamports: json.feeLamports ?? null };
}
// 2) we send back ONLY the signature; the backend verifies it, broadcasts on-chain and answers once confirmed (up to ~75 s)
async function submit(id, sig64) {
  const { json } = await post(`/checker/withdraw/${id}/signature`, { signature: sig64.toString('base64') });
  return { status: json.status, signature: json.signature || '', error: json.error || json.message || '' };
}
module.exports = { BalanceFeed, prepare, submit };
