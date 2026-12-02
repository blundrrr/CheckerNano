'use strict';

require('dotenv').config();

const missing = [];

function required(name) {
  const value = (process.env[name] || '').trim();
  if (!value) missing.push(name);
  return value;
}

function str(name, fallback = '') {
  const value = process.env[name];
  return value === undefined || value.trim() === '' ? fallback : value.trim();
}

function int(name, fallback, { min = 0, max = Number.MAX_SAFE_INTEGER } = {}) {
  const raw = process.env[name];
  if (raw === undefined || raw.trim() === '') return fallback;
  const n = Number.parseInt(raw, 10);
  if (!Number.isInteger(n) || n < min || n > max) {
    throw new Error(`${name} must be an integer between ${min} and ${max}`);
  }
  return n;
}

function bool(name, fallback) {
  const raw = process.env[name];
  if (raw === undefined || raw.trim() === '') return fallback;
  return raw.trim().toLowerCase() === 'true';
}

function parseTrustProxy(raw) {
  if (raw === 'false' || raw === '') return false;
  if (/^\d+$/.test(raw)) return Number(raw);
  return raw.includes(',') ? raw.split(',').map((s) => s.trim()).filter(Boolean) : raw;
}

function normalizeBasePath(raw) {
  const trimmed = raw.replace(/\/+$/, '');
  return trimmed === '' || trimmed.startsWith('/') ? trimmed : `/${trimmed}`;
}

const heliusApiKey = required('HELIUS_API_KEY');
required('PGDATABASE');
required('PGUSER');
required('PGPASSWORD');

if (missing.length) {
  throw new Error(`Missing required environment variables: ${missing.join(', ')}. See .env.example.`);
}

const nodeEnv = str('NODE_ENV', 'development');
const trustProxyRaw = str('TRUST_PROXY', 'loopback');
const webhook = {
  id: str('HELIUS_WEBHOOK_ID'),
  authHeader: str('HELIUS_AUTH_HEADER'),
  publicUrl: str('PUBLIC_URL').replace(/\/+$/, ''),
  maxAddresses: int('WEBHOOK_MAX_ADDRESSES', 10000, { min: 1 })
};
webhook.enabled = Boolean(webhook.id && webhook.authHeader && webhook.publicUrl);

if (webhook.authHeader && webhook.authHeader.length < 16) {
  throw new Error('HELIUS_AUTH_HEADER must be at least 16 characters long');
}

module.exports = Object.freeze({
  nodeEnv,
  isProduction: nodeEnv === 'production',
  port: int('PORT', 5200, { min: 1, max: 65535 }),
  basePath: normalizeBasePath(str('BASE_PATH', '/checker')),
  logLevel: str('LOG_LEVEL', 'info'),
  trustProxy: parseTrustProxy(trustProxyRaw),
  trustProxyRaw,
  corsOrigins: str('CORS_ORIGINS').split(',').map((s) => s.trim()).filter(Boolean),
  helius: {
    apiKey: heliusApiKey,
    rpcUrl: str('SOLANA_RPC_URL', `https://mainnet.helius-rpc.com/?api-key=${heliusApiKey}`)
  },
  webhook: Object.freeze(webhook),
  features: {
    withdraw: bool('WITHDRAW_ENABLED', true),
    poll: bool('POLL_ENABLED', false)
  },
  poll: {
    solMs: int('POLL_SOL_MS', 5000, { min: 1000 }),
    fullMs: int('POLL_FULL_MS', 20000, { min: 5000 })
  },
  limits: {
    globalPerMin: int('RATE_LIMIT_GLOBAL_PER_MIN', 120, { min: 1 }),
    withdrawPerMin: int('RATE_LIMIT_WITHDRAW_PER_MIN', 20, { min: 1 }),
    subscribePerMin: int('RATE_LIMIT_SUBSCRIBE_PER_MIN', 20, { min: 1 }),
    wsConnectionsPerIp: int('WS_MAX_CONNECTIONS_PER_IP', 10, { min: 1 }),
    wsMessagesPer10s: int('WS_MAX_MESSAGES_PER_10S', 20, { min: 1 })
  }
});
