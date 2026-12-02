'use strict';
// Local state (userData/checker-state.json): the iPod's address, the last balance, transactions, sync sessions.
// This is what lets the app show the wallet and its history even when the iPod isn't plugged in.
const fs = require('fs'), path = require('path');

class Store {
  constructor(file) {
    this.file = file; this.d = { address: null, pubkey: null, balance: null, txs: [] };
    try { const j = JSON.parse(fs.readFileSync(file, 'utf8')); if (j && typeof j === 'object') this.d = { ...this.d, ...j }; } catch {}
    if (!Array.isArray(this.d.txs)) this.d.txs = [];
  }
  get(k) { return this.d[k]; }
  set(k, v) {
    this.d[k] = v;
    try {
      fs.mkdirSync(path.dirname(this.file), { recursive: true });
      // Write to a temp file and rename it over the real one: a crash mid-write can't leave a half-written state file.
      const tmp = this.file + '.tmp'; fs.writeFileSync(tmp, JSON.stringify(this.d, null, 1)); fs.renameSync(tmp, this.file);
    } catch {}
  }
}
module.exports = { Store };
