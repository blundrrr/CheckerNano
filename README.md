# Checker Nano 7

**An experimental, open-source Solana hardware signer for the Apple iPod nano (7th generation).**

![Release](https://img.shields.io/badge/release-Lite%20Beta%20v0.1.0-lightgrey) ![Status](https://img.shields.io/badge/status-experimental-orange) ![Platform](https://img.shields.io/badge/platform-iPod%20nano%207G-black) ![Security](https://img.shields.io/badge/security-not%20audited-red)

[Overview](#overview) · [Getting started](#getting-started) · [Build and self-host](#recommended-review-the-source-build-locally-and-self-host) · [Self-hosting](#self-hosting-the-backend) · [Security](#security-model-and-known-limitations) · [Technical security details](SECURITY.md) · [The story](#the-story-behind-checker-nano-7) · [Contributing](#contributing) · [The challenge](CHALLENGE.md)

<p align="center">
  <a href="https://cchecker.xyz/checkernano/videos/workflow"><strong>Watch Workflow Video</strong></a>
  &nbsp;·&nbsp;
  <a href="https://cchecker.xyz/checkernano/videos/demonstration"><strong>Watch Demonstration Video</strong></a>
</p>

> [!CAUTION]
> **Checker Nano 7 Lite Beta v0.1.0 is a test-only release for experimenting with local transaction signing on the Solana blockchain.** It is a research prototype, not a production hardware wallet. It has not been independently security-audited and does not provide a verified hardware security boundary. Do not use it to store savings or as a long-term custody solution, and never deposit funds you cannot afford to lose. Generate a fresh test-only wallet and preferably use Solana devnet after configuring the entire stack for it. The current hosted backend targets mainnet; any mainnet experiments must use only negligible amounts you are fully prepared to lose. You are responsible for your keys, backups, device, transactions and decision to use this software. Read the [security limitations](#security-model-and-known-limitations) and [SECURITY.md](SECURITY.md) before installing or using it.

<p align="center">
  <img src="screenshots/checker-nano.webp" alt="Checker Nano 7" width="800">
</p>

## Overview

Checker Nano 7 brings a native Solana signing application to an iPod nano originally released in 2012. It explores how far a small, lightweight device designed for music can be pushed using modern homebrew development, a compact LVGL interface and a desktop companion.

The first public release, **Lite Beta v0.1.0**, is a deliberately small, functional proof of concept intended exclusively for testing transaction signing on the Solana blockchain. Wallet creation, receiving test amounts of SOL, reviewing and signing transfers locally, and synchronizing with a computer are included to demonstrate the complete signing workflow. This release is not intended for the ongoing custody of funds.

The longer-term ambition is to explore how far the security, reliability and usability of this hardware can be improved through open-source development. Future releases may become substantially more robust, but Checker Nano 7 will remain an experimental homebrew project rather than a replacement for a purpose-built hardware wallet.

The project consists of three inspectable components: the native iPod application, the Electron desktop companion and the Node.js backend. The backend can be self-hosted, and the source can be rebuilt and adapted independently under the applicable licenses.

### What works in the current prototype

- Native homebrew application built in C with LVGL, based on the design and functionality of the original Checker project.
- Local generation of a new 12-word BIP39 recovery phrase with on-device backup verification.
- Solana Ed25519 key derivation and local transaction signing.
- PIN-protected encrypted wallet storage and persistent, escalating lockouts after incorrect PIN attempts.
- SOL receiving address and QR code, balance synchronization, and a cached last-known balance on the iPod.
- Desktop transaction history, transaction preparation and confirmation feedback.
- On-device transaction review, including recipient, amount and network fee, with local approval or rejection and PIN confirmation before signing.
- USB communication through the NanoApps disk and trace mechanisms, with automated mount/eject handling on macOS.
- Hosted or self-hosted backend, with an independently rebuildable desktop client.

The Lite release focuses on native SOL transfers. Although the code includes some SPL-token transaction parsing and backend capabilities, full token management, swaps and arbitrary program interactions are not supported user-facing features of this release.

<p align="center">
  <img src="screenshots/multi-screen.webp" alt="Checker Nano 7 — application screens" width="800">
</p>

## How it works

<p align="center">
  <img src="screenshots/how-it-works.webp" alt="Checker Nano 7 architecture: iPod nano, Checker Desktop, Checker Backend and Solana RPC, from left to right. Signatures and broadcast requests flow right; unsigned transactions and blockchain updates flow left." width="1000">
</p>

### 1. The iPod

<p align="center">
  <img src="screenshots/ipod.webp" alt="Checker Nano 7 — iPod application" width="800">
</p>

The iPod is responsible for wallet creation, encrypted local storage, displaying transaction details, requesting user approval and signing. The normal application flow does not send the recovery phrase, PIN or private key to the desktop or backend.

A damaged or unreadable wallet file is not overwritten; the application reports the error instead.

Every transaction is parsed on the device before it is shown. The app accepts one transfer (a System Program transfer, or an SPL Token / Token-2022 transfer), Associated Token Account creation funded by the wallet, and at most one Compute Budget limit and one price instruction. The resulting priority fee is capped at 0.005 SOL. Anything else is refused, as is a desktop-reported fee above the maximum the message allows.

The device has no direct blockchain network connection in this implementation. Signing occurs locally, but the iPod is attached to a USB host during the signing workflow. **Offline signing does not mean that the device is air-gapped or that its memory is inaccessible.**

### 2. Checker Desktop

<p align="center">
  <img src="screenshots/desktop.webp" alt="Checker Desktop companion application" width="800">
</p>

The Electron companion identifies the connected iPod, reads its public wallet address, subscribes to balance updates, obtains transaction history and requests unsigned transactions from the backend. It coordinates the USB transport, verifies the returned Ed25519 signature and forwards it for broadcast.

The desktop also retains public wallet information, the last known balance and transaction history locally, allowing these details to remain visible when the iPod is disconnected.

### 3. Checker Backend

The Node.js service handles public blockchain data, asset and price information, transaction preparation, signature verification, broadcast and confirmation. It uses Express, WebSockets, PostgreSQL and Helius/Solana RPC services.

The backend is not intended to custody signing keys. It receives public addresses, transaction details and signatures, not the recovery phrase or PIN in the normal protocol. It can nonetheless observe wallet activity, return misleading data or prepare malicious transactions if compromised. Always verify the actual transaction on the device; the prototype's verification is limited and is not a guarantee of safety.

## USB transport

The public NanoApps SDK documents filesystem access and a DRAM debugging trace ring, but does not document a general-purpose USB messaging API for homebrew applications. Checker Nano 7 builds its own request/response protocol using these two mechanisms:

| Direction | Mechanism |
| --- | --- |
| Desktop → iPod | Filesystem inbox under `/Data/Checker/`, written while the iPod disk is mounted |
| iPod → Desktop | Public signatures and response status published to the NanoApps DRAM trace ring, read by the host through the SCSI debug transport |

A transfer follows this sequence:

1. The desktop reads the public key from the encrypted wallet file's public header and obtains balance updates.
2. The backend prepares an unsigned Solana transaction message.
3. The desktop writes the balance and signing request to the iPod inbox, flushes the filesystem and ejects the disk using macOS utilities.
4. The iPod resumes access to its filesystem, reads the request, parses the transaction and displays it for local review. The user can reject it or approve it and enter their PIN.
5. The iPod signs the message locally and publishes the signature or rejection status in the trace ring.
6. The desktop reads the response while the disk is logically ejected and the cable remains connected. It verifies the signature against the expected public key and message.
7. The backend verifies the signature, broadcasts the transaction and returns the result. The desktop can reload the disk to deliver the confirmation and updated balance.

This is not a conventional continuous USB stream. Apple's native **Connected** and **OK to Disconnect** screens can temporarily interrupt the interface. These transitions, filesystem caching, response timeouts and the debug transport are among the main research topics for future releases.

See [`desktop/PROTOCOL.md`](desktop/PROTOCOL.md) for implementation details. The upstream [NanoApps SDK header](https://github.com/nfzerox/NanoApps/blob/main/sdk/hb_sdk.h) documents `hb_trace_log()` and the trace ring; the [macOS transport source](https://github.com/nfzerox/NanoApps/blob/main/tools/macos_transport.py) implements `peek_ejected()`, which reads memory without reloading the disk. Checker repurposes these debugging primitives for its own protocol; NanoApps does not provide a dedicated wallet-signing transport. The firmware-specific trace layout must be validated against the runtime used.

### Why USB comes first

For Lite Beta v0.1.0, I deliberately chose a wired USB connection as the fastest practical route to a working, end-to-end signing prototype. The cable-based request/response workflow described above is the approach I developed and documented for this first release. It allowed me to validate the essential signing experience on real hardware before investing in more sophisticated communication methods and broader platform support.

USB is the starting point, not the long-term limit of Checker Nano 7. Upcoming development will focus on exploring Bluetooth communication, bringing Checker Desktop to Windows, and building a browser-based Checker dashboard alongside the existing macOS companion. The aim is to make the experience more accessible, reduce friction during signing and give users more ways to interact with the device.

These features are planned research and development directions, not functionality available in v0.1.0. Bluetooth and direct browser-to-device communication depend on firmware capabilities, operating-system and browser restrictions, and a carefully reviewed transport security model. A web dashboard may initially require a native companion or local bridge for device communication.

## Tested environment

<p align="center">
  <img src="screenshots/nano-info.webp" alt="Checker Nano 7 — device information" width="800">
</p>

| Component | Status |
| --- | --- |
| Apple iPod nano 7th generation (2012 model) | Tested by the author on physical hardware |
| MacBook Pro (2019, Intel) | Tested by the author; the only Mac on which Checker Desktop has been tested |
| NanoApps runtime | Required; current trace transport is designed for the firmware 1.1.2 layout documented in the protocol |
| iPod nano 2015 refresh | Not yet verified with Checker |
| Apple Silicon Macs (M-series) | An Apple Silicon DMG is published in the release, but it has **not been tested**; the USB transport is not verified on this architecture |
| Other macOS versions | Not yet verified |
| Windows, Linux, Android, iOS and web browsers | Checker Desktop transport not supported or verified in this release |

NanoApps itself may support other configurations. That does not automatically establish Checker compatibility. Check the [NanoApps community](https://discord.gg/Er3KJwaCMg) and this repository's [Issues](../../issues) for reports from other testers. Keep backups of your iPod before modifying it; firmware modifications and USB experiments may cause crashes, data loss or require recovery.

## Repository structure

```text
.
├── README.md
├── SECURITY.md             # Technical security model and known limitations
├── CHALLENGE.md            # Security research challenge and community
├── LICENSE                 # Project license; third-party notices must be retained
├── screenshots/            # README images
├── src/
│   ├── checker/            # Native NanoApps application, C + LVGL
│   │   ├── checker.c       # UI, wallet lifecycle, PIN attempt limiter and signing workflow
│   │   ├── ck_crypto.c/.h   # Cryptographic primitives and key derivation
│   │   ├── ck_tx.c/.h       # Solana message parser, instruction restrictions and fee bounds
│   │   ├── ck_link.c/.h     # Binary framing and checksums
│   │   ├── ck_usb.c/.h      # Filesystem inbox and trace publication
│   │   ├── ck_sync.c/.h     # History of desktop sync sessions
│   │   ├── ck_words.h       # BIP39 word list
│   │   ├── ck_consts.h      # Constant tables
│   │   ├── Makefile
│   │   └── Info.plist
│   └── test/               # Host-side C tests (t.c to t4.c), reference scripts and SDK stub
├── desktop/                # Electron companion
│   ├── main.js
│   ├── preload.js
│   ├── lib/
│   ├── native/             # macOS IOKit/SCSI helper and third-party license
│   ├── renderer/
│   ├── test/
│   └── PROTOCOL.md
└── backend/                # Node.js service (see backend/README.md)
    ├── package.json
    ├── .env.example
    ├── sql/
    ├── test/
    └── src/
        ├── server.js
        ├── app.js
        ├── config.js
        ├── db/
        ├── middleware/
        ├── routes/
        ├── services/
        └── utils/
```

## Getting started

<p align="center">
  <img src="screenshots/get-started.webp" alt="Get started with Checker Nano 7" width="800">
</p>

### Before you begin

- Use a spare iPod if possible and back up your music, photos and other data.
- Install NanoApps using the instructions for your exact iPod model from the [official NanoApps repository](https://github.com/nfzerox/NanoApps). Checker does not run on the unmodified stock firmware.
- Use a trusted Mac, a USB-to-Lightning data cable and a new test-only wallet. Disconnect other iPods before installing or running the companion.

### Option A — Release downloads

The [Releases](../../releases) page for Lite Beta v0.1.0 includes two builds of Checker Desktop for macOS, plus the prebuilt iPod application package `checker.zip` (described below):

- **Intel (x64) DMG.** Tested by the author on a MacBook Pro (2019, Intel), the machine listed in [Tested environment](#tested-environment).
- **Apple Silicon (arm64) DMG.** Provided for convenience, but **not tested**: Checker Desktop has not been run on an Apple Silicon Mac, and the USB transport is not verified on that architecture. It may not work. If you try it, please report your results in [Issues](../../issues).

The builds are not signed or notarized, so macOS may show security warnings (see [Build Checker Desktop for macOS](#build-checker-desktop-for-macos-app--dmg)). Do not disable macOS security protections globally, and do not download binaries from unofficial mirrors. To avoid relying on a prebuilt binary, build Checker Desktop from source instead.

The same release also includes **`checker.zip`**, the prebuilt Checker iPod application package (the file produced by `./start package checker`), published alongside the desktop DMGs. Install it on a NanoApps-enabled iPod using the NanoApps package installation procedure. Like the desktop builds, it is a prebuilt binary: if you prefer not to rely on it, build the iPod application from source with Option B below.

### Option B — Build the iPod application from source

These commands assume you have already downloaded or cloned this repository and are in its root directory. Use the NanoApps revision identified in the release notes; a newer runtime may change transport behavior.

```bash
CHECKER_ROOT="$PWD"

git clone https://github.com/nfzerox/NanoApps.git ../NanoApps
cd ../NanoApps

# Copy only the Checker application into the NanoApps application tree.
mkdir -p apps/checker
cp -R "$CHECKER_ROOT/src/checker/." apps/checker/

# Build without installing to the device.
./start build checker

# Optional: produce an app package for distribution.
./start package checker
```

The build system provisions the required ARM toolchain and LVGL dependencies. Packaging produces `build/packages/checker.zip`, the same package published in the release. Once the build succeeds, connect a compatible NanoApps-enabled test iPod and run:

```bash
./start install checker
```

Follow the upstream installer prompts. Installation may restart the device. When it finishes, open **Checker** from the iPod Home Screen. See [NanoApps development and installation documentation](https://github.com/nfzerox/NanoApps#developing-apps) for additional details. Do not select restore, firmware changes or repair actions unless you understand their consequences.

### Install Checker Desktop from source

Prerequisites: a supported Node.js version (Node.js 22 recommended for local development), npm and the Xcode Command Line Tools on macOS.

```bash
# Run once if the command line tools are not already installed.
xcode-select --install
```

From the Checker Nano 7 repository root:

```bash
cd desktop
npm ci
npm test
npm start
```

At startup the application builds the included native `ipod_sg_raw` helper using `xcrun clang` and macOS IOKit/CoreFoundation. If you have already built a compatible helper yourself, the app also accepts its absolute path through `CHECKER_SG_RAW`:

```bash
CHECKER_SG_RAW=/absolute/path/to/ipod_sg_raw npm start
```

### Build Checker Desktop for macOS (.app / .dmg)

The repository includes an [electron-builder](https://www.electron.build/) configuration in [`desktop/package.json`](desktop/package.json). After reviewing the source, run the following commands on macOS, starting from the repository root:

```bash
cd desktop
npm ci
npm test
npm run dist
```

The `dist` script runs `electron-builder --mac`. The configuration targets DMG packages for both Intel (`x64`) and Apple Silicon (`arm64`), with output written to `desktop/dist/`. The version is currently `0.1.0`. To build an unpacked macOS `.app` without generating a DMG, use:

```bash
npm run pack
```

The `pack` script runs `electron-builder --mac --dir`. Select the build appropriate for your Mac. Packaging support for an architecture does not establish that the USB transport works on it: only Intel has been tested; see [Tested environment](#tested-environment).

The current project does not configure release signing or notarization. A locally generated or downloaded build may therefore trigger macOS security warnings. Do not disable Gatekeeper globally or bypass a warning for a build whose origin and contents you have not verified. Xcode Command Line Tools are still needed on the Mac running the packaged app, because the native SCSI helper is compiled from the bundled C source on first use (unless a compatible helper is explicitly supplied).

### Create a wallet and perform a test transfer

<p align="center">
  <img src="screenshots/sign-easily.webp" alt="Sign transactions with Checker Nano 7" width="800">
</p>

1. Open Checker on the iPod and create a new test-only wallet. Move your finger randomly in the entropy collection area.
2. Record the 12 recovery words in the correct order, complete the backup verification and choose a unique six-digit PIN. Never photograph, upload or send the words to anyone.
3. With the wallet initialized, connect the iPod to the Mac and launch Checker Desktop. Wait for device identification and balance synchronization.
4. Use the receiving address to obtain test funds on a correctly configured test network. The default hosted configuration uses mainnet, not devnet; for a mainnet signing experiment, transfer only a negligible amount you are prepared to lose entirely.
5. Enter a recipient and a test amount in Checker Desktop and request signing.
6. On the iPod, independently check the displayed recipient, amount and network fee. If anything is unexpected or cannot be verified, reject the request. Approve only an intended transfer and enter your PIN on the iPod.
7. Wait for signature verification, broadcast and confirmation in the desktop app. If the result is unknown, check the transaction on the correct network before retrying.

Keep the cable attached until the workflow ends. Quit the desktop app normally so it can release the disk; if necessary, use the normal macOS eject procedure before disconnecting. Avoid forced ejection or unplugging during filesystem writes.

## Recommended: review the source, build locally and self-host

Checker Nano 7 is an open-source research project. I strongly encourage users and contributors to inspect the code before running it, build Checker Desktop themselves from the official repository and, whenever practical, deploy their own instance of the backend. The native iPod application can also be inspected and built from source using the instructions above.

- Obtain the source from the official repository and select the intended release or commit. Review changes, dependency manifests, the desktop lockfile, the native USB helper, the transaction-signing code and the network endpoints before installing dependencies or building.
- Prefer locally built desktop packages over binaries from unofficial mirrors or unknown distributors. An altered client could change transaction details, replace the backend endpoint or abuse the USB debug channel. A familiar name, icon or interface does not prove that a binary is genuine.
- Self-host the backend from reviewed source using your own credentials and HTTPS/WSS endpoint. Verify the hostname configured in Checker Desktop and the RPC service it uses; do not assume that a client or fork points to the official service or to a server you control.
- Verify the recipient, amount and network fee on the iPod before approving any test transfer. Keep the recovery phrase and PIN out of the desktop and backend.

Building from reviewed source and controlling the backend reduce reliance on third-party binaries and hosted infrastructure. They do not guarantee that the code, dependencies, computer, firmware or network services are uncompromised, and they do not fix the known USB debug and entropy limitations. Use only disposable test wallets and negligible test amounts as described in the [security model](#security-model-and-known-limitations), even when running an entirely self-hosted setup.

## Backend configuration

By default, the desktop client uses the author's original hosted backend, deployed on a VPS behind an NGINX reverse proxy with TLS. This is the backend used during the development and testing of Lite Beta v0.1.0:

| Service | Endpoint |
| --- | --- |
| API | `https://checkerapi.live/checker` |
| Balance and asset feed | `wss://checkerapi.live/checker/ws` |
| Prepare transfer | `POST /checker/withdraw/prepare` |
| Submit signature | `POST /checker/withdraw/:id/signature` |
| Transfer status | `GET /checker/withdraw/:id` |
| Health check | `GET /checker/health` |

The hosted service is provided for experimentation, without a guarantee of uptime, privacy or continued availability. Public wallet addresses, associated transactions and device/session metadata may be processed or stored by the backend and its providers. Desktop history also uses a separate Solana RPC endpoint. No account is needed for the normal signing workflow, but this does not imply anonymity.

## Self-hosting the backend

You can use your own Node.js instance instead of the hosted service. Self-hosting is recommended for users who want direct control over the backend code, endpoint and configuration. It does not remove reliance on external RPC or data providers unless those services are also replaced or controlled. The supplied backend uses PostgreSQL, Helius and Solana RPC; it is not just a static web server. The full reference (configuration, API, deployment, reverse-proxy setup) is in [`backend/README.md`](backend/README.md). The steps below get a local instance running.

### 1. Install and configure

Install Node.js 20 or newer, npm and PostgreSQL, then create a dedicated database user and apply the schema.

```bash
cd backend
npm install

# Edit the password in sql/setup.sql first, then run as a PostgreSQL superuser.
sudo -u postgres psql -f sql/setup.sql

cp .env.example .env
# Fill in your own values: database password and Helius API key at minimum.

npm run db:migrate
```

Obtain your own Helius API key; never copy or publish someone else's credentials, and never commit `.env`. The backend currently ships without a `package-lock.json`; use `npm install` to generate one, review the resolved dependencies and retain the lockfile for subsequent reproducible dependency installations with `npm ci`.

The Helius webhook settings (`HELIUS_WEBHOOK_ID`, `HELIUS_AUTH_HEADER`, `PUBLIC_URL`) enable real-time updates and need a reachable HTTPS callback. Without them, set `POLL_ENABLED=true` to refresh balances by polling.

Built-in protections include per-IP rate limits (global, transfers, WebSocket subscriptions and connections), strict input validation, constant-time webhook authentication, security headers and graceful shutdown. When the app runs behind a reverse proxy, set `TRUST_PROXY` to the number of proxies (the default `loopback` suits nginx or Caddy on the same host) so limits apply to real client IPs; never set it to `true`. For a public deployment you still need TLS termination, database protection, secret management and monitoring. The beta backend has not been independently audited.

### 2. Start the server

```bash
npm start

# In a separate terminal:
curl http://127.0.0.1:5200/checker/health
```

A healthy instance returns JSON containing `ok: true` and a timestamp. `GET /checker/health/ready` additionally checks the database. The server verifies database connectivity at startup but does not create the schema; run `npm run db:migrate` for that. Run the backend unit tests with `npm test`.

### 3. Point Checker Desktop to your own backend

The desktop client reads the backend hostname from the `CHECKER_API_HOST` environment variable and falls back to the hosted service. Set it to your hostname (no scheme, no path):

```bash
cd desktop
CHECKER_API_HOST=your-backend.example.com npm start
```

The client builds HTTPS and WSS URLs from that hostname and the `/checker` prefix, so keep `BASE_PATH=/checker` and serve the backend over TLS. `CHECKER_API_HOST` is read at runtime, not embedded by `npm run dist`; setting it only during packaging does not permanently change the packaged app's default backend. If you want your own packaged build to use your server by default when launched normally from Finder, review and change the fallback hostname in [`desktop/lib/backend.js`](desktop/lib/backend.js) before running `npm run dist`. For a local HTTP-only development server, change the URL construction in `desktop/lib/backend.js` to `http://` and `ws://`; do not weaken TLS verification for production hosts.

The independent desktop transaction-history RPC is configurable:

```bash
cd desktop
CHECKER_RPC=https://api.mainnet-beta.solana.com npm start
```

### 4. NGINX reverse proxy (HTTPS and WebSocket)

The original backend at `checkerapi.live` was deployed on a VPS using NGINX. The following is the relevant reverse-proxy configuration used for the initial tests, limited to Checker Nano 7's REST API and WebSocket traffic. For a self-hosted deployment, use your own domain and TLS certificate.

Add the following mapping inside the NGINX `http` context, unless it is already defined:

```nginx
map $http_upgrade $connection_upgrade {
    default upgrade;
    ''      close;
}
```

Add this location inside your HTTPS `server` block:

```nginx
location /checker/ {
    proxy_pass http://127.0.0.1:5200;
    proxy_http_version 1.1;
    proxy_set_header Upgrade $http_upgrade;
    proxy_set_header Connection $connection_upgrade;
    proxy_set_header Host $host;
    proxy_set_header X-Real-IP $remote_addr;
    proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
    proxy_set_header X-Forwarded-Proto $scheme;
    proxy_buffering off;
    proxy_read_timeout 3600s;
    proxy_send_timeout 3600s;
}
```

Both the REST API (`https://your-backend.example.com/checker/...`) and the WebSocket feed (`wss://your-backend.example.com/checker/ws`) are forwarded to the Node.js backend on port `5200`. Keep `BASE_PATH=/checker` and do not append a trailing slash or URI to `proxy_pass`, so the original `/checker/` path is preserved. The upgrade headers enable WebSocket connections through the same location; the extended timeouts and disabled proxy buffering support long-lived connections.

This is a reverse-proxy excerpt, not a complete NGINX or TLS configuration. Keep port `5200` private to the VPS (bind to loopback where supported or restrict access with a firewall). Validate and reload NGINX after configuring your HTTPS virtual host:

```bash
sudo nginx -t && sudo systemctl reload nginx
```

### Important: devnet is not a one-variable switch

`CHECKER_RPC` changes the desktop history RPC and explorer cluster selection only. The supplied backend has mainnet-specific Helius RPC, asset and webhook configuration. Setting the desktop variable to devnet does **not** make signing or broadcast use devnet. Before testing on devnet, adapt the backend's RPC, asset, history and webhook services to the same network, configure the desktop history RPC accordingly, and verify the full prepare/sign/broadcast flow with a fresh test wallet. Do not assume a devnet-ready build is included in this release.

## Security model and known limitations

**Checker Nano 7 Lite Beta v0.1.0 is an experimental signer, not a production hardware wallet.** It uses established cryptographic formats and signs transactions locally on the iPod, but offline signing does not make the device air-gapped or establish a secure hardware boundary.

The main known risks include USB debug access to sensitive device memory, unverified entropy quality, offline PIN guessing, limited transaction verification, and storage and runtime reliability. Keeping the device under your control, building from reviewed source and self-hosting the backend reduce some risks but do not eliminate them. The implementation has not been independently security-audited.

For the complete cryptographic design, threat model, known vulnerabilities and technical limitations, see **[SECURITY.md](SECURITY.md)** before using the software.

### Responsible use

Treat Lite Beta v0.1.0 exclusively as a test environment for Solana transaction signing and a fun homebrew research experiment, not as a device for keeping funds. Generate a fresh disposable seed, preferably on devnet once properly configured. If you experiment on mainnet, use only a negligible amount whose total loss would have no financial impact on you, and do not leave funds on the device for ongoing custody. Keep your recovery words offline and private. Never type them into Checker Desktop, the backend, a website or a support chat.

These restrictions apply to the current release regardless of the project's future ambitions. Successful test transfers demonstrate functionality, not security.

This software is provided **AS IS**, without warranties, including warranties of security, reliability, merchantability or fitness for a particular purpose. To the maximum extent permitted by applicable law, the author and contributors disclaim liability for loss of funds, data loss, unauthorized transactions, device damage or other harm arising from use of the software. You are responsible for deciding whether to use it and for safeguarding your own keys and funds. Nothing in this notice excludes rights or liabilities that cannot lawfully be excluded.

If you discover a vulnerability, please contact the [maintainer privately](#author-and-contact) before publishing exploit details. Do not use other people's devices or funds to demonstrate it.

## Development and testing

The desktop test suite covers framing, the trace-ring parser, a simulated signing workflow, signature verification, rejection and timeout behavior. The native source also contains host-side tests for the cryptographic code, the transaction parser (including fee limits), the USB inbox and trace publication, and the sync-session history.

```bash
# Desktop tests (from repository root)
cd desktop
npm test
```

```bash
# Native host-side tests (from repository root)
cd src

# Cryptography, transaction parser with fee limits, link framing
cc -std=c11 -O2 -Wall -Wextra \
  -o /tmp/checker-t2 test/t2.c \
  checker/ck_crypto.c checker/ck_link.c checker/ck_tx.c
/tmp/checker-t2

# USB inbox and trace publication
mkdir -p /tmp/ck-fs/Data/Checker
cc -std=gnu11 -O2 -Itest/stub -o /tmp/checker-t3 \
  test/t3.c checker/ck_usb.c checker/ck_link.c
/tmp/checker-t3 /tmp/ck-fs /tmp/ck-ring.bin

# Sync-session history
mkdir -p /tmp/ck-fs-sync/Data/Checker
cc -std=gnu11 -O2 -Itest/stub -o /tmp/checker-t4 \
  test/t4.c checker/ck_sync.c checker/ck_link.c
/tmp/checker-t4 /tmp/ck-fs-sync
```

To compare the C Ed25519 implementation with Node.js, save the output of the first test and run the verifier:

```bash
/tmp/checker-t2 > /tmp/t2.out
node test/verify.js
```

Passing tests are useful for detecting regressions, but are not a security audit or evidence of real-device compatibility. Some supplementary reference scripts are development utilities and may need local path adjustments. Keep real recovery material out of all tests and logs.

## The story behind Checker Nano 7

Checker Nano 7 began long before this repository existed.

I had already developed my own Solana hardware wallet in C++ using LVGL on a Waveshare development board. I was building the interface, the wallet logic and the infrastructure needed to handle transactions, balances and history. At the same time, I was using my iPod nano 7 every day to listen to music.

For years, whenever I held that iPod, I found myself thinking about what it would be like to develop my own applications for it. Its thin profile, remarkable lightness and timeless design made it feel like the ideal little piece of hardware to experiment with. Yet building a real native application for it seemed out of reach. It became a personal dream that kept coming back to me.

When I discovered NanoApps, I realized that something had finally changed. This was not simply a project about replacing icons or backgrounds: it made it possible to build actual applications running on the iPod itself. I did not want to waste that opportunity.

During one night of development, with the help of Claude Sonnet 5.5 using medium reasoning, I worked on turning an iPod nano released in 2012 into a functioning, locally signing Solana wallet with its own desktop companion.

The original Checker code gave me a valuable head start. Much of the backend was already in place, and the existing C++ wallet provided a foundation for the cryptographic flow and interface. The challenge was adapting and optimizing that work for a very different device and runtime, finding a way to exchange data over USB, and designing an experience that felt smaller, simpler and genuinely at home on the nano.

The result was not intended to be a miniature copy of Checker or a complete operating system. It was meant to capture the essential experience of a hardware signer in a compact application: minimal, deliberate and, true to its name, Nano.

Completing this challenge means a great deal to me. It was an opportunity to bring together two things I had cared about for years, and finally turn a recurring idea into something I could hold in my hands. I am proud to share the result with the people who made iPod homebrew possible, and with anyone who is curious about what this hardware can still do.

## Roadmap

Lite Beta v0.1.0 is the beginning of a public research and development project. Future work will be guided by real testing, community contributions and the practical limits of the hardware.

### Long-term security and reliability goals

The goal is not to turn the iPod nano into a production-grade hardware wallet, but to progressively improve Checker Nano 7 into a more reliable and resilient experimental signer. There is meaningful room to strengthen the security architecture, reduce the attack surface and improve the stability of the application and its USB transport.

With contributions from embedded developers, security researchers, cryptographers and the wider open-source community, the project could evolve into a substantially more solid and dependable implementation. In the future, if the critical vulnerabilities are addressed and the resulting design is independently reviewed and thoroughly tested, it may become reasonable to consider limited custody of small amounts under a clearly documented threat model. This is a research objective, not a security guarantee, a commitment to a specific release or a recommendation to store funds today. No implementation can promise the absence of vulnerabilities.

Security improvements must be demonstrated through reproducible testing, code review and independent assessment rather than inferred from the number of releases or successful transactions. Until that work has been completed and evaluated, the test-only guidance remains in effect.

### Areas of development

- Improve USB session management and reduce interruptions from native system screens.
- Explore Bluetooth connectivity as an alternative to the wired transport, subject to hardware, firmware and security validation.
- Port Checker Desktop to Windows and validate device discovery, USB communication and signing on that platform.
- Develop a browser-based Checker dashboard for wallet activity and transaction preparation, and investigate secure device connectivity through supported browser APIs or a native bridge.
- Investigate safer, more restricted communication mechanisms that do not expose arbitrary memory.
- Review the cryptographic implementation, entropy quality, transaction parser and recovery process.
- Improve stability, error handling, memory profiling and runtime compatibility.
- Refine the minimal UI and explore optional richer experiences, without making the basic signer unnecessarily complex.
- Explore SPL asset management, token icons, prices, charts, activity history and carefully reviewed swap support as separate, optional experiments.
- Document compatibility across iPod revisions, desktop platforms and future NanoApps versions.

These are research directions, not release commitments or claims of existing functionality. The goal is to discover what the device can do while improving the experience and keeping limitations visible, rather than filling available memory at the cost of reliability.

## Contributing

This project is open to developers, iPod enthusiasts, security researchers and anyone interested in embedded interfaces, cryptography or USB communication.

Use [Issues](../../issues) for compatibility reports, bugs and feature proposals. Include your iPod model/year, NanoApps revision, macOS version, computer architecture, Checker build and reproducible steps. Never include your PIN, recovery words, private keys, credentials or sensitive memory dumps. Pull requests are welcome; please keep changes focused, include tests where possible and clearly document security implications.

For upstream homebrew questions, join the [NanoApps Discord](https://discord.gg/Er3KJwaCMg).

For the open security challenge and the invitation to help build the future Checker project, see [CHALLENGE.md](CHALLENGE.md).

## License and project identity

Checker Nano 7 is intended to be open source across the native application, desktop companion and backend. The repository's `LICENSE` file defines the permissions and conditions for use, modification, redistribution and derivative works. Third-party components retain their own licenses and copyright notices, including the MIT-licensed native USB helper.

You are welcome to inspect, modify, rebuild, self-host and create independent forks in accordance with those licenses. The original project and its official releases are identified by the **Checker Nano 7** name. Please clearly identify modified versions as unofficial forks and do not imply that they are maintained, endorsed or distributed by the original author. Permission to use the source code is distinct from permission to impersonate the project or use its branding misleadingly.

The openness of the code is intended to enable independent verification and reduce reliance on the author's infrastructure, not to promise that malicious behavior is impossible.

## Acknowledgments

<p align="center">
  <img src="screenshots/Acknowledgments.webp" alt="Acknowledgements: special thanks to the open-source builders who made this possible — NanoApps (nfzerox and contributors), nano7kit (Shimku), nano7-untethered (olievans123) and NanoEmu (tenspav)" width="800">
</p>

This project would not have been possible without the developers who have spent their time discovering, documenting and expanding what the iPod nano can do.

- [NanoApps — nfzerox and contributors](https://github.com/nfzerox/NanoApps), for the SDK, native homebrew application environment and development tools that made this project possible.
- The wider iPod nano 7 homebrew and reverse-engineering community, including [nano7kit](https://github.com/Shimku/nano7kit), [nano7-untethered](https://github.com/olievans123/nano7-untethered) and [NanoEmu](https://github.com/tenspav/NanoEmu), whose work and research helped inspire and inform the development journey. See NanoApps for its full upstream credits.
- The [Electron](https://github.com/electron/electron) and Solana open-source communities, and all third-party authors whose tools and work support the project.
- Claude Sonnet 5.5 (medium reasoning), for AI-assisted development and debugging during the initial implementation.
- Every builder, researcher and fan who has kept the iPod nano 7 community alive.

Finally, thank you to Apple and the teams behind the iPod nano. More than a decade after its release, its hardware and industrial design still inspire new ideas. This experiment is a small tribute to a device that deserves not to be underestimated, and a reminder that old hardware can still have something new to offer.

Checker Nano 7 is an independent community project. It is not affiliated with, sponsored by or endorsed by Apple, Solana or NanoApps.

## Author and contact

**Marco De Cillia — Creator of Checker and Checker Nano 7**

- Website: [cchecker.xyz](https://cchecker.xyz/)
- Telegram: [@mrontelegram](https://t.me/mrontelegram)
- X: [@mrblundrr](https://x.com/mrblundrr)
- LinkedIn: [marcodecillia](https://www.linkedin.com/in/marcodecillia/)
- GitHub: [Issues and contributions](../../issues)
- Checker on X: [@checkerwallet](https://x.com/checkerwallet)
- Checker Telegram community: [@checkerdevs](https://t.me/checkerdevs)

For security-sensitive reports, contact me privately. I will never ask for your recovery phrase, PIN or private keys.

---

**Built for curiosity, research and the joy of creating something new on hardware we still love.**
