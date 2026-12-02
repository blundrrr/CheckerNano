'use strict';
// Renderer: pure UI. It never touches the iPod, the disk or the network: it only listens to the session events
// forwarded by the main process (window.checker, see preload.js) and calls the few actions that bridge exposes.
const $ = (id) => document.getElementById(id);
const IPOD_URL = 'ipod.svg';   // local image, nothing is downloaded
const ADDR_RE = /^[1-9A-HJ-NP-Za-km-z]{32,44}$/;   // base58, 32-44 chars: the shape of a Solana address (a shape check, not a checksum)
const STEP_ORDER = ['preparing', 'sending', 'waiting-device', 'submitting'];   // same names as the session's 'state' events
const ICON = {
  in: '<svg viewBox="0 0 24 24"><path d="M6 8v10h10M6 18 18 6"/></svg>',
  out: '<svg viewBox="0 0 24 24"><path d="M8 6h10v10M6 18 18 6"/></svg>',
  tx: '<svg viewBox="0 0 24 24"><path d="M7 4h10v16l-2.5-1.6L12 20l-2.5-1.6L7 20z"/><path d="M10 9h4M10 13h4"/></svg>',
  chev: '<svg class="chev" viewBox="0 0 24 24"><path d="m9 6 6 6-6 6"/></svg>',
};

// All UI state lives here. `ipod` = a live iPod is attached; `ejected` = we ejected it on purpose and are waiting for Reconnect.
const S = { addr: '', ipod: false, sol: null, price: null, txs: [], view: 'deposit', sel: null, temp: null, busy: false };

/* ---------- utils ---------- */
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text !== undefined) e.textContent = text; return e; };
const short = (s, a = 6, b = 6) => (s && s.length > a + b + 1 ? s.slice(0, a) + '…' + s.slice(-b) : s || '');
let toastT;
const toast = (t) => { const n = $('toast'); n.textContent = t; n.classList.add('show'); clearTimeout(toastT); toastT = setTimeout(() => n.classList.remove('show'), 1600); };
const copy = async (text, msg = 'Copied') => {
  try { await navigator.clipboard.writeText(text); }
  catch { const t = el('textarea'); t.value = text; document.body.append(t); t.select(); try { document.execCommand('copy'); } catch {} t.remove(); }
  toast(msg);
};
// Lamports -> SOL text with up to 9 decimals, trailing zeros trimmed (5000 -> "0.000005"): the same text the iPod shows.
const fmtLamports = (l) => { const n = BigInt(Math.round(l)), whole = n / 1000000000n, frac = String(n % 1000000000n).padStart(9, '0').replace(/0+$/, ''); return frac ? whole + '.' + frac : String(whole); };
const fmtSol = (n) => (Math.abs(n) >= 1 ? n.toFixed(4) : n.toFixed(6).replace(/0{1,2}$/, ''));
const bridge = window.checker;
const on = (ev, fn) => bridge.on(ev, fn);

/* ---------- iPod image (with a drawn fallback if the file is missing) ---------- */
function fallbackIpod() {
  const NS = 'http://www.w3.org/2000/svg', s = document.createElementNS(NS, 'svg');
  s.setAttribute('viewBox', '0 0 100 200'); s.setAttribute('class', 'fallback'); s.setAttribute('aria-label', 'iPod nano 7');
  s.innerHTML = '<defs><linearGradient id="g" x1="0" x2="1"><stop offset="0" stop-color="#4a4a4f"/><stop offset=".5" stop-color="#2a2a2e"/><stop offset="1" stop-color="#47474c"/></linearGradient></defs>'
    + '<rect x="4" y="2" width="92" height="196" rx="17" fill="url(#g)"/><rect x="11" y="11" width="78" height="120" rx="6" fill="#000"/>'
    + '<rect x="14" y="14" width="72" height="114" rx="4" fill="#0c0c10"/><rect x="26" y="52" width="48" height="6" rx="3" fill="#00C853" opacity=".85"/><rect x="34" y="66" width="32" height="4" rx="2" fill="#fff" opacity=".35"/>'
    + '<circle cx="50" cy="165" r="16" fill="none" stroke="#6a6a70" stroke-width="2"/><rect x="45" y="161" width="10" height="10" rx="2" fill="none" stroke="#6a6a70" stroke-width="1.6"/>';
  return s;
}
(() => {
  const img = $('ipodImg');
  img.addEventListener('error', () => img.replaceWith(fallbackIpod()), { once: true });
  img.src = IPOD_URL;
})();

/* ---------- tabs ---------- */
function show(view) {
  S.view = view;
  document.querySelectorAll('.tile').forEach((t) => t.setAttribute('aria-selected', String(t.dataset.view === view)));
  document.querySelectorAll('.view').forEach((v) => { v.hidden = v.id !== 'view-' + view; });
  if (view === 'history') renderHistory();
}
$('tabs').addEventListener('click', (e) => { const t = e.target.closest('.tile'); if (t) show(t.dataset.view); });

/* ---------- sidebar / status ---------- */
// Three states: 'on' (iPod attached), 'saved' (we know the wallet from last time but no iPod now), 'searching' (nothing yet).
function paintStatus() {
  const st = $('status'), side = document.querySelector('.side');
  const s = S.ipod ? 'on' : S.addr ? 'saved' : 'searching';
  st.dataset.s = s;
  $('statusText').textContent = { on: 'Connected', saved: 'Not connected', searching: 'Looking for your iPod…' }[s];
  side.dataset.off = S.ipod ? '0' : '1';
}
// Battery is just an icon, no text: level = fill, charging = bolt, last known value = faded, no data = empty and grey.
function paintBattery(b) {
  const w = $('batt');
  if (!b || typeof b.percent !== 'number') {
    w.dataset.lvl = 'none'; w.dataset.chg = '0'; w.dataset.stale = '0'; $('battFill').style.width = '0'; w.setAttribute('aria-label', 'Battery unknown'); return;
  }
  const p = Math.max(0, Math.min(100, Math.round(b.percent)));
  w.dataset.lvl = p <= 15 ? 'low' : p <= 30 ? 'mid' : 'ok';
  w.dataset.chg = b.charging ? '1' : '0'; w.dataset.stale = b.stale ? '1' : '0';
  $('battFill').style.width = p + '%';
  w.setAttribute('aria-label', 'Battery ' + p + '%' + (b.charging ? ', charging' : ''));
}
function paintAddress() {
  const a = $('addr'); a.disabled = !S.addr; a.textContent = S.addr ? short(S.addr, 6, 6) : 'Waiting for iPod';
  $('depAddr').textContent = S.addr || '—';
  $('solscanAddr').disabled = !S.addr; $('copyAddr').disabled = !S.addr;
  renderQr();
}
$('addr').onclick = () => S.addr && copy(S.addr, 'Address copied');

/* ---------- deposit ---------- */
function renderQr() {
  const card = $('qrCard');
  if (!S.addr) { card.innerHTML = ''; card.append(el('div', 'empty', 'Plug in your iPod to show the deposit address')); card.disabled = true; return; }
  card.disabled = false; card.innerHTML = QR.svg(S.addr);
}
$('qrCard').onclick = () => { if (!S.addr) return; $('zoomCard').innerHTML = QR.svg(S.addr, { radius: 2.4 }); $('zoom').hidden = false; };
$('zoom').onclick = () => { $('zoom').hidden = true; };
document.addEventListener('keydown', (e) => { if (e.key === 'Escape') { if (!$('zoom').hidden) $('zoom').hidden = true; else closeTx(); } });
$('copyAddr').onclick = () => S.addr && copy(S.addr, 'Address copied');
$('solscanAddr').onclick = () => S.addr && bridge.openAddress && bridge.openAddress(S.addr);

/* ---------- withdraw ---------- */
const parseAmt = () => $('amt').value.trim().replace(',', '.');   // accept a decimal comma
// Validates the form. With showErr it also paints the inline errors; either way it returns whether Send can be enabled.
// This is only a first line of defence: the backend re-checks everything and the iPod shows the real transaction before signing.
function validate(showErr) {
  const to = $('to').value.trim(), a = parseAmt();
  let toErr = '', amtErr = '';
  if (to && !ADDR_RE.test(to)) toErr = 'This is not a valid Solana address';
  else if (to && S.addr && to === S.addr) toErr = 'This is your own address';
  const n = Number(a);
  if (a && (!/^\d*\.?\d*$/.test(a) || !(n > 0))) amtErr = 'Enter an amount greater than 0';
  else if (a && S.sol !== null && n > S.sol) amtErr = 'Not enough balance';
  const ok = ADDR_RE.test(to) && !toErr && a !== '' && !amtErr && n > 0;
  if (showErr) {
    $('toErr').textContent = toErr; $('amtErr').textContent = amtErr;
    $('to').closest('.field').classList.toggle('bad', !!toErr); $('amt').closest('.field').classList.toggle('bad', !!amtErr);
  }
  return ok;
}
// The "≈ $" estimate under the amount, using the SOL price from the latest balance update.
function paintUsd() {
  const n = Number(parseAmt()), box = $('amtUsd');
  if (!S.price || !(n > 0) || !/^\d*\.?\d*$/.test(parseAmt())) { box.hidden = true; box.textContent = ''; return; }
  const v = n * S.price;
  box.textContent = '≈ ' + (v < 0.01 ? '< $0.01' : '$' + v.toLocaleString(undefined, { minimumFractionDigits: 2, maximumFractionDigits: 2 }));
  box.hidden = false;
}
function refreshSend() {
  const b = $('send'), ok = validate(true); paintUsd();
  b.disabled = !S.ipod || S.busy || !ok;
  b.classList.toggle('ready', S.ipod && !S.busy && ok);
  b.textContent = !S.ipod ? 'Plug in the iPod to send' : S.busy ? 'Waiting for the iPod…' : 'Send to iPod for signing';
  ['to', 'amt', 'paste', 'max'].forEach((i) => { $(i).disabled = S.busy; });
}
['to', 'amt'].forEach((i) => $(i).addEventListener('input', () => { hideResult(); paintFee(null); refreshSend(); }));
$('paste').onclick = async () => { try { $('to').value = (await navigator.clipboard.readText()).trim(); hideResult(); refreshSend(); } catch { toast('Clipboard not available'); } };
// Max leaves a hair (0.00001 SOL) behind and rounds down to 6 decimals, so the amount can't exceed the balance by rounding.
$('max').onclick = () => { if (S.sol === null) return; $('amt').value = String(Math.max(0, Math.floor((S.sol - 0.00001) * 1e6) / 1e6)); hideResult(); refreshSend(); };

// Progress list: steps before the current one are "done", the current one spins.
function paintSteps(state) {
  const list = $('steps');
  const idx = STEP_ORDER.indexOf(state);
  list.querySelectorAll('li').forEach((li, i) => {
    li.classList.toggle('done', state === 'confirmed' || (idx >= 0 && i < idx));
    li.classList.toggle('active', idx === i);
  });
}
// Animated boxes under the form (fees, steps, result): scale + opacity + translate over 0.2 s, in and out.
// popIn() shows the node and starts the entrance; popOut() starts the exit and hides the node once it has finished.
// After an entrance the view follows the bottom, so the newest box is always in sight.
const POP_MS = 200;
const followBottom = () => requestAnimationFrame(() => { const m = document.querySelector('.main'); if (m) m.scrollTo({ top: m.scrollHeight, behavior: 'smooth' }); });
function popIn(node) {
  clearTimeout(node._t);
  if (!node.hidden && node.classList.contains('pop-on')) return;
  node.hidden = false; void node.offsetWidth;            // force a layout so the transition starts from the hidden state
  node.classList.add('pop-on'); followBottom();
}
function popOut(node) {
  if (node.hidden) return;
  node.classList.remove('pop-on'); clearTimeout(node._t);
  node._t = setTimeout(() => { node.hidden = true; }, POP_MS);
}
// Fee box. It appears first, as soon as Withdraw is pressed, with placeholders; the numbers arrive once the transaction
// is built. The total is amount + fee for the SOL being sent, and only an estimate of what leaves the wallet.
function showFeesPending() {
  S.fee = null; $('feeVal').textContent = '…'; $('feeTotal').textContent = '…';
  S.feesAt = performance.now(); popIn($('fees'));
}
function paintFee(lamports) {
  if (typeof lamports !== 'number') { S.fee = null; popOut($('fees')); return; }
  S.fee = lamports;
  const amt = Number(parseAmt()), total = Number.isFinite(amt) && amt > 0 ? Math.round(amt * 1e9) + lamports : null;
  $('feeVal').textContent = fmtLamports(lamports) + ' SOL';
  $('feeTotal').textContent = total === null ? '–' : fmtLamports(total) + ' SOL';
  popIn($('fees'));
}
// The progress box enters after the fee box has finished its own entrance.
function revealSteps() {
  const wait = Math.max(0, POP_MS - (performance.now() - (S.feesAt || 0)));
  clearTimeout(S.stepsT); S.stepsT = setTimeout(() => popIn($('steps')), wait);
}
function hideSteps() { clearTimeout(S.stepsT); popOut($('steps')); }
function hideResult() { popOut($('result')); }
function showResult(ok, msg, sig) {
  const r = $('result'); r.classList.remove('ok', 'fail'); r.classList.add(ok ? 'ok' : 'fail'); r.textContent = '';
  r.append(el('b', '', ok ? 'Transaction confirmed' : 'Transaction not sent'));
  if (!ok) r.append(el('span', '', msg));
  if (sig) {
    r.append(el('span', 'mono', sig));
    const row = el('div', 'row'), b1 = el('button', 'btn pill', 'View on Solscan'), b2 = el('button', 'btn pill', 'Copy signature');
    b1.type = b2.type = 'button'; b1.onclick = () => bridge.openTx && bridge.openTx(sig); b2.onclick = () => copy(sig, 'Signature copied');
    row.append(b1, b2); r.append(row);
  }
  popIn(r);
}
on('fee', (l) => { if (typeof l === 'number') paintFee(l); });   // null from the session only means "not known yet": the placeholders stay
on('state', (s) => {
  if (STEP_ORDER.includes(s)) { revealSteps(); hideResult(); }
  if (s === 'sending' && S.fee === null) { $('feeVal').textContent = 'Not available'; $('feeTotal').textContent = '–'; }   // nobody could read the fee: the iPod shows "Waiting for desktop"
  paintSteps(s);
});
$('wdForm').addEventListener('submit', async (e) => {
  e.preventDefault(); if ($('send').disabled) return;
  S.busy = true; hideResult(); showFeesPending(); paintSteps('preparing'); revealSteps(); refreshSend(); paintEject();
  const r = await bridge.withdraw({ to: $('to').value.trim(), amount: parseAmt() });
  S.busy = false; paintEject();
  if (r.ok) {
    const sent = { sig: r.signature, time: Date.now(), dir: 'out', to: $('to').value.trim(), amount: parseAmt(), status: 'ok' };
    hideSteps(); $('to').value = ''; $('amt').value = ''; hideResult(); paintFee(null);
    openTx(r.signature, sent);   // animated overlay, same as clicking a transaction in the history
  }
  else { hideSteps(); showResult(false, r.error || 'Unknown error'); }
  refreshSend();
});

/* ---------- history ---------- */
// Turns a transaction record into what the UI needs. Entries come from two places (see mergeTxs in lib/history.js):
// on-chain data has `sol` (signed delta), locally recorded withdrawals have `amount` and `to`.
function describe(t) {
  const bad = t.status && t.status !== 'ok', dir = t.dir === 'in' || t.dir === 'out' ? t.dir : null;
  let amount = '', num = null;
  if (t.sol !== undefined) { num = t.sol; amount = (t.sol > 0 ? '+' : t.sol < 0 ? '−' : '') + fmtSol(Math.abs(t.sol)) + ' SOL'; }
  else if (t.amount) amount = '−' + t.amount + (t.mint ? '' : ' SOL');
  return { bad, dir, amount, num, title: dir === 'in' ? 'Received' : dir === 'out' ? 'Sent' : 'Transaction', cls: bad ? 'bad' : dir === 'in' ? 'in' : '' };
}
function dayLabel(ms) {
  if (!ms) return 'Unknown date';
  const d = new Date(ms), n = new Date(), y = new Date(Date.now() - 864e5);
  const same = (a, b) => a.toDateString() === b.toDateString();
  return same(d, n) ? 'Today' : same(d, y) ? 'Yesterday' : d.toLocaleDateString(undefined, { day: 'numeric', month: 'long', year: 'numeric' });
}
function icon(d, big) {
  const i = el('div', 'ico ' + d.cls); i.innerHTML = d.dir === 'in' ? ICON.in : d.dir === 'out' ? ICON.out : ICON.tx; return i;
}
function renderHistory() {
  const box = $('txs'); box.textContent = '';
  if (!S.txs.length) { box.append(el('div', 'empty-h', S.addr ? 'No transactions yet' : 'Plug in your iPod to see its history')); return; }
  let last = null;
  for (const t of S.txs) {
    const d = describe(t), label = dayLabel(t.time);
    if (label !== last) { box.append(el('div', 'day', label)); last = label; }
    const row = el('button', 'row-tx'); row.type = 'button';
    const mid = el('div', 'mid'), b = el('b', '', d.title);
    if (d.bad) b.append(el('span', 'badge', t.status));
    mid.append(b, el('span', '', t.to ? 'to ' + short(t.to) : short(t.sig, 8, 8) + (t.time ? ' · ' + new Date(t.time).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }) : '')));
    const amt = el('div', 'amt ' + d.cls, d.amount); row.append(icon(d), mid, amt); row.insertAdjacentHTML('beforeend', ICON.chev);
    row.onclick = () => openTx(t.sig);
    box.append(row);
  }
}

/* ---------- transaction overlay ---------- */
// Counts the amount up from 0 with an ease-out curve (650 ms).
function countUp(node, to, sign) {
  const t0 = performance.now(), dur = 650;
  const step = (now) => { const p = Math.min(1, (now - t0) / dur), e = 1 - Math.pow(1 - p, 3); node.textContent = sign + fmtSol(to * e) + ' SOL'; if (p < 1) requestAnimationFrame(step); };
  requestAnimationFrame(step);
}
function renderDetail(t) {
  const box = $('txDetail'); box.textContent = '';
  const d = describe(t), head = el('div', 'd-head');
  const ic = el('div', 'badge-ico ' + (d.bad ? 'bad' : d.dir || 'out')); ic.innerHTML = d.dir === 'in' ? ICON.in : d.dir === 'out' ? ICON.out : ICON.tx;
  const big = el('div', 'big ' + d.cls, d.amount || d.title);
  if (d.num !== null && !d.bad) { big.textContent = (d.num > 0 ? '+' : d.num < 0 ? '−' : '') + '0.0000 SOL'; countUp(big, Math.abs(d.num), d.num > 0 ? '+' : d.num < 0 ? '−' : ''); }
  head.append(ic, big, el('span', 'dim', d.title + (t.time ? ' · ' + new Date(t.time).toLocaleString() : '')));
  const kv = el('dl', 'kv'); let n = 0;
  const add = (k, v, cls) => { const r = el('div'), dd = el('dd', cls || '', v); r.style.animationDelay = (0.18 + 0.05 * n++) + 's'; r.append(el('dt', 'dim', k), dd); kv.append(r); return dd; };
  const bad = t.status && t.status !== 'ok';
  add('Status', bad ? t.status[0].toUpperCase() + t.status.slice(1) : 'Confirmed').style.color = bad ? 'var(--red)' : 'var(--batt)';
  add('Type', d.title);
  if (t.time) add('Date', new Date(t.time).toLocaleString());
  if (t.to) add('To', t.to, 'mono'); else if (d.dir === 'in' && S.addr) add('To', S.addr, 'mono');
  if (typeof t.fee === 'number') add('Network fee', fmtLamports(t.fee) + ' SOL');
  add('Signature', t.sig, 'mono');
  const row = el('div', 'row'), b1 = el('button', 'btn pill ok', 'View on Solscan'), b2 = el('button', 'btn pill', 'Copy signature');
  b1.onclick = () => bridge.openTx && bridge.openTx(t.sig); b2.onclick = () => copy(t.sig, 'Signature copied'); row.append(b1, b2);
  box.append(head, kv, row);
}
function openTx(sig, fallback) {
  const t = S.txs.find((x) => x.sig === sig) || fallback; if (!t) return;
  S.sel = sig; renderDetail(t);
  const o = $('txOverlay'); o.classList.remove('closing'); o.hidden = false; $('txSheet').scrollTop = 0; $('txClose').focus({ preventScroll: true });
}
function closeTx() {
  const o = $('txOverlay'); if (o.hidden || o.classList.contains('closing')) return;
  S.sel = null; o.classList.add('closing'); setTimeout(() => { o.hidden = true; o.classList.remove('closing'); }, 180);   // wait for the closing animation
}
$('txClose').onclick = closeTx;
$('txOverlay').addEventListener('mousedown', (e) => { if (e.target === $('txOverlay')) closeTx(); });

/* ---------- events from the session ---------- */
on('note', (t) => { $('note').textContent = t || ''; });
on('device', (a) => { S.addr = a; paintAddress(); paintStatus(); refreshSend(); });
on('ipod', (c) => { S.ipod = !!c; if (c) S.ejected = false; paintStatus(); refreshSend(); paintEject(); });
// The eject button has three faces: "Eject iPod", "Ejecting…" and, once ejected, "Reconnect iPod".
// It's disabled while an eject is running, while a withdrawal is in progress, and when there's nothing to eject or reconnect.
function paintEject() {
  const b = $('eject'), t = $('ejectText');
  b.disabled = S.ejecting || (!S.ipod && !S.ejected) || (S.ipod && S.busy);
  b.classList.toggle('ready', !b.disabled && S.ipod);
  t.textContent = S.ejecting ? 'Ejecting…' : S.ejected ? 'Reconnect iPod' : 'Eject iPod';
}
$('eject').onclick = async () => {
  if (S.ejecting) return;
  if (S.ejected) { S.ejected = false; paintEject(); bridge.reconnect(); return; }
  S.ejecting = true; paintEject();
  const r = await bridge.eject();
  S.ejecting = false; if (r.ok) S.ejected = true; else toast(r.error || 'Eject failed');
  paintEject();
};
on('battery', paintBattery);
on('balance', (b) => {
  S.sol = b.sol; $('sol').textContent = b.sol.toFixed(4);
  if (b.price > 0) S.price = b.price;
  $('usd').textContent = b.usd.toLocaleString(undefined, { minimumFractionDigits: 2, maximumFractionDigits: 2 });
  if (b.cached) setNet('saved'); refreshSend();   // a cached balance (from disk, not from the live feed) is flagged as "Saved data"
});
function setNet(s) { const n = $('net'); n.dataset.s = s === 'connected' ? 'on' : s; $('netText').textContent = s === 'connected' ? 'Live' : s === 'saved' ? 'Saved data' : 'Offline'; }
on('net', setNet);
on('txs', (list) => { S.txs = list || []; if (S.view === 'history') renderHistory(); });

/* ---------- init ---------- */
paintAddress(); paintStatus(); paintBattery(null); refreshSend(); show('deposit');
