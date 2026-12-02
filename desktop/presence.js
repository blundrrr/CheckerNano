'use strict';
// Notices when the iPod is unplugged or plugged back in after it was first recognised. The Session can't tell on its own.
//  - every `ms` it calls link.ready() (diskutil + a SCSI peek), skipping the check while the session is busy with the iPod
//  - 2 failed checks in a row = unplugged (avoids flicker when diskutil is slow for a moment)
//  - every successful check pushes the end of the current sync session forward (session.syncTouch); an unplug closes it (session.syncEnd)
//  - on reconnect it restarts the scan: re-reads the address (it may be a different iPod) and sends the balance again
function watchPresence(session, link, send, { ms = 2500, misses = 2 } = {}) {
  let present = true, bad = 0, checking = false;
  const timer = setInterval(async () => {
    if (checking || session.stopped || session.busy || !session.ipodSeen && present && !session.ejected) return;
    checking = true;
    try {
      let ok = false; try { ok = await link.ready(); } catch {}
      if (session.busy) return;                                               // an operation started while we were checking
      if (ok) { bad = 0; session.syncTouch(); if (!present) { present = true; send('ipod', true); send('note', 'iPod connected'); session.ipodSeen = false; session.ejected = false; session._scan(); } }
      else if (present && ++bad >= misses) { present = false; bad = 0; session.syncEnd(); send('ipod', false); send('battery', null); send('note', 'iPod disconnected'); }
    } finally { checking = false; }
  }, ms);
  return () => clearInterval(timer);
}
module.exports = { watchPresence };
