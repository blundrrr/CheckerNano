'use strict';

const MAX_TRACKED_KEYS = 50000;

/**
 * Fixed-window, in-memory rate limiter. Suitable for a single process; place
 * a shared limiter (nginx limit_req, a CDN) in front when running several
 * instances.
 *
 * @param {object} opts
 * @param {number} opts.windowMs
 * @param {number} opts.max
 * @param {(req: any) => string} [opts.keyFn]
 */
function createRateLimiter({ windowMs, max, keyFn = (req) => req.ip }) {
  const entries = new Map();

  const sweep = setInterval(() => {
    const now = Date.now();
    for (const [key, entry] of entries) if (entry.resetAt <= now) entries.delete(key);
  }, Math.min(windowMs, 60000));
  sweep.unref();

  function consume(key) {
    const now = Date.now();
    let entry = entries.get(key);
    if (!entry || entry.resetAt <= now) {
      if (!entry && entries.size >= MAX_TRACKED_KEYS) entries.delete(entries.keys().next().value);
      entry = { count: 0, resetAt: now + windowMs };
      entries.set(key, entry);
    }
    entry.count += 1;
    return {
      allowed: entry.count <= max,
      remaining: Math.max(0, max - entry.count),
      retryAfterSec: Math.max(1, Math.ceil((entry.resetAt - now) / 1000)),
      resetAt: entry.resetAt
    };
  }

  function middleware(req, res, next) {
    const result = consume(keyFn(req) || 'unknown');
    res.set('RateLimit-Limit', String(max));
    res.set('RateLimit-Remaining', String(result.remaining));
    res.set('RateLimit-Reset', String(result.retryAfterSec));
    if (!result.allowed) {
      res.set('Retry-After', String(result.retryAfterSec));
      return res.status(429).json({ ok: false, error: 'rate_limited', message: 'Too many requests' });
    }
    next();
  }

  middleware.consume = consume;
  middleware.size = () => entries.size;
  middleware.stop = () => clearInterval(sweep);
  return middleware;
}

module.exports = { createRateLimiter };
