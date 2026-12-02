'use strict';
// Electron main process.
// It owns the single Session (lib/session.js), which talks to the iPod and to the balance backend, and forwards
// the session's events to the renderer. The renderer only gets the tiny IPC surface defined in preload.js: it never
// touches the disk, the iPod or the network by itself.
const { app, BrowserWindow, ipcMain, shell } = require('electron');
const path = require('path');
const { Session } = require('./lib/session');
const { Mac, ensureSgRaw } = require('./lib/mac');
const { DiskLink } = require('./lib/ipod');
const { Store } = require('./lib/store');
const { fetchChain } = require('./lib/history');
const { watchPresence } = require('./presence');
let win, session = null, quitting = false, stopWatch = null;
// Fire-and-forget push to the renderer. The window may already be gone while the app is shutting down.
const send = (ch, d) => win && !win.isDestroyed() && win.webContents.send(ch, d);

// App icon (source: build/icon.svg). Packaged builds pick up build/icon.icns (macOS) and build/icon.ico (Windows) by
// convention; these two lines cover running from source and the window icon on Windows/Linux. The macOS variant has
// the transparent margin Apple's icon grid expects, otherwise the Dock would show it larger than every other app.
const ICON = path.join(__dirname, 'build', 'icon.png'), ICON_MAC = path.join(__dirname, 'build', 'icon-mac.png');

app.whenReady().then(async () => {
  if (process.platform === 'darwin' && app.dock) app.dock.setIcon(ICON_MAC);
  win = new BrowserWindow({
    width: 1080, height: 720, resizable: false, maximizable: false, fullscreenable: false, backgroundColor: '#000', title: 'Checker Nano', icon: ICON,
    titleBarStyle: 'hiddenInset', trafficLightPosition: { x: 18, y: 16 },   // macOS: title bar blends into the window; other platforms keep the system one
    webPreferences: { preload: path.join(__dirname, 'preload.js'), contextIsolation: true, sandbox: true },
  });
  // Lock the window down: no popups, and no navigating away from the bundled page.
  win.webContents.setWindowOpenHandler(() => ({ action: 'deny' }));
  win.webContents.on('will-navigate', (e) => e.preventDefault());
  await win.loadFile('renderer/index.html');

  // Wallet and history are cached on disk, so the UI is useful even with no iPod attached.
  // The iPod itself is discovered in the background by the session's scan loop.
  const store = new Store(path.join(app.getPath('userData'), 'checker-state.json'));
  let link;
  // If the SCSI helper can't be built (no Xcode command line tools, say) we don't crash: every iPod call fails with
  // the original error, which ends up in the UI note, and the cached wallet view keeps working.
  try { link = new DiskLink(new Mac(await ensureSgRaw(app.getPath('userData')))); }
  catch (e) { const err = () => { throw new Error(e.message); }; link = { identify: async () => { err(); }, deliver: err, readResult: err, release: async () => {}, ready: async () => false }; }
  session = new Session(link, undefined, undefined, { store, history: fetchChain, scanMs: 4000 });
  // Every session event is mirrored 1:1 to the renderer under the same name (the allowed list lives in preload.js too).
  for (const ev of ['device', 'balance', 'net', 'state', 'note', 'ipod', 'txs', 'battery', 'fee']) session.on(ev, (d) => send(ev, d));
  session.start();
  stopWatch = watchPresence(session, link, send);
});

// On quit: write the latest balance to the iPod and release it from "Connected" mode (eject) so it's usable again.
// The wait is capped at 20 s so a stuck disk can never keep the app alive.
app.on('before-quit', (e) => {
  if (quitting || !session) return;
  e.preventDefault(); quitting = true; if (stopWatch) stopWatch();
  Promise.race([session.finish(), new Promise((r) => setTimeout(r, 20000))]).finally(() => app.exit(0));
});
app.on('window-all-closed', () => app.quit());

ipcMain.handle('withdraw', async (_, req) => {
  if (!session) return { ok: false, error: 'Not ready' };
  try { return { ok: true, signature: await session.withdraw(req) }; }
  catch (e) { return { ok: false, error: e.message }; }
});

ipcMain.handle('eject', async () => {
  if (!session) return { ok: false, error: 'Not ready' };
  try { await session.eject(); return { ok: true }; } catch (e) { return { ok: false, error: e.message }; }
});
ipcMain.handle('reconnect', () => { if (session) session.reconnect(); return { ok: true }; });

// Solscan links: the URL is always built here, never passed in by the renderer. The renderer only sends a bare
// base58 string, which we validate before it goes anywhere near a URL. The cluster is inferred from CHECKER_RPC,
// the same variable lib/history.js uses.
const cluster = () => { const r = process.env.CHECKER_RPC || ''; return /devnet/.test(r) ? '?cluster=devnet' : /testnet/.test(r) ? '?cluster=testnet' : ''; };
const B58 = /^[1-9A-HJ-NP-Za-km-z]{32,100}$/;
ipcMain.handle('open-tx', (_, sig) => { if (typeof sig === 'string' && B58.test(sig)) shell.openExternal('https://solscan.io/tx/' + sig + cluster()); });
ipcMain.handle('open-address', (_, a) => { if (typeof a === 'string' && B58.test(a)) shell.openExternal('https://solscan.io/account/' + a + cluster()); });
