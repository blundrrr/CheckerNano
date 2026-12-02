# Checker Backend

Node.js service behind [Checker Desktop](../desktop). It feeds balances to the desktop app, prepares unsigned Solana transfers, verifies the signature produced by the iPod, broadcasts the transaction and reports the confirmation.

> [!IMPORTANT]
> **The backend never holds a private key.** It receives public addresses, transaction details and signatures. A compromised backend can still observe wallet activity, return misleading data or prepare a malicious transaction, so always verify the recipient, amount and fee on the device before approving. See the [security model](../README.md#security-model-and-known-limitations).

This is a beta service. It is meant for the experiments described in the main README, not for custody of real funds.

## Contents

- [Architecture](#architecture)
- [Requirements](#requirements)
- [Quick start](#quick-start)
- [Configuration](#configuration)
- [API reference](#api-reference)
- [Security and abuse protection](#security-and-abuse-protection)
- [Deployment](#deployment)
- [Helius webhook](#helius-webhook)
- [Devnet](#devnet)
- [Testing](#testing)
- [Project layout](#project-layout)

## Architecture

```mermaid
flowchart LR
    D[Checker Desktop] -- "WSS /checker/ws" --> W[ws service]
    D -- "POST /checker/withdraw/*" --> R[withdraw route]
    W --> U[updater]
    U --> H[Helius RPC and DAS]
    R --> S[withdraw service]
    S --> H
    HW[Helius webhook] -- "POST /checker/webhook/helius" --> U
    U --> DB[(PostgreSQL)]
    W --> DB
```

1. The desktop opens a WebSocket and subscribes to the wallet address. The backend registers the address, loads balances and prices, and pushes updates.
2. For a transfer, the desktop calls `withdraw/prepare`. The backend builds the message, checks the balance and reads the network fee for those exact bytes.
3. The device signs the message. The desktop sends only the signature to `withdraw/:id/signature`.
4. The backend verifies the signature against the wallet's public key, broadcasts the transaction, waits for confirmation and answers.

## Requirements

- Node.js 20 or newer (22 recommended)
- PostgreSQL 14 or newer
- A [Helius](https://www.helius.dev) API key (RPC and the DAS `getAssetsByOwner` method)
- Optional: a public HTTPS URL for the Helius webhook

## Quick start

```bash
cd backend
npm ci

# 1. Create the database and user (edit the password in sql/setup.sql first).
sudo -u postgres psql -f sql/setup.sql

# 2. Configure the service.
cp .env.example .env
$EDITOR .env

# 3. Apply the schema.
npm run db:migrate

# 4. Start.
npm start
```

Check that it is running:

```bash
curl http://127.0.0.1:5200/checker/health
# {"ok":true,"ts":1700000000000}

curl http://127.0.0.1:5200/checker/health/ready
# {"ok":true,"ts":...}   (503 when the database is unreachable)
```

The process exits at startup with a list of the missing variables if the required configuration is absent.

## Configuration

All settings are read from environment variables (a `.env` file is loaded automatically). Copy [`.env.example`](.env.example) and replace every `YOUR_*` placeholder with your own value. Never commit `.env`.

| Variable | Default | Description |
| --- | --- | --- |
| `NODE_ENV` | `development` | Set to `production` to enable HSTS. |
| `PORT` | `5200` | Listening port. |
| `BASE_PATH` | `/checker` | URL prefix for every route. The desktop client expects `/checker`. |
| `LOG_LEVEL` | `info` | `debug`, `info`, `warn` or `error`. API keys are redacted from logs. |
| `TRUST_PROXY` | `loopback` | Reverse proxies in front of the app. See [Trust proxy](#trust-proxy). |
| `CORS_ORIGINS` | empty | Comma-separated browser origins. Leave empty for the desktop client. |
| `PGHOST`, `PGPORT` | `127.0.0.1`, `5432` | PostgreSQL connection. |
| `PGDATABASE`, `PGUSER`, `PGPASSWORD` | required | PostgreSQL credentials. |
| `HELIUS_API_KEY` | required | Helius API key. |
| `SOLANA_RPC_URL` | Helius mainnet | Optional RPC override. Must support the DAS API. |
| `HELIUS_WEBHOOK_ID` | empty | ID of your enhanced webhook. |
| `HELIUS_AUTH_HEADER` | empty | Shared secret (16+ characters) Helius sends in the `Authorization` header. |
| `PUBLIC_URL` | empty | Public HTTPS origin used when registering the webhook. |
| `WEBHOOK_MAX_ADDRESSES` | `10000` | Stop adding wallets to the webhook beyond this count. |
| `WITHDRAW_ENABLED` | `true` | Set to `false` to refuse new transfers. |
| `POLL_ENABLED` | `false` | Polling fallback when the webhook is unavailable. |
| `POLL_SOL_MS`, `POLL_FULL_MS` | `5000`, `20000` | Polling intervals. |
| `RATE_LIMIT_GLOBAL_PER_MIN` | `120` | Requests per IP per minute across the API. |
| `RATE_LIMIT_WITHDRAW_PER_MIN` | `20` | Requests per IP per minute on `/withdraw`. |
| `RATE_LIMIT_SUBSCRIBE_PER_MIN` | `20` | New WebSocket subscriptions per IP per minute. |
| `WS_MAX_CONNECTIONS_PER_IP` | `10` | Concurrent WebSocket connections per IP. |
| `WS_MAX_MESSAGES_PER_10S` | `20` | Messages per socket per 10 seconds before it is closed. |

If `HELIUS_WEBHOOK_ID`, `HELIUS_AUTH_HEADER` and `PUBLIC_URL` are not all set, the webhook is disabled and the server logs a warning. Enable `POLL_ENABLED` to keep balances fresh in that case.

## API reference

All paths are relative to `BASE_PATH` (default `/checker`). Request and response bodies are JSON. Every response carries `Cache-Control: no-store`.

### `GET /health`

Liveness check. Returns `{ "ok": true, "ts": <ms> }`.

### `GET /health/ready`

Readiness check. Returns `200` when PostgreSQL answers and `503` otherwise.

### `POST /withdraw/prepare`

Builds the unsigned transfer message.

```json
{ "address": "<sender>", "to": "<recipient>", "amount": "1.5", "mint": "<optional SPL mint>" }
```

Success:

```json
{
  "ok": true,
  "id": "<32 hex chars>",
  "message": "<base64 message to sign>",
  "ataRentLamports": 0,
  "feeLamports": "5000",
  "ttl": 50
}
```

`feeLamports` is the network fee read on-chain for these exact bytes, or `null` when the node could not answer. The request expires after `ttl` seconds. A new `prepare` for the same wallet cancels the previous pending one.

Errors use `{ "ok": false, "error": "<code>", "message": "..." }`:

| HTTP | `error` | Meaning |
| --- | --- | --- |
| 400 | `bad_address`, `bad_mint`, `bad_amount`, `same_address` | Invalid input. |
| 403 | `unknown_device` | The wallet never subscribed through the WebSocket. |
| 422 | `insufficient_balance`, `insufficient_fee`, `rent`, `amount_too_low` | The transfer cannot be built. |
| 429 | `rate_limited` | Too many requests. See `Retry-After`. |
| 503 | `disabled`, `rpc` | Transfers disabled or the network is busy. |

### `POST /withdraw/:id/signature`

```json
{ "signature": "<base64, 64 bytes>" }
```

Verifies the Ed25519 signature against the sender's public key and the exact message, broadcasts the transaction and waits up to about 75 seconds for confirmation.

```json
{ "ok": true, "status": "confirmed", "signature": "<base58>", "error": null }
```

`status` is `confirmed`, `failed`, or `unknown` (sent but not yet confirmed: check the explorer before retrying). Submitting twice never broadcasts twice. A wrong signature returns `400 bad_signature`.

### `GET /withdraw/:id`

Returns the same shape as above for a known request, or `404`. Useful when a client loses its connection while waiting.

### `WS /ws`

Open a WebSocket on `<BASE_PATH>/ws`, then send:

```json
{ "type": "subscribe", "address": "<wallet>", "deviceId": "checker-desktop" }
```

Server messages:

| `type` | Payload |
| --- | --- |
| `loading` | No cached data yet. |
| `assets` | `assets: [{ mint, symbol, name, amount, priceUsd, valueUsd, decimals, imageUrl }]`, at most 31 entries, SOL always included. |
| `tx` | A new transaction for the wallet, delivered by the webhook. |
| `error` | `message` describing the problem. |

### `POST /webhook/helius`

Called by Helius only. Requires the `Authorization` header to equal `HELIUS_AUTH_HEADER` (compared in constant time) and answers `401` otherwise. Not subject to the per-IP limiter.

## Security and abuse protection

- **Rate limiting.** In-memory fixed-window limits per client IP: a global limit, a stricter one on `/withdraw`, a limit on new WebSocket subscriptions, a cap on concurrent WebSocket connections per IP and a per-socket message limit. Limited responses are `429` with `Retry-After` and `RateLimit-*` headers. Counters live in process memory; when running several instances, add a shared limit at the proxy (for example nginx `limit_req`).
- **Trust proxy.** Client IPs are resolved with Express's trust-proxy rules, and the same rules are applied to WebSocket upgrades. See below.
- **Input validation.** Addresses, request IDs and amounts are validated strictly. JSON bodies are capped at 16 KB (5 MB only on the authenticated webhook).
- **Signature verification.** A transfer is broadcast only if the Ed25519 signature verifies against the sender's key and the exact prepared message. Requests are single-use, expire after 50 seconds and are retained for 15 minutes.
- **Webhook authentication.** Constant-time secret comparison, performed before the body is parsed.
- **Headers.** `X-Content-Type-Options`, `X-Frame-Options`, `Referrer-Policy`, a restrictive `Content-Security-Policy`, `Cache-Control: no-store`, and HSTS in production. `X-Powered-By` is disabled.
- **Secrets.** Only read from the environment. API keys are redacted from log output.
- **Graceful shutdown.** `SIGTERM` and `SIGINT` close the HTTP server, WebSockets and the database pool.

### Trust proxy

`TRUST_PROXY` tells the app how many proxies sit in front of it so it reads the real client IP from `X-Forwarded-For`.

| Setup | Value |
| --- | --- |
| nginx or Caddy on the same host | `loopback` (default) |
| One proxy or load balancer in front | `1` |
| Cloudflare then nginx | `2`, or the list of trusted CIDRs |
| App directly exposed, no proxy | `false` |

Do not set `TRUST_PROXY=true`: every `X-Forwarded-For` hop would be trusted, any client could present a different IP on each request and bypass every rate limit. The server logs a warning if you do.

## Deployment

This is a reference setup, not a certified hardening guide.

### nginx

When nginx is the first proxy, set `X-Forwarded-For` to `$remote_addr` rather than appending, so a client cannot inject its own value.

```nginx
map $http_upgrade $connection_upgrade { default upgrade; '' close; }

server {
    listen 443 ssl http2;
    server_name your-backend.example.com;
    # ssl_certificate / ssl_certificate_key ...

    location /checker/ {
        proxy_pass http://127.0.0.1:5200;
        proxy_http_version 1.1;
        proxy_set_header Upgrade $http_upgrade;
        proxy_set_header Connection $connection_upgrade;
        proxy_set_header Host $host;
        proxy_set_header X-Forwarded-For $remote_addr;
        proxy_set_header X-Forwarded-Proto $scheme;
        proxy_read_timeout 90s;
        client_max_body_size 6m;
    }
}
```

### systemd

```ini
[Unit]
Description=Checker backend
After=network.target postgresql.service

[Service]
WorkingDirectory=/opt/checker/backend
EnvironmentFile=/opt/checker/backend/.env
ExecStart=/usr/bin/node src/server.js
Restart=on-failure
User=checker
NoNewPrivileges=true
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true

[Install]
WantedBy=multi-user.target
```

Also recommended: a firewall that exposes only 443, a PostgreSQL user limited to this database, restricted permissions on `.env` (`chmod 600`), log rotation and monitoring of `/checker/health/ready`.

## Helius webhook

The webhook delivers wallet activity in real time.

1. In the Helius dashboard create an **enhanced** webhook and note its ID.
2. Set `HELIUS_WEBHOOK_ID`, a long random `HELIUS_AUTH_HEADER` (for example `openssl rand -hex 32`) and `PUBLIC_URL`.
3. Start the backend behind HTTPS. Each wallet that subscribes is added to the webhook's address list, up to `WEBHOOK_MAX_ADDRESSES`.

Without a webhook, enable `POLL_ENABLED=true`.

## Devnet

The backend targets Solana mainnet through Helius. Setting `SOLANA_RPC_URL` changes the RPC endpoint, but token prices, the webhook and the desktop's history RPC are separate and mainnet-specific. Moving the whole stack to devnet requires adapting each of them and testing the full prepare, sign and broadcast flow with a fresh wallet. See the main README before attempting it.

## Testing

```bash
npm test
```

The unit tests cover the rate limiter, client IP resolution with and without trusted proxies, input validation, log redaction, amount parsing, base58, message construction, signature verification, payload trimming, transaction parsing and fee handling. They need no database or network. The HTTP and WebSocket layers should be verified against a running instance with the checks in [Quick start](#quick-start).

## Project layout

```text
backend/
├── package.json
├── .env.example
├── sql/
│   ├── setup.sql          # Database and user (run once as superuser)
│   └── schema.sql         # Tables and indexes (npm run db:migrate)
├── test/
│   └── core.test.js
└── src/
    ├── server.js          # Startup, WebSocket attach, graceful shutdown
    ├── app.js             # Express app, middleware order, error handling
    ├── config.js          # Environment parsing and validation
    ├── db/                # pool, init, migrate, devices, transactions
    ├── middleware/        # rateLimit, limiters, security headers
    ├── routes/            # health, withdraw, webhook
    ├── services/
    │   ├── withdraw.js    # Prepare, verify, broadcast, confirm
    │   ├── solana.js      # base58, messages, ATA, signature verification
    │   ├── helius.js      # Balances, prices, webhook registration
    │   ├── updater.js     # Refresh and push pipeline, webhook handling
    │   ├── ws.js, hub.js  # WebSocket feed and subscriber registry
    │   ├── poller.js      # Optional polling fallback
    │   ├── rpc.js, fee.js, price.js, slim.js, txParser.js
    └── utils/             # logger, validate, clientIp
```
