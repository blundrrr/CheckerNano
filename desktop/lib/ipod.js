'use strict';
// The channel to the iPod, fully automatic. There is no USB API and no serial port, so we use two side doors:
//   PC -> iPod : mount the disk, write /Data/Checker/inbox.bin, sync, then EJECT from code.
//   iPod -> PC : read the signature from the trace ring in DRAM with a SCSI peek (iPod ejected, no "Connected" screen).
// The full picture, including the frame and ring formats, is in PROTOCOL.md.
const fs = require('fs'), path = require('path');
const ring = require('./ring');

const INBOX = ['Data', 'Checker', 'inbox.bin'], WALLET = ['Data', 'Checker', 'wallet.dat'];

let seq = 0;
class DiskLink {
  // mac: { findDisk, present, load, mountPoint, sync, eject, peek }  (see lib/mac.js; tests pass a fake)
  constructor(mac) { this.mac = mac; this.ringAddr = null; this.lastCount = -1; this.cache = null; }

  // Makes sure the disk is mounted: if the iPod was ejected, "load" it again (the Connected screen comes back).
  async _disk() {
    let dev = await this.mac.findDisk();
    if (!dev) {
      if (!(await this.mac.present())) throw new Error('iPod not found: check the cable');
      dev = await this.mac.load();
    }
    return dev;
  }

  // Reads the wallet address (public key) from wallet.dat. It's stored in the clear, so no PIN is needed.
  // Returns null when no iPod is attached.
  async identify() {
    let dev = await this.mac.findDisk();
    if (!dev) { if (!(await this.mac.present())) return null; dev = await this.mac.load(); }
    const mp = await this.mac.mountPoint(dev), f = path.join(mp, ...WALLET);
    if (!fs.existsSync(f)) throw new Error('No Checker wallet on this iPod yet');
    const w = fs.readFileSync(f);
    // Layout: 'CHKW' magic, version byte, ..., 32-byte public key at offset 40.
    if (w.length < 72 || w.toString('latin1', 0, 4) !== 'CHKW' || w[4] !== 1) throw new Error('wallet.dat is not valid');
    return Buffer.from(w.subarray(40, 72));
  }

  // Is the iPod plugged in (even if it's currently ejected)? Lets us refuse early instead of preparing a tx we couldn't sign.
  async ready() { return !!(await this.mac.findDisk()) || (await this.mac.present()); }

  // Writes the frames and ejects: the iPod gets its disk back and finds the file.
  // We write two identical copies: a fresh name on every delivery (inNNNNNN.bin, 8.3 style) and inbox.bin. The iPod
  // runs only one of them and deletes the other. The fresh name can't collide with a stale entry in the iPod's
  // directory cache (a reused name could be served from there instead of the new file).
  async deliver(frames) {
    const dev = await this._disk(), mp = await this.mac.mountPoint(dev);
    const dir = path.join(mp, ...INBOX.slice(0, -1)); fs.mkdirSync(dir, { recursive: true });
    for (const f of fs.readdirSync(dir)) if (/^in[0-9a-z]*\.bin$/i.test(f)) { try { fs.unlinkSync(path.join(dir, f)); } catch {} }
    const uniq = 'in' + String((Math.floor(Date.now() / 1000) + (seq++ % 100)) % 1000000).padStart(6, '0') + '.bin';
    for (const name of [uniq, INBOX[INBOX.length - 1]]) {
      const fd = fs.openSync(path.join(dir, name), 'w');
      try { fs.writeSync(fd, frames); fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
    }
    await this.mac.sync();
    await this.mac.eject(dev);
    this.lastCount = -1;
  }

  // Hands the iPod back (eject) if the Mac is still holding it as a disk.
  async release() { const dev = await this.mac.findDisk(); if (dev) await this.mac.eject(dev); }

  // Ring entries in chronological order, or null when there's no ring. The full ring is only re-read when its counter
  // changed: a peek is one SCSI round trip per 512 bytes, so we avoid re-reading 4 KB for nothing.
  async _entries() {
    if (!this.ringAddr) this.ringAddr = ring.ringAddress(await this.mac.peek(ring.REPORT, 512));
    const head = await this.mac.peek(this.ringAddr, 16);
    if (head.readUInt32LE(0) !== ring.RING_MAGIC) { this.ringAddr = null; this.cache = null; this.lastCount = -1; return null; }   // iPod rebooted? drop everything and re-discover
    const count = head.readUInt32LE(8);
    if (count === this.lastCount && this.cache) return this.cache;
    const entries = ring.parseRing(await this.mac.peek(this.ringAddr, ring.RING_BYTES));
    this.lastCount = count; this.cache = entries;
    return entries;
  }

  // Looks in the ring for the answer to request `id`. null = not there yet.
  async readResult(id) { const e = await this._entries(); return e ? ring.findResult(e, id) : null; }

  // Latest battery reading published by the iPod app (percent, charging, mV, beat). null = nothing in the ring.
  async readBattery() { const e = await this._entries(); return e ? ring.findBattery(e) : null; }
}
module.exports = { DiskLink };
