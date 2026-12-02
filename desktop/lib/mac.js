'use strict';
// macOS backend: diskutil + ipod_sg_raw (from NanoApps, MIT). Same commands as tools/macos_transport.py.
// Everything platform specific lives in this file; DiskLink (lib/ipod.js) only needs the small interface
// below, so a Linux or Windows backend would be a drop-in replacement.
const { execFile, spawn } = require('child_process');
const fs = require('fs'), os = require('os'), path = require('path');
const { REPORT } = require('./ring');

const run = (cmd, args, opts = {}) => new Promise((resolve, reject) => {
  execFile(cmd, args, { maxBuffer: 16 << 20, ...opts }, (err, stdout, stderr) => {
    if (err) { err.stdout = String(stdout); err.stderr = String(stderr); reject(err); } else resolve({ stdout, stderr });
  });
});
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
// diskutil -plist -> object, via plutil (present on every Mac, so no plist dependency)
function plistToObj(xml) {
  return new Promise((resolve, reject) => {
    const p = spawn('plutil', ['-convert', 'json', '-o', '-', '-']); let out = '';
    p.stdout.on('data', (d) => (out += d)); p.on('error', reject);
    p.on('close', (c) => { try { c ? reject(new Error('plutil failed')) : resolve(JSON.parse(out)); } catch (e) { reject(e); } });
    p.stdin.end(xml);
  });
}
const diskutil = async (...a) => plistToObj((await run('diskutil', [a[0], '-plist', ...a.slice(1)])).stdout);

class Mac {
  // sgRaw: path to the ipod_sg_raw binary (see ensureSgRaw)
  constructor(sgRaw) { this.sgRaw = sgRaw; }

  // The iPod as a disk: { disk:'/dev/diskN', part:'/dev/diskNsM', uuid }, or null (unplugged or ejected).
  // We're strict on purpose: external physical disk, "iPod" in the media name, exactly one FAT/HFS partition.
  // Better to miss an odd device than to ever write to someone's USB stick.
  async findDisk() {
    const list = await diskutil('list', 'external', 'physical');
    for (const d of list.AllDisksAndPartitions || []) {
      const info = await diskutil('info', d.DeviceIdentifier);
      if (!String(info.MediaName || '').toLowerCase().includes('ipod')) continue;
      const parts = [];
      for (const p of d.Partitions || []) {
        const pi = await diskutil('info', p.DeviceIdentifier);
        if (pi.FilesystemType === 'msdos' || pi.FilesystemType === 'hfs') parts.push(pi);
      }
      if (parts.length !== 1) continue;
      return { disk: '/dev/' + d.DeviceIdentifier, part: '/dev/' + parts[0].DeviceIdentifier, uuid: parts[0].VolumeUUID || null };
    }
    return null;
  }

  // Cable plugged in but disk ejected? A read-only peek with DEV=auto answers that without remounting anything.
  async present() { try { await this.peekBlock(REPORT); return true; } catch { return false; } }

  // START STOP UNIT "load" (same as `sg_start --loej`): the iPod shows "Connected" again and the Mac mounts the disk.
  async load() {
    await run(this.sgRaw, ['auto', '1b', '00', '00', '00', '03', '00']);
    for (let i = 0; i < 80; i++) { const d = await this.findDisk(); if (d) return d; await sleep(500); }
    throw new Error('the iPod did not show up as a disk');
  }

  async mountPoint(dev) {
    let info = await diskutil('info', dev.part);
    // Guard against the disk being swapped between findDisk() and now: the volume UUID must still match.
    if (dev.uuid && info.VolumeUUID !== dev.uuid) throw new Error('iPod volume identity changed');
    if (!info.MountPoint) { await run('diskutil', ['mount', dev.part]); info = await diskutil('info', dev.part); }
    if (!info.MountPoint) throw new Error('could not mount the iPod');
    return info.MountPoint;
  }

  async sync() { await run('sync', []); }

  // Plain eject, never forced. Finder sometimes still holds the volume for a moment, so we retry a few times.
  async eject(dev) {
    for (let a = 0; a < 6; a++) {
      try { await run('diskutil', ['eject', dev.disk]); return; }
      catch (e) { if (a === 5 || !/could not be unmounted|busy/i.test(e.stdout + e.stderr)) throw e; await sleep(1000); }
    }
  }

  // Reads one 512-byte block of the iPod's DRAM (vendor command C6/98 sub 2). Works even while the iPod is ejected,
  // which is the whole point: it's how the signature comes back without the iPod ever showing "Connected".
  async peekBlock(base) {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ckpeek-')), out = path.join(dir, 'b');
    try {
      const ab = Buffer.alloc(4); ab.writeUInt32BE(base >>> 0);
      await run(this.sgRaw, ['-r', '512', '-o', out, 'auto', 'c6', '98', '02', ...ab.toString('hex').match(/../g)], { timeout: 15000 });
      const b = fs.readFileSync(out); if (b.length !== 512) throw new Error('short SCSI read'); return b;
    } finally { fs.rmSync(dir, { recursive: true, force: true }); }
  }
  // Arbitrary-length peek built on top of block reads (the command only reads aligned 512-byte blocks).
  async peek(addr, size) {
    const out = Buffer.alloc(size); let got = 0;
    while (got < size) {
      const a = addr + got, base = a & ~511, blk = await this.peekBlock(base);
      const n = Math.min(size - got, 512 - (a - base)); blk.copy(out, got, a - base, a - base + n); got += n;
    }
    return out;
  }
}

// Builds ipod_sg_raw from the bundled source (needs the Xcode Command Line Tools), or uses the binary pointed to by
// CHECKER_SG_RAW. The compiled binary is cached in the app's data dir and rebuilt only when the source is newer.
async function ensureSgRaw(outDir, srcDir = path.join(__dirname, '..', 'native')) {
  if (process.env.CHECKER_SG_RAW && fs.existsSync(process.env.CHECKER_SG_RAW)) return process.env.CHECKER_SG_RAW;
  const bin = path.join(outDir, 'ipod_sg_raw'), src = path.join(srcDir, 'ipod_sg_raw.c');
  if (fs.existsSync(bin) && fs.statSync(bin).mtimeMs >= fs.statSync(src).mtimeMs) return bin;
  fs.mkdirSync(outDir, { recursive: true });
  try { await run('xcrun', ['clang', '-O2', '-Wno-deprecated-declarations', '-framework', 'IOKit', '-framework', 'CoreFoundation', '-o', bin, src]); }
  catch { throw new Error('cannot build ipod_sg_raw: run "xcode-select --install" once'); }
  return bin;
}

module.exports = { Mac, ensureSgRaw, sleep };
