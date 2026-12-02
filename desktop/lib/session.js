'use strict';
// Session: the brain of the desktop app. It ties together the iPod link, the live balance feed and the backend API,
// and hands the UI everything as events: device, balance, net, state, note, ipod, txs, battery, fee.
// If you're building something on top of the iPod channel, this is the file to read first.
const EventEmitter = require('events');
const crypto = require('crypto');
const { msgs } = require('./protocol');
const backend = require('./backend');
const { mergeTxs } = require('./history');
const { resolveFee } = require('./fee');

// Base58 (Bitcoin alphabet) encoder: a Solana address is just the base58 of the 32-byte public key.
const b58 = (buf) => { const A = '123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz'; let n = BigInt('0x' + buf.toString('hex')), s = ''; while (n > 0n) { s = A[Number(n % 58n)] + s; n /= 58n; } for (const x of buf) { if (x) break; s = '1' + s; } return s; };
// Wraps a raw 32-byte ed25519 public key into the DER/SPKI form Node's crypto wants (the hex prefix is the fixed ASN.1 header).
const edKey = (pk) => crypto.createPublicKey({ key: Buffer.concat([Buffer.from('302a300506032b6570032100', 'hex'), pk]), format: 'der', type: 'spki' });
// The iPod accepts ids up to 40 characters: if the backend sends a longer one, a short id derived from it goes on the wire.
const wireId = (id) => (id.length <= 40 ? id : crypto.createHash('sha256').update(id).digest('hex').slice(0, 32));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// link = { identify() -> pubkey|null, deliver(Buffer), readResult(id) -> null|{status,sig}, release() }
// plus the optional ready() and readBattery(). DiskLink (lib/ipod.js) is the real one; the tests use a fake.
//
// Flow (all automatic):
//   1. A plugged-in iPod stays on "Connected": the PC reads the address from wallet.dat and follows the balance.
//   2. withdraw(): the PC builds the tx, writes inbox.bin (balance + request) and EJECTS from code.
//   3. The iPod (now owner of its disk again) shows the tx, asks for the PIN, signs and publishes the signature in the ring.
//   4. The PC, which still has the cable, peeks at the ring, verifies the signature and broadcasts it on-chain.
//   5. The PC remounts, writes the RESULT (confirmation) to inbox.bin and ejects again.
class Session extends EventEmitter {
  constructor(link, feed = new backend.BalanceFeed(), api = backend, opt = {}) {
    super(); this.link = link; this.feed = feed; this.api = api;
    // Timings, all in ms. scanMs: how often we look for the iPod. pollMs: how often we peek at the ring while waiting
    // for a signature. timeoutMs: how long we wait for the user to act on the iPod. pushDelayMs: debounce before a balance
    // push (every push is a mount + write + eject, so we batch). retryMs: back-off after a failed push. histMs: history
    // refresh. batt*: battery polling, and how long an unchanged beat takes to count as stale. syncSaveMs: throttle for
    // persisting sync sessions to disk.
    this.opt = { scanMs: 3000, pollMs: 1500, timeoutMs: 180000, pushDelayMs: 4000, retryMs: 30000, histMs: 30000, battMs: 5000, battFirstMs: 500, battStaleMs: 35000, syncSaveMs: 15000, ...opt };
    this.store = this.opt.store || null; this.fetchHistory = this.opt.history || null;   // both optional: without them it behaves like the first version
    this.pushTimer = null; this.pushed = null; this.ipodSeen = false; this.histTimer = null; this.txs = [];
    this.ejected = false; this.address = null; this.pubkey = null; this.last = null; this.busy = false; this.stopped = true; this.timer = null;
    // sync sessions (from the moment the iPod is recognised to the moment it's unplugged): [{ start, end, closed, sent, acked }] in ms
    this.syncs = (this.store && this.store.get('syncs')) || []; this.cur = null; this._syncSavedAt = 0;
    // battery, read from the iPod's trace ring
    this.battTimer = null; this.reading = false; this.beat = null; this.beatAt = 0; this.battLast = '';
    feed.on('assets', (d) => {
      this.last = d; this.emit('balance', d); this._queuePush();
      if (this.store) this.store.set('balance', { sol: d.sol, usd: d.usd, price: d.price || (this.store.get('balance') || {}).price || null, at: Date.now() });
    });
    feed.on('status', (s) => this.emit('net', s));
  }
  start() {
    this.stopped = false;
    // A saved wallet shows up immediately (balance, history) even with no iPod attached.
    const hex = this.store && this.store.get('pubkey');
    if (hex && /^[0-9a-f]{64}$/.test(hex)) {
      const b = this.store.get('balance');
      this._setWallet(Buffer.from(hex, 'hex'), false);
      if (b) this.emit('balance', { sol: b.sol, usd: b.usd, price: b.price || null, assets: [], cached: true, at: b.at });
    }
    this._scan();
  }
  // Sets/updates the wallet (from the iPod or from the saved state). If the address changes, the balance feed restarts.
  _setWallet(pk, fromIpod) {
    const addr = b58(pk), prev = this.address, changed = addr !== prev;
    this.pubkey = pk; this.address = addr;
    if (changed) {
      this.feed.stop(); this.feed.start(addr);
      if (prev) { this.last = null; this.pushed = null; this.txs = []; if (this.store) this.store.set('txs', []); }   // a different wallet: drop the old one's history
      if (this.store) { this.store.set('pubkey', pk.toString('hex')); this.store.set('address', addr); }
    }
    if (!prev && this.store) this.txs = this.store.get('txs') || [];
    this.emit('device', addr); this.emit('ipod', fromIpod); this.emit('txs', this.txs);
    this._histLoop(changed ? 0 : 1000);
    if (fromIpod) { this.ejected = false; this._syncOpen(); this.beat = null; this.beatAt = 0; this._queuePush(0); this._battLoop(this.opt.battFirstMs); }
  }
  _histLoop(delay) {
    clearTimeout(this.histTimer);
    if (this.stopped || !this.fetchHistory || !this.address) return;
    this.histTimer = setTimeout(async () => { await this.refreshTxs(); this._histLoop(this.opt.histMs); }, delay);
  }
  async refreshTxs() {
    if (!this.fetchHistory || !this.address) return;
    try {
      const known = new Set(this.txs.filter((t) => t.sol !== undefined || t.to).map((t) => t.sig));
      this._setTxs(mergeTxs(this.txs, await this.fetchHistory(this.address, known)));
    } catch {}
  }
  _setTxs(list) { this.txs = list; if (this.store) this.store.set('txs', list); this.emit('txs', list); }
  async _scan() {
    if (this.stopped || this.ejected) return;       // no scanning after an eject: it would remount the iPod and bring "Connected" back
    if (!this.busy && !this.ipodSeen) {
      this.busy = true;
      try {
        const pk = await this.link.identify();
        if (pk) { this.ipodSeen = true; this.emit('note', ''); this._setWallet(pk, true); }
        else this.emit('note', this.address ? 'iPod not connected' : 'Plug in your iPod and open Checker');
      } catch (e) { this.emit('note', e.message); }
      this.busy = false;
    }
    if (!this.ipodSeen && !this.stopped) this.timer = setTimeout(() => this._scan(), this.opt.scanMs);
  }
  // Keeps the iPod's balance in sync: it only pushes when the lamports changed (or were never sent).
  // Every push is a mount + write + eject, so a USD price wiggle on its own never triggers one.
  _queuePush(delay = this.opt.pushDelayMs) {
    if (!this.address || this.stopped) return;
    clearTimeout(this.pushTimer); this.pushTimer = setTimeout(() => this._push(), delay);
  }
  async _push() {
    if (this.stopped || !this.ipodSeen) return;                // no iPod: we push as soon as one is detected
    if (!this.last && !this._syncDirty()) return;
    if (this.busy) return this._queuePush(2000);               // already working on something (a signature, say): try again shortly
    const lamports = this.last ? Math.round(this.last.sol * 1e9) : null;
    if ((lamports === null || this.pushed === lamports) && !this._syncDirty()) return;
    this.busy = true;
    try { this.syncTouch(); await this.link.deliver(this._frames()); if (lamports !== null) this.pushed = lamports; this._syncSent(); this.emit('ipod', true); this.emit('note', 'Balance sent to the iPod'); }
    catch (e) { this.emit('note', 'Could not update the iPod: ' + e.message); this.emit('ipod', false); this._queuePush(this.opt.retryMs); }
    finally { this.busy = false; }
  }
  _balanceFrame() { return this.last ? msgs.balance(Math.round(this.last.sol * 1e9), Math.round(this.last.usd * 100), true) : Buffer.alloc(0); }
  // Everything that rides along on every write to the iPod's disk: the balance plus any sync sessions still to report.
  _frames() { return Buffer.concat([this._balanceFrame(), this._syncFrames()]); }

  // ---- Sync sessions: from when the iPod is recognised (cable in) to when it's unplugged (cable out) ----
  // Only the desktop knows those two moments, so it writes them to the iPod in a SYNC frame whenever it writes to the disk.
  // An unplugged cable can't be written to, so the end is the last moment we saw the iPod (syncTouch, called about every
  // 2.5 s by the presence watcher) and it reaches the iPod on the next connection (or when the app quits, which writes the close).
  _syncOpen() {
    const now = Date.now();
    for (const r of this.syncs) if (!r.closed) { r.closed = true; r.acked = false; }     // left open (cable pulled, app killed): closed at the last moment we saw the iPod
    this.cur = { start: now, end: now, closed: false, sent: false, acked: false };
    this.syncs.push(this.cur); this._syncSave(true);
  }
  syncTouch(now = Date.now()) {                  // the iPod is still there: move the end forward
    const c = this.cur; if (!c || c.closed) return;
    c.end = Math.max(c.end, now); this._syncSave(false);
  }
  syncEnd() {                                    // iPod unplugged (or app quitting): close the session
    const c = this.cur; if (!c || c.closed) return;
    c.closed = true; c.acked = false; this.cur = null; this._syncSave(true);
  }
  _syncSave(force) {
    const now = Date.now();
    if (!force && now - this._syncSavedAt < this.opt.syncSaveMs) return;    // touches are frequent, so disk writes are throttled
    this._syncSavedAt = now; this.syncs = this.syncs.slice(-8);
    if (this.store) this.store.set('syncs', this.syncs);
  }
  // Only the last 3 sessions are ever sent, and only those the iPod hasn't acknowledged yet.
  _syncFrames() { return Buffer.concat(this.syncs.slice(-3).filter((r) => !r.acked).map((r) => msgs.sync(r.start, r.end, r.closed))); }
  _syncDirty() { return this.syncs.slice(-3).some((r) => !r.acked && (r.closed || !r.sent)); }
  _syncSent() { for (const r of this.syncs.slice(-3)) { r.sent = true; if (r.closed) r.acked = true; } this._syncSave(true); }

  // ---- Battery: the app on the iPod writes it to the trace ring, the desktop reads it with a peek (works while ejected too) ----
  _battLoop(delay) {
    clearTimeout(this.battTimer);
    if (this.stopped || !this.link.readBattery) return;
    this.battTimer = setTimeout(async () => { await this._readBattery(); this._battLoop(this.opt.battMs); }, delay);
  }
  async _readBattery() {
    if (!this.ipodSeen || this.busy || this.reading) return;
    this.reading = true;
    try {
      const b = await this.link.readBattery(), now = Date.now();
      if (!b) return this._battSet(null);
      // A value is "live" only while the beat keeps changing. If it stops, the app isn't running (closed, or the iPod is
      // on the Connected screen) and what we have is just the last known reading.
      if (this.beat === null) { this.beat = b.beat; this.beatAt = 0; } else if (b.beat !== this.beat) { this.beat = b.beat; this.beatAt = now; }
      this._battSet({ percent: b.percent, charging: b.charging, mv: b.mv, stale: now - this.beatAt > this.opt.battStaleMs });
    } catch { this._battSet(null); }
    finally { this.reading = false; }
  }
  _battSet(v) { const k = JSON.stringify(v); if (k === this.battLast) return; this.battLast = k; this.emit('battery', v); }   // only emit on change

  // ---- Safe eject (the "Eject iPod" button): closes the sync session, writes the close to the iPod, releases it from Connected ----
  async eject() {
    if (!this.ipodSeen) throw new Error('iPod not connected');
    if (this.busy) throw new Error('Operation in progress: wait for it to finish');
    this.busy = true;
    try {
      clearTimeout(this.pushTimer); clearTimeout(this.battTimer);
      this.syncTouch(); this.syncEnd();                  // the session ends now
      try { const f = this._frames(); if (f.length) { await this.link.deliver(f); this._syncSent(); } else await this.link.release(); }
      catch (e) { this._syncOpen(); this._battLoop(this.opt.battMs); throw new Error('Could not eject: ' + e.message); }   // the iPod is still attached: the session carries on
      this.ejected = true; this.ipodSeen = false; this.battLast = '';
      this.emit('ipod', false); this.emit('battery', null); this.emit('note', 'Ejected safely - you can unplug the iPod');
    } finally { this.busy = false; }
  }
  // After an eject, with the iPod still attached: bring it back (the "Reconnect iPod" button).
  reconnect() { if (this.stopped || this.busy || this.ipodSeen) return; this.ejected = false; clearTimeout(this.timer); this._scan(); }

  // The PC builds the tx, the iPod shows it and asks for the PIN, the PC reads the signature back and broadcasts it.
  // The PC is never trusted with the key and never trusted blindly with the signature either: it's verified below.
  async withdraw({ to, amount, mint = '' }) {
    if (!this.address) throw new Error('iPod not connected');
    if (this.link.ready && !(await this.link.ready())) { this.emit('ipod', false); throw new Error('Plug in the iPod and open Checker to sign'); }
    if (this.busy) throw new Error('Another operation is in progress');
    this.busy = true;
    try {
      this.emit('fee', null); this.emit('state', 'preparing');
      const prep = await this.api.prepare(this.address, to, amount, mint);
      // The fee shown on the iPod next to the amount. It rides inside SIGN_REQ: there is no later frame that could update it.
      // null (nobody could read it) just means the iPod keeps showing "Waiting for desktop".
      const { fee } = await resolveFee(prep.message, prep.feeLamports, this.opt.fetchFee);
      this.emit('fee', fee === null ? null : Number(fee));
      this.emit('state', 'sending');
      clearTimeout(this.pushTimer);
      const wid = wireId(prep.id);
      this.syncTouch();
      await this.link.deliver(Buffer.concat([this._frames(), msgs.signReq(wid, prep.message, fee)]));   // writes the files + ejects
      this._syncSent();
      this.emit('state', 'waiting-device');
      const res = await this._waitResult(wid);
      if (res.status !== 0) throw new Error(res.status === 1 ? 'Rejected on the iPod' : 'Cancelled on the iPod');
      // Never broadcast a signature we haven't checked against this wallet's own public key.
      if (!crypto.verify(null, prep.message, edKey(this.pubkey), res.sig)) throw new Error('The iPod returned an invalid signature');
      this.emit('state', 'submitting');
      const out = await this.api.submit(prep.id, res.sig);
      const ok = out.status === 'confirmed';
      if (out.signature) this._setTxs(mergeTxs(this.txs, [{ sig: out.signature, time: Date.now(), dir: 'out', to, amount: String(amount), mint, fee: fee === null ? undefined : Number(fee), status: ok ? 'ok' : out.status || 'failed' }]));
      this.emit('state', ok ? 'confirmed' : 'failed');
      // Tell the iPod how it went so its screen can show the outcome. Best effort: the money has already moved (or not).
      try { this.syncTouch(); await this.link.deliver(Buffer.concat([this._frames(), msgs.result(wid, ok ? 0 : out.status === 'unknown' ? 2 : 1, out.signature)])); this._syncSent(); }
      catch (e) { this.emit('note', 'Sent, but could not update the iPod screen: ' + e.message); }
      if (!ok) throw new Error(out.error || out.status || 'Failed');
      return out.signature;
    } finally { this.busy = false; }
  }
  // Polls the ring until the iPod publishes a result for `id`. A few read errors in a row (cable pulled) abort early;
  // otherwise we wait for the user until timeoutMs.
  async _waitResult(id) {
    const end = Date.now() + this.opt.timeoutMs; let errs = 0;
    while (Date.now() < end) {
      await sleep(this.opt.pollMs);
      try { const r = await this.link.readResult(id); errs = 0; if (r) return r; }
      catch (e) { if (++errs >= 6) throw new Error('Lost contact with the iPod: ' + e.message); }
    }
    throw new Error('Timeout on the iPod');
  }
  // On exit: update the balance on the iPod and release it from Connected.
  async finish() {
    this.stopped = true; clearTimeout(this.timer); clearTimeout(this.pushTimer); this.feed.stop(); clearTimeout(this.histTimer); clearTimeout(this.battTimer);
    this.syncTouch(); this.syncEnd();                 // quitting with the iPod still attached: the sync session ends now
    if (this.busy || !this.address || !this.ipodSeen) return;
    try { const f = this._frames(); if (f.length) { await this.link.deliver(f); this._syncSent(); } else await this.link.release(); } catch {}
  }
  close() { this.stopped = true; clearTimeout(this.timer); clearTimeout(this.pushTimer); clearTimeout(this.histTimer); clearTimeout(this.battTimer); this.feed.stop(); }
}
module.exports = { Session, b58 };
