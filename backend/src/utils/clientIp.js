'use strict';

/**
 * Resolves the client IP for a raw HTTP request (used for WebSocket upgrades,
 * where Express does not populate req.ip). Honors the same trust-proxy policy
 * configured on the Express app.
 *
 * @param {import('http').IncomingMessage} req
 * @param {((addr: string, hop: number) => boolean) | undefined} trustFn
 */
function clientIp(req, trustFn) {
  const remote = req.socket.remoteAddress || '';
  if (typeof trustFn !== 'function') return remote;

  const forwarded = String(req.headers['x-forwarded-for'] || '')
    .split(',')
    .map((s) => s.trim())
    .filter(Boolean)
    .reverse();
  const hops = [remote, ...forwarded];

  for (let i = 0; i < hops.length - 1; i++) {
    if (!trustFn(hops[i], i)) return hops[i];
  }
  return hops[hops.length - 1];
}

module.exports = { clientIp };
