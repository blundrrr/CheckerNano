'use strict';
// The only bridge between the sandboxed renderer and the main process.
// Events are whitelisted, so the page can't subscribe to arbitrary IPC channels.
const { contextBridge, ipcRenderer } = require('electron');
const EVENTS = new Set(['device', 'balance', 'net', 'state', 'note', 'ipod', 'txs', 'battery', 'fee']);
contextBridge.exposeInMainWorld('checker', {
  on: (ev, cb) => { if (EVENTS.has(ev)) ipcRenderer.on(ev, (_, d) => cb(d)); },
  withdraw: (req) => ipcRenderer.invoke('withdraw', req),
  eject: () => ipcRenderer.invoke('eject'),
  reconnect: () => ipcRenderer.invoke('reconnect'),
  openTx: (sig) => ipcRenderer.invoke('open-tx', sig),
  openAddress: (addr) => ipcRenderer.invoke('open-address', addr),
});
