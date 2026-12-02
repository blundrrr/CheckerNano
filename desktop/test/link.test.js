'use strict';
// Plain Node tests, no framework: `npm test`. Everything runs against a simulated iPod (see fakeIpod below),
// so no hardware is needed. The ring fixture is the exact byte layout the real firmware code (ck_usb.c) produces.
const assert = require('assert'); const crypto = require('crypto'); const fs = require('fs'); const path = require('path'); const EventEmitter = require('events');
const { Decoder, encode, T, msgs, crc16, parse, localSecs } = require('../lib/protocol');
const { Session, b58 } = require('../lib/session');
const { maxFeeLamports, resolveFee, b58decode } = require('../lib/fee');
const ring = require('../lib/ring');

// 1) framing: resync after noise + a bad CRC
{
  const got = []; const d = new Decoder((t, p) => got.push([t, p]));
  const f = msgs.balance(2418000000, 35210); const bad = Buffer.from(f); bad[8] ^= 1;
  d.push(Buffer.concat([Buffer.from([1, 2, 3]), bad, f.subarray(0, 6)])); d.push(f.subarray(6));
  assert.strictEqual(got.length, 1); assert.strictEqual(got[0][1].readBigUInt64LE(0), 2418000000n);
  // several frames in the same file (like inbox.bin: BALANCE + SIGN_REQ)
  const two = []; new Decoder((t) => two.push(t)).push(Buffer.concat([msgs.balance(1, 2), msgs.signReq('x', Buffer.alloc(100))]));
  assert.deepStrictEqual(two, [T.BALANCE, T.SIGN_REQ]);
}

// 2) ring written by the REAL ck_usb.c (test/t3.c: a ring that has wrapped around once, with noise)
{
  const entries = ring.parseRing(fs.readFileSync(path.join(__dirname, 'fixtures/ring-from-c.bin')));
  assert.strictEqual(entries.length, 256);
  const sig = Buffer.alloc(64); for (let i = 0; i < 64; i++) sig[i] = 0xA0 + i;
  const r = ring.findResult(entries, 'abc123'); assert(r && r.status === 0 && r.sig.equals(sig), 'signature from the C ring');
  assert.strictEqual(ring.findResult(entries, 'rej-2').status, 2);
  assert.strictEqual(ring.findResult(entries, 'rej-2').sig, null);
  assert.strictEqual(ring.findResult(entries, 'rej-1'), null);   // acked: no longer republished, the noise overwrote it
  assert.strictEqual(ring.findResult(entries, 'nope'), null);
  // corrupted group (one signature byte changed): rejected by the crc
  const bad = entries.map((e) => ({ ...e })); bad.filter((e) => /^CK[0-9a-f]{4}D3$/.test(e.tag) && e.tag.startsWith('CK' + ring.tokenOf('abc123'))).forEach((e) => (e.v1 = (e.v1 ^ 1) >>> 0));
  assert.strictEqual(ring.findResult(bad, 'abc123'), null);
  // boot report
  const rep = Buffer.alloc(512); rep.writeUInt32LE(0x32505452, 0x2c); rep.writeUInt32LE(0x08e00000, 0x150);
  assert.strictEqual(ring.ringAddress(rep), 0x08e00000); assert.throws(() => ring.ringAddress(Buffer.alloc(512)));
}

// 2b) SYNC frame (local time) and battery from the ring written by the REAL ck_usb_battery_tick (final state of the C test: 80%, charging, 3950 mV)
{
  const f = msgs.sync(Date.UTC(2026, 10, 30, 9, 0, 0), Date.UTC(2026, 10, 30, 9, 12, 5), true); const got = [];
  new Decoder((t, p) => got.push([t, parse(t, p)])).push(f);
  assert.strictEqual(got[0][0], T.SYNC); assert.deepStrictEqual(got[0][1], { start: localSecs(Date.UTC(2026, 10, 30, 9)), end: localSecs(Date.UTC(2026, 10, 30, 9, 12, 5)), closed: true });
  assert.strictEqual(got[0][1].end - got[0][1].start, 725, 'duration = 12m05s');
  assert.strictEqual(parse(T.SYNC, msgs.sync(5000, 1000).subarray(5, 14)).end, parse(T.SYNC, msgs.sync(5000, 1000).subarray(5, 14)).start, 'end never before the start');
  const entries = ring.parseRing(fs.readFileSync(path.join(__dirname, 'fixtures/ring-from-c.bin')));
  const b = ring.findBattery(entries); assert(b, 'battery in the C ring');
  assert.strictEqual(b.percent, 80); assert.strictEqual(b.charging, true); assert.strictEqual(b.level, 12); assert.strictEqual(b.mv, 3950); assert(b.beat > 0);
  assert.strictEqual(ring.findBattery(entries.filter((e) => e.tag !== 'CKBATT')), null, 'no CKBATT entries: null');
  const old = entries.filter((e) => e.tag === 'CKBATT'); assert(old.length >= 2); assert(ring.findBattery(old.slice(0, -1)).beat !== b.beat, 'takes the most recent one');
  assert.strictEqual(ring.findBattery([{ tag: 'CKBATT', v1: (0x4254 << 16 | 250) >>> 0, v2: 0 }]), null, 'absurd percentage discarded');
  assert.strictEqual(ring.findBattery([{ tag: 'CKBATT', v1: 80, v2: 0 }]), null, 'entry without the magic discarded');
}

// 3) full flow with a simulated iPod (disk inbox -> signature in the ring -> peek)
const { publicKey, privateKey } = crypto.generateKeyPairSync('ed25519');
const pk = publicKey.export({ format: 'der', type: 'spki' }).subarray(-32);
// fakeIpod plays the device: it decodes whatever the PC delivers and, for a SIGN_REQ, "signs" it and publishes the
// result in a ring buffer shaped like the one in ck_usb.c. Options: wrongKey (sign with another key), status (1/2 = rejected/cancelled),
// delayPolls (how many ring reads come back empty first, simulating the user taking their time on the device).
function fakeIpod({ wrongKey = false, status = 0, delayPolls = 2 } = {}) {
  const ipod = { delivered: [], syncs: [], polls: 0, ringBuf: null, ids: [], reqs: [] };
  const log = []; // the ring, as in ck_usb.c
  const emit = (id, st, sig) => {
    const tok = ring.tokenOf(id).toString(), E = (tag, v1, v2) => log.push({ tag, v1, v2 });
    if (st === 0) for (let i = 0; i < 8; i++) E(`CK${tok}D${i}`, sig.readUInt32LE(i * 8), sig.readUInt32LE(i * 8 + 4));
    E(`CK${tok}H${st}`, st === 0 ? crc16(sig) : 0, ring.PUB_MAGIC);
  };
  const buildRing = () => { const b = Buffer.alloc(ring.RING_BYTES); b.writeUInt32LE(ring.RING_MAGIC, 0); b.writeUInt32LE(log.length % 256, 4); b.writeUInt32LE(log.length, 8);
    log.slice(-256).forEach((e, k) => { const o = 16 + ((log.length - Math.min(256, log.length) + k) % 256) * 16; b.write(e.tag.padEnd(8, ' '), o, 'latin1'); b.writeUInt32LE(e.v1, o + 8); b.writeUInt32LE(e.v2, o + 12); }); return b; };
  ipod.link = {
    identify: async () => pk,
    release: async () => {},
    deliver: async (buf) => {
      const frames = []; new Decoder((t, p) => frames.push([t, p])).push(buf); ipod.delivered.push(frames.map((f) => f[0]).filter((t) => t !== T.SYNC));
      for (const [t, p] of frames) if (t === T.SYNC) ipod.syncs.push(parse(t, p));   // sync sessions received, kept apart from the rest
      for (const [t, p] of frames) if (t === T.SIGN_REQ) {
        const n = p[0], id = p.subarray(1, 1 + n).toString(), ml = p.readUInt16LE(1 + n), msg = p.subarray(3 + n, 3 + n + ml);
        const rq = parse(t, p); ipod.reqs.push(rq); if (!rq) continue;   // wrong payload length: the iPod drops it, like on_sign_req()
        log.push({ tag: 'XSHOW', v1: 1, v2: 2 });
        const k = wrongKey ? crypto.generateKeyPairSync('ed25519').privateKey : privateKey;
        emit(id, status, status === 0 ? crypto.sign(null, msg, k) : null); ipod.ids.push(id);
      }
    },
    readResult: async (id) => (++ipod.polls <= delayPolls ? null : ring.findResult(ring.parseRing(buildRing()), id)),
  };
  return ipod;
}
const feed = () => { const f = new EventEmitter(); f.start = () => {}; f.stop = () => {}; return f; };
const MSG = crypto.randomBytes(180);
const mkApi = (onSubmit) => ({ prepare: async () => ({ id: process.env.LONGID ? 'x'.repeat(64) : 'abc123', message: MSG, ataRent: 0 }), submit: async (id, sig) => { onSubmit && onSubmit(sig); return { status: 'confirmed', signature: 'SIG58' }; } });
const opt = { pollMs: 1, scanMs: 5, timeoutMs: 300, pushDelayMs: 5, retryMs: 20 };

(async () => {
  // happy path: balance + request in the same file, signature read from the ring, verified, RESULT delivered back
  { const ip = fakeIpod(), f = feed(); let submitted = null;
    const s = new Session(ip.link, f, mkApi((sig) => (submitted = sig)), opt); const states = [];
    s.on('state', (x) => states.push(x)); s.start(); await new Promise((r) => s.once('device', r));
    assert.strictEqual(s.address, b58(pk));
    f.emit('assets', { assets: [], sol: 0.25, usd: 36.5 });
    const sig = await s.withdraw({ to: 'X', amount: '0.1' });
    assert.strictEqual(sig, 'SIG58'); assert(crypto.verify(null, MSG, publicKey, submitted), 'valid signature');
    assert.deepStrictEqual(ip.delivered, [[T.BALANCE, T.SIGN_REQ], [T.BALANCE, T.RESULT]]);
    assert.deepStrictEqual(states, ['preparing', 'sending', 'waiting-device', 'submitting', 'confirmed']);
    assert(ip.polls > 2); }
  // rejected on the iPod: an error, and no second mount/eject round
  { const ip = fakeIpod({ status: 1 }); const s = new Session(ip.link, feed(), mkApi(), opt); s.start(); await new Promise((r) => s.once('device', r));
    await assert.rejects(s.withdraw({ to: 'X', amount: '1' }), /Rejected on the iPod/); assert.strictEqual(ip.delivered.length, 1); }
  // signature from a different key: thrown away before anything is broadcast
  { const ip = fakeIpod({ wrongKey: true }); let sent = false; const s = new Session(ip.link, feed(), mkApi(() => (sent = true)), opt); s.start(); await new Promise((r) => s.once('device', r));
    await assert.rejects(s.withdraw({ to: 'X', amount: '1' }), /invalid signature/); assert(!sent); }
  // the iPod never answers: timeout
  { const ip = fakeIpod({ delayPolls: 1e9 }); const s = new Session(ip.link, feed(), mkApi(), opt); s.start(); await new Promise((r) => s.once('device', r));
    await assert.rejects(s.withdraw({ to: 'X', amount: '1' }), /Timeout/); }
  // balance always kept in sync: push on the first balance, no push if the lamports are unchanged, push when they change, retry on failure
  { const ip = fakeIpod(), f = feed(); const s = new Session(ip.link, f, mkApi(), opt); s.start(); await new Promise((r) => s.once('device', r));
    f.emit('assets', { assets: [], sol: 0.25, usd: 36.5 }); await new Promise((r) => setTimeout(r, 40));
    assert.deepStrictEqual(ip.delivered, [[T.BALANCE]]);
    f.emit('assets', { assets: [], sol: 0.25, usd: 37.9 }); await new Promise((r) => setTimeout(r, 40));
    assert.strictEqual(ip.delivered.length, 1, 'only the price changed: no pointless eject');
    f.emit('assets', { assets: [], sol: 0.30, usd: 45 }); await new Promise((r) => setTimeout(r, 40));
    assert.strictEqual(ip.delivered.length, 2);
    let fail = 1; const orig = ip.link.deliver; ip.link.deliver = async (b) => { if (fail-- > 0) throw new Error('unplugged'); return orig(b); };
    f.emit('assets', { assets: [], sol: 0.31, usd: 46 }); await new Promise((r) => setTimeout(r, 120));
    assert.strictEqual(ip.delivered.length, 3, 'retries after the failure'); s.close(); }
  // iPod absent: the scan keeps retrying and reports, without crashing
  { let n = 0; const link = { identify: async () => (++n < 3 ? null : pk), deliver: async () => {}, readResult: async () => null, release: async () => {} };
    const s = new Session(link, feed(), mkApi(), opt); const notes = []; s.on('note', (x) => notes.push(x)); s.start(); await new Promise((r) => s.once('device', r)); assert(notes.some((x) => /Plug in/.test(x))); s.close(); }
  // --- wallet saved locally: visible without an iPod, history included; then the iPod shows up and receives the balance ---
  { const os = require('os'); const { Store } = require('../lib/store'); const { mergeTxs } = require('../lib/history');
    const file = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'ckst-')), 's.json');
    const st = new Store(file); st.set('pubkey', pk.toString('hex')); st.set('address', b58(pk)); st.set('balance', { sol: 1.5, usd: 200, at: 1 });
    st.set('txs', [{ sig: 'OLD', time: 5, dir: 'in', sol: 2 }]);
    let present = false; const ip = fakeIpod(); const link = { ...ip.link, identify: async () => (present ? pk : null), ready: async () => present };
    const f = feed(); let started = 0; f.start = () => started++;
    const s = new Session(link, f, mkApi(), { ...opt, store: new Store(file), history: async () => [{ sig: 'NEW', time: 9, dir: 'out', sol: -0.1 }], histMs: 1e9 });
    const ev = { dev: [], bal: [], txs: [], ipod: [] }; s.on('device', (a) => ev.dev.push(a)); s.on('balance', (b) => ev.bal.push(b)); s.on('txs', (t) => ev.txs.push(t)); s.on('ipod', (x) => ev.ipod.push(x));
    s.start();
    assert.deepStrictEqual(ev.dev, [b58(pk)], 'address right away, no iPod needed'); assert.strictEqual(ev.bal[0].sol, 1.5); assert(ev.bal[0].cached);
    assert.strictEqual(ev.txs[0][0].sig, 'OLD'); assert.deepStrictEqual(ev.ipod, [false]); assert.strictEqual(started, 1);
    await new Promise((r) => setTimeout(r, 40)); assert.deepStrictEqual(ip.delivered, [], 'no iPod, no push');
    f.emit('assets', { assets: [], sol: 1.6, usd: 210 }); await new Promise((r) => setTimeout(r, 30)); assert.deepStrictEqual(ip.delivered, []);
    assert.strictEqual(new Store(file).get('balance').sol, 1.6, 'balance saved');
    await assert.rejects(s.withdraw({ to: 'X', amount: '1' }), /Plug in the iPod/); assert.deepStrictEqual(ip.delivered, []);
    present = true; await new Promise((r) => setTimeout(r, 60));          // the iPod appears: it gets detected and receives the balance
    assert.deepStrictEqual(ip.delivered, [[T.BALANCE]]); assert.strictEqual(started, 1, 'same address: the feed is not restarted'); assert(ev.ipod.includes(true));
    assert.deepStrictEqual(mergeTxs([{ sig: 'A', time: 1, to: 'T' }], [{ sig: 'A', time: 2, sol: -1 }, { sig: 'B', time: 3 }]).map((t) => t.sig + (t.to || '')), ['B', 'AT']);
    await s.refreshTxs(); assert.deepStrictEqual(new Store(file).get('txs').map((t) => t.sig), ['NEW', 'OLD']); s.close();
    // with no iPod attached, signing doesn't even start (no transaction is prepared for nothing)
    let prepared = false; const s2 = new Session({ ...link, identify: async () => null, ready: async () => false }, feed(), { prepare: async () => { prepared = true; }, submit: async () => ({}) }, { ...opt, store: new Store(file) });
    s2.start(); await assert.rejects(s2.withdraw({ to: 'X', amount: '1' }), /Plug in the iPod/); assert(!prepared); s2.close(); }
  // --- DiskLink.deliver: unique 8.3 name + inbox.bin, old in*.bin files removed ---
  { const os = require('os'); const { DiskLink } = require('../lib/ipod'); const mp = fs.mkdtempSync(path.join(os.tmpdir(), 'ckmp-')); let ejected = 0;
    fs.mkdirSync(path.join(mp, 'Data', 'Checker'), { recursive: true }); fs.writeFileSync(path.join(mp, 'Data', 'Checker', 'in000001.bin'), 'old'); fs.writeFileSync(path.join(mp, 'Data', 'Checker', 'wallet.dat'), 'W');
    const mac = { findDisk: async () => ({ disk: 'd', part: 'p' }), mountPoint: async () => mp, sync: async () => {}, eject: async () => { ejected++; } };
    await new DiskLink(mac).deliver(Buffer.from('FRAMES')); const names = fs.readdirSync(path.join(mp, 'Data', 'Checker')).sort();
    assert(names.includes('inbox.bin') && names.includes('wallet.dat') && !names.includes('in000001.bin'), names.join());
    const u = names.filter((n) => /^in\d{6}\.bin$/.test(n)); assert.strictEqual(u.length, 1); assert.strictEqual(fs.readFileSync(path.join(mp, 'Data', 'Checker', u[0]), 'utf8'), 'FRAMES'); assert.strictEqual(ejected, 1); }
  // --- sync session: from the moment the iPod is recognised to the moment it's unplugged; the close reaches the iPod on the next connection ---
  { const os = require('os'); const { Store } = require('../lib/store'); const file = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'cksy-')), 's.json');
    const ip = fakeIpod(), f = feed(), wait = (ms) => new Promise((r) => setTimeout(r, ms)); let present = true;
    const link = { ...ip.link, identify: async () => (present ? pk : null), ready: async () => present };
    const s = new Session(link, f, mkApi(), { ...opt, store: new Store(file), syncSaveMs: 0 });
    s.start(); await new Promise((r) => s.once('device', r)); await wait(20);
    // 1) just recognised: the open session reaches the iPod even with no balance and nothing changed
    assert.strictEqual(ip.syncs.length, 1, 'sync session delivered on connection'); assert.strictEqual(ip.syncs[0].closed, false);
    const t0 = ip.syncs[0].start; assert(t0 > localSecs(Date.now()) - 5 && t0 <= localSecs(Date.now()));
    // 2) with a balance: the first balance carries the session along (still open, same start, no duplicate)
    f.emit('assets', { assets: [], sol: 0.25, usd: 36.5 }); await wait(30);
    assert.strictEqual(ip.syncs.length, 2); assert.strictEqual(ip.syncs[1].start, t0); assert(ip.syncs[1].end >= ip.syncs[0].end);
    // 3) only the price changes: no pointless eject (an open session doesn't need resending)
    f.emit('assets', { assets: [], sol: 0.25, usd: 99 }); await wait(30); assert.strictEqual(ip.delivered.length, 2);
    // 4) cable pulled: session closed (end = last moment we saw the iPod), but we can't write to it: nothing is delivered
    await wait(1100); s.syncTouch(); const lastSeen = Math.floor(s.cur.end / 1000); s.syncEnd();
    assert.strictEqual(s.cur, null); await wait(30); assert.strictEqual(ip.syncs.length, 2, 'cable out: no write');
    assert(new Store(file).get('syncs').slice(-1)[0].closed, 'close saved locally');
    // 5) plugged back in: a new session; the old (closed) one arrives with the correct end, the new one is open
    s.ipodSeen = false; await s._scan(); await wait(30);
    const last = ip.syncs.slice(-2); assert.strictEqual(last[0].start, t0); assert.strictEqual(last[0].closed, true); assert.strictEqual(last[0].end, localSecs(lastSeen * 1000));
    assert(last[1].start > t0 && last[1].closed === false); assert.strictEqual(s.syncs.filter((r) => !r.closed).length, 1);
    // 6) quitting the app with the iPod attached: the final close goes to the iPod with end = now
    const nBefore = ip.syncs.length; await wait(1100); await s.finish();
    const fin = ip.syncs.slice(nBefore); assert.strictEqual(fin.length, 1); assert.strictEqual(fin[0].start, last[1].start); assert.strictEqual(fin[0].closed, true); assert(fin[0].end >= fin[0].start + 1);
    // 7) app killed with a session left open in the file: on the next connection it's closed and delivered (without a balance)
    const file2 = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'cksy-')), 's.json'); const st2 = new Store(file2);
    st2.set('syncs', [{ start: 1700000000000, end: 1700000300000, closed: false, sent: true, acked: false }]);
    const ip2 = fakeIpod(); const s2 = new Session(ip2.link, feed(), mkApi(), { ...opt, store: new Store(file2) }); s2.start(); await new Promise((r) => s2.once('device', r)); await wait(30);
    const dead = ip2.syncs.find((x) => x.start === localSecs(1700000000000)); assert(dead && dead.closed && dead.end === localSecs(1700000300000), 'orphan session closed at its last known end'); s2.close(); }
  // --- battery: the app writes it to the ring and the desktop reads it; a value only counts as "live" while the beat keeps changing ---
  { const ip = fakeIpod(); let reads = [{ percent: 80, charging: false, mv: 3950, level: 12, beat: 7 }]; let i = 0;
    const link = { ...ip.link, readBattery: async () => { const r = reads[Math.min(i++, reads.length - 1)]; if (r instanceof Error) throw r; return r; } };
    const s = new Session(link, feed(), mkApi(), { ...opt, battFirstMs: 5, battMs: 10, battStaleMs: 60 }); const got = []; s.on('battery', (b) => got.push(b));
    s.start(); await new Promise((r) => s.once('device', r)); await new Promise((r) => setTimeout(r, 40));
    assert.deepStrictEqual(got[0], { percent: 80, charging: false, mv: 3950, stale: true }, 'first value: last known');
    assert.strictEqual(got.length, 1, 'same value: no repeated event');
    reads = [{ percent: 79, charging: true, mv: 3990, level: 12, beat: 8 }]; i = 0; await new Promise((r) => setTimeout(r, 30));
    assert.deepStrictEqual(got[got.length - 1], { percent: 79, charging: true, mv: 3990, stale: false }, 'beat changed: live');
    await new Promise((r) => setTimeout(r, 120)); assert.strictEqual(got[got.length - 1].stale, true, 'beat stuck: back to "last seen"');
    reads = [new Error('iPod not found')]; i = 0; await new Promise((r) => setTimeout(r, 30)); assert.strictEqual(got[got.length - 1], null, 'iPod unplugged: no value');
    reads = [null]; i = 0; await new Promise((r) => setTimeout(r, 20)); assert.strictEqual(got[got.length - 1], null);
    s.close(); }
  // safe eject: closes the session, delivers it to the iPod, no new scan (so it doesn't remount); reconnect reopens everything
  { const wait = (ms) => new Promise((r) => setTimeout(r, ms)); const ip = fakeIpod(); let scans = 0; const link = { ...ip.link, identify: async () => { scans++; return pk; } };
    const s = new Session(link, feed(), mkApi(), { ...opt, syncSaveMs: 0 }); const ev = []; ['ipod', 'battery', 'note'].forEach((k) => s.on(k, (d) => ev.push([k, d])));
    s.start(); await new Promise((r) => s.once('device', r)); await wait(30);
    const c = s.cur; await wait(1100); await s.eject();
    assert(c.closed && s.cur === null && s.ejected && !s.ipodSeen, 'session closed');
    const last = ip.syncs[ip.syncs.length - 1]; assert(last.closed && last.start === localSecs(c.start), 'close delivered to the iPod');
    assert(ev.some((e) => e[0] === 'ipod' && e[1] === false) && ev.some((e) => e[0] === 'battery' && e[1] === null));
    const n = scans; await wait(100); assert.strictEqual(scans, n, 'no scan after eject (it would remount the iPod)');
    await assert.rejects(s.eject(), /not connected/);
    s.reconnect(); await new Promise((r) => s.once('device', r)); await wait(30); assert(!s.ejected && s.ipodSeen && s.cur && !s.cur.closed, 'reconnect: new session');
    s.busy = true; await assert.rejects(s.eject(), /in progress/); s.busy = false;
    const bad = { ...ip.link, identify: async () => pk, deliver: async () => { throw new Error('boom'); } }; const s3 = new Session(bad, feed(), mkApi(), { ...opt, syncSaveMs: 0 });
    s3.start(); await new Promise((r) => s3.once('device', r)); await wait(30);
    await assert.rejects(s3.eject(), /Could not eject/); assert(s3.ipodSeen && !s3.ejected && s3.cur && !s3.cur.closed, 'eject failed: the session carries on'); s3.close(); s.close(); }
  // presence: every positive check moves the end forward, an unplug closes the session, coming back opens a new one
  { const { watchPresence } = require('../presence'); const ip = fakeIpod(); let present = true; const link = { ...ip.link, identify: async () => pk, ready: async () => present };
    const s = new Session(link, feed(), mkApi(), { ...opt, syncSaveMs: 0 }); s.start(); await new Promise((r) => s.once('device', r)); const ev = []; const stop = watchPresence(s, link, (ch, d) => ev.push([ch, d]), { ms: 5, misses: 2 });
    await new Promise((r) => setTimeout(r, 30)); const c1 = s.cur; assert(c1 && !c1.closed);
    present = false; await new Promise((r) => setTimeout(r, 40)); assert(c1.closed && s.cur === null, 'unplugged: session closed'); assert(ev.some((e) => e[0] === 'battery' && e[1] === null));
    present = true; await new Promise((r) => setTimeout(r, 60)); assert(s.cur && s.cur !== c1 && !s.cur.closed, 'plugged back in: new session'); stop(); s.close(); }

  // ---- fee in SIGN_REQ ----
  // A legacy message shaped like the real ones: [payer, to, system, compute budget], optional limit/price, then the transfer.
  const legacyMsg = ({ limit, price, dupLimit = false } = {}) => {
    const u32 = (n) => { const b = Buffer.alloc(5); b[0] = 2; b.writeUInt32LE(n, 1); return b; }, u64 = (n) => { const b = Buffer.alloc(9); b[0] = 3; b.writeBigUInt64LE(BigInt(n), 1); return b; };
    const ixs = []; const ix = (prog, accs, data) => Buffer.concat([Buffer.from([prog, accs.length]), Buffer.from(accs), Buffer.from([data.length]), data]);
    if (limit !== undefined) ixs.push(ix(3, [], u32(limit))); if (dupLimit) ixs.push(ix(3, [], u32(limit)));
    if (price !== undefined) ixs.push(ix(3, [], u64(price)));
    const tr = Buffer.alloc(12); tr.writeUInt32LE(2, 0); tr.writeBigUInt64LE(1000000n, 4); ixs.push(ix(2, [0, 1], tr));
    return Buffer.concat([Buffer.from([1, 0, 2, 4]), pk, crypto.randomBytes(32), Buffer.alloc(32), b58decode('ComputeBudget111111111111111111111111111111'), crypto.randomBytes(32), Buffer.from([ixs.length]), ...ixs]);
  };
  // the same bound the iPod computes in ck_tx.c
  assert.strictEqual(maxFeeLamports(legacyMsg()), 5000n);
  assert.strictEqual(maxFeeLamports(legacyMsg({ limit: 200000, price: 5000 })), 6000n);
  assert.strictEqual(maxFeeLamports(legacyMsg({ price: 1 })), 5002n, 'no limit instruction: 1,400,000 units, rounded up');
  assert.strictEqual(maxFeeLamports(legacyMsg({ limit: 1400000, price: 3571428 })), 5000n + 5000000n, 'priority fee at the cap (rounded up to 0.005 SOL)');
  assert.strictEqual(maxFeeLamports(legacyMsg({ limit: 1400000, price: 3571429 })), null, 'priority fee above 0.005 SOL');
  assert.strictEqual(maxFeeLamports(legacyMsg({ limit: 1400001 })), null, 'limit above the protocol maximum');
  assert.strictEqual(maxFeeLamports(legacyMsg({ limit: 100000, dupLimit: true })), null, 'duplicate compute budget instruction');
  assert.strictEqual(maxFeeLamports(crypto.randomBytes(180)), null); assert.strictEqual(maxFeeLamports(Buffer.from([0x80, 1, 0, 0])), null);
  // wire format: with and without the optional fee, and the iPod's strict two-lengths rule
  {
    const msg = legacyMsg(), plain = parse(T.SIGN_REQ, Buffer.from(msgs.signReq('abc', msg).subarray(5, -2)));
    assert.strictEqual(plain.fee, null); assert(plain.msg.equals(msg));
    const wf = msgs.signReq('abc', msg, 5000), pl = wf.subarray(5, -2), got = parse(T.SIGN_REQ, Buffer.from(pl));
    assert.strictEqual(pl.length, 3 + 3 + msg.length + 8); assert.strictEqual(got.fee, 5000n); assert.strictEqual(pl.readBigUInt64LE(pl.length - 8), 5000n);
    assert.strictEqual(msgs.signReq('abc', msg, 0).length, wf.length, 'a zero fee is still a fee');
    assert.strictEqual(parse(T.SIGN_REQ, Buffer.concat([Buffer.from(pl), Buffer.from([0])])), null, 'any other length is dropped');
    assert.throws(() => msgs.signReq('abc', msg, -1), RangeError); assert.throws(() => msgs.signReq('abc', msg, 1n << 64n), RangeError);
    assert.doesNotThrow(() => msgs.signReq('abc', Buffer.alloc(1387)), 'fits without the fee');
    assert.throws(() => msgs.signReq('abc', Buffer.alloc(1387), 1), /too large/, 'the 1400-byte payload limit includes the fee');
  }
  const runFee = async (msg, feeLamports, o = {}) => {
    const ip = fakeIpod(), s = new Session(ip.link, feed(), { prepare: async () => ({ id: 'abc123', message: msg, ataRent: 0, feeLamports }), submit: async () => ({ status: 'confirmed', signature: 'SIG58' }) }, { ...opt, ...o });
    const fees = []; s.on('fee', (x) => fees.push(x)); s.start(); await new Promise((r) => s.once('device', r));
    try { await s.withdraw({ to: 'X', amount: '0.001' }); } catch (e) { s.close(); return { ip, fees, s, err: e }; }
    s.close(); return { ip, fees, s };
  };
  // backend fee goes straight into the request, and the UI hears about it before the iPod does
  { const m = legacyMsg(), r = await runFee(m, '5000'); assert.strictEqual(r.ip.reqs[0].fee, 5000n); assert.deepStrictEqual(r.fees, [null, 5000]);
    assert.strictEqual(r.s.txs[0].fee, 5000, 'the local record keeps the fee for the detail view'); }
  // a lower fee than the bound is legitimate and passes through unchanged
  { const r = await runFee(legacyMsg({ limit: 200000, price: 5000 }), '5000'); assert.strictEqual(r.ip.reqs[0].fee, 5000n); }
  // backend could not read it: the desktop asks the RPC itself
  { let asked = 0; const r = await runFee(legacyMsg(), null, { fetchFee: async () => { asked++; return 5000n; } }); assert.strictEqual(asked, 1); assert.strictEqual(r.ip.reqs[0].fee, 5000n); }
  // nobody could read it: the request still goes out, without a fee (the iPod keeps "Waiting for desktop")
  { const r = await runFee(legacyMsg(), null, { fetchFee: async () => null }); assert.strictEqual(r.ip.reqs[0].fee, null); assert.deepStrictEqual(r.fees, [null, null]); assert.strictEqual(r.s.txs[0].fee, undefined); }
  { const r = await runFee(legacyMsg(), null, { fetchFee: async () => { throw new Error('rpc down'); } }); assert.strictEqual(r.ip.reqs[0].fee, null); }
  // a fee above what the message allows is never sent: the iPod would refuse the whole request
  { const r = await runFee(legacyMsg(), '5001'); assert(r.err && /does not match/.test(r.err.message)); assert.strictEqual(r.ip.reqs.length, 0); assert.deepStrictEqual(r.ip.delivered, []); }
  // a message we cannot bound (the iPod will refuse it itself) is sent without a fee, and the RPC is not even asked
  { let asked = 0; const r = await runFee(legacyMsg({ limit: 1400001 }), '5000', { fetchFee: async () => { asked++; return 5000n; } }); assert.strictEqual(r.ip.reqs[0].fee, null); assert.strictEqual(asked, 0); }
  // junk reported by the backend is ignored in favour of the fallback
  { const x = await resolveFee(legacyMsg(), 'abc', async () => 5000n); assert.strictEqual(x.fee, 5000n); assert.strictEqual(x.max, 5000n); }
  console.log('OK: framing, real C ring, ed25519 signature, rejection, wrong key, timeout, iPod absent, sync session (open/update/close/orphan), battery from the ring, fee in SIGN_REQ (wire format, bound, fallbacks)');
})().catch((e) => { console.error(e); process.exit(1); });
