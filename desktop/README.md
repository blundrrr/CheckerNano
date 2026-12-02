# Checker Nano 7 Desktop

A desktop companion for **Checker Nano 7**: a Solana wallet whose private key lives on an **iPod nano 7th generation** and never leaves it.

The iPod is the wallet. It holds the key, asks for your PIN and signs transactions on the device itself. This Electron app is the
part that has a screen, a keyboard and an internet connection: it shows your balance and history, builds withdrawals, hands them to the iPod
for signing, and broadcasts the result. The computer never sees your key.

> **Status: early, test keys only.** Read [Security](#security) and the repository's [`SECURITY.md`](../SECURITY.md) before putting real funds anywhere near this.

## What it does

- **Balance** — live SOL balance and USD estimate, kept in sync on the iPod's own screen too.
- **Deposit** — your address as text and as a QR code.
- **Withdraw** — enter an address and an amount; the iPod shows the transaction, you confirm with your PIN on the device.
- **History** — on-chain transactions for the wallet, with a detail view and a Solscan link.
- **Works without the iPod plugged in** — the wallet address, last balance and history are cached locally, so you can look at your wallet anytime. Signing obviously needs the iPod.
- **Device status** — battery level, connection state, and a safe **Eject iPod** button (with **Reconnect iPod** to bring it back).
- **Sync sessions** — the iPod records when it was last synced with the desktop (Settings > Device > "Synced with desktop").

## How it works

An iPod has no network and no serial port, and NanoApps exposes no USB API, so the app talks to the device through two side doors:

```
        PC  ─────────────  writes inbox.bin to the iPod's disk, then ejects  ─────────────▶  iPod
        PC  ◀──  reads the signature from a trace ring in the iPod's DRAM (SCSI peek)  ──────  iPod
```

A withdrawal goes like this:

1. The desktop asks the backend to build the transaction message (and to check the balance). The backend also returns the network fee it read on-chain for that exact message.
2. It writes the request, with the fee as an optional last field, to `/Data/Checker/inbox.bin` on the iPod and **ejects the disk from code**. The Withdraw screen shows the same fee and the total.
3. The iPod takes its disk back, parses the transaction **on the device**, shows it with the fee (rejected if the fee exceeds what the message allows), asks for the PIN, signs, and publishes the signature to its trace ring.
4. The desktop reads the ring with a read-only SCSI command (the iPod stays ejected, so there is no "Connected" screen), **verifies the ed25519 signature against the wallet's public key**, and only then sends it to the backend.
5. The backend broadcasts the transaction. The desktop reports the outcome back to the iPod and ejects again.

All of this is automatic: you never mount or eject anything by hand. The frame formats and the ring layout are documented in [`PROTOCOL.md`](PROTOCOL.md).

## Requirements

- An **iPod nano 7th generation** running **NanoApps** with the Checker app installed. The app's source is in [`src/checker`](../src/checker) of this repository; see the [main README](../README.md#getting-started) for how to build and install it.
- **macOS.** The disk handling and the SCSI helper are macOS specific (see [Platform support](#platform-support)).
- **Xcode Command Line Tools** (`xcode-select --install`), used once to compile the small SCSI helper in `native/`.
- **Node.js** (current LTS is fine). Electron is installed with the project.

## Run it

```bash
npm install
npm start
```

Plug in the iPod, open the Checker app on it, and the desktop will find it by itself. The first launch compiles `native/ipod_sg_raw.c` into the app's data folder; after that it's cached.

Run the tests (no iPod needed, everything uses a simulated device):

```bash
npm test
```

## Build the macOS app (.app / .dmg)

Packaging is done with [electron-builder](https://www.electron.build/) and has to run **on a Mac** (a `.dmg` can't be built elsewhere).

```bash
npm install
npm run dist     # builds dist/Checker Nano-<version>-arm64.dmg and ...-x64.dmg
npm run pack     # faster: just the unpacked .app in dist/mac*/, no .dmg
```

Things worth knowing:

- **No code signing yet.** The build is not signed or notarized, so macOS will warn on first launch of a downloaded copy. Opening it via right-click > Open, or "Open Anyway" in System Settings > Privacy & Security, works. For a smooth install you need an Apple Developer account and to add signing and notarization to the `build.mac` section of `package.json`.
- **The SCSI helper is still compiled on first launch** (from `native/`, into the app's data folder), so the Mac running the app needs the Xcode Command Line Tools. The app tells you if they're missing. `asar` is turned off on purpose, so `native/ipod_sg_raw.c` stays a real file on disk that the compiler can read.

## Configuration

Everything has a sensible default; these environment variables are only for when you want something different.

| Variable | Default | What it does |
|---|---|---|
| `CHECKER_API_HOST` | `checkerapi.live` | Backend to talk to. Point it at your own server to self-host (below). Bare hostname, no scheme. |
| `CHECKER_RPC` | `https://api.mainnet-beta.solana.com` | Solana RPC used to read history. Also decides the Solscan cluster. Setting it to devnet does **not** make signing or broadcast use devnet: the backend has to be adapted too (see the [main README](../README.md#important-devnet-is-not-a-one-variable-switch)). |
| `CHECKER_SG_RAW` | *(built from `native/`)* | Path to a prebuilt `ipod_sg_raw` binary, if you'd rather not compile it. |

Example, running against your own backend:

```bash
CHECKER_API_HOST=api.example.com npm start
```

## Self-hosting the backend

The backend (balance feed over websocket, withdrawal preparation and broadcast) is open source and lives in the [`backend/`](../backend) folder of this repository. This app talks to the same endpoints the iPod firmware uses, so a backend you run yourself works for both.

To use it: deploy the backend, put it behind HTTPS/WSS (the app only speaks `https://` and `wss://`), and start the desktop app with `CHECKER_API_HOST` set to your hostname. Setup steps are in the [backend README](../backend/README.md). The endpoints the desktop uses are:

- `wss://<host>/checker/ws` — subscribe to an address, receive its assets
- `POST https://<host>/checker/withdraw/prepare` — build the message to sign; the response includes `feeLamports` (network fee read with `getFeeForMessage`, or `null`)
- `POST https://<host>/checker/withdraw/<id>/signature` — submit the signature, get the confirmation

The iPod app uses these same endpoints, so if you self-host, check which backend it is configured to use and keep the device and the desktop pointed at the same one.

## Security

The design splits trust deliberately:

- **Transactions: the PC is not trusted.** The iPod parses and displays the transaction itself (with a whitelist of what it will sign) and asks for the PIN on the device. A compromised computer can't make it sign something you didn't see. The desktop also refuses to broadcast any signature that doesn't verify against the wallet's public key.
- **Confidentiality: the PC is *not* fully isolated.** The SCSI `peek` used to read the signature can read any address in the iPod's DRAM, so a compromised computer could read the seed or PIN while they're in memory during a signing. This is a limitation of the channel, not something the desktop can fix.

Because of that: **use test keys and negligible amounts for now.** Don't hold meaningful funds on a setup you haven't reviewed yourself, and don't use this on a computer you don't trust. The full list of known risks is in [`SECURITY.md`](../SECURITY.md).

The Electron app itself is locked down: sandboxed renderer with context isolation, a strict content security policy, no popups or navigation, a whitelisted IPC surface, and Solscan URLs built in the main process from validated input only.

## Platform support

macOS only today. Everything platform specific is isolated in [`lib/mac.js`](lib/mac.js) (listing and ejecting the disk, the SCSI helper), behind a small interface that `DiskLink` consumes. A Linux or Windows backend would be a new file with the same shape, not a rewrite. Contributions welcome.

## Project layout

```
main.js            Electron main process: owns the Session, IPC, quit handling
preload.js         The only bridge between the renderer and the main process
presence.js        Detects the iPod being unplugged / plugged back in
lib/session.js     The core: wallet, balance, withdraw flow, sync sessions, battery, eject
lib/ipod.js        DiskLink: the PC <-> iPod channel (disk in, trace ring out)
lib/mac.js         macOS backend: diskutil + the SCSI helper
lib/protocol.js    Frame format (binary, CRC16)
lib/fee.js         Network fee for the iPod's Send screen: the bound the iPod enforces, RPC fallback
lib/ring.js        Parsing the iPod's trace ring (signature, battery)
lib/backend.js     Balance websocket + withdraw API client
lib/history.js     On-chain history over Solana RPC
lib/store.js       Local state (address, balance, history)
renderer/          The UI (plain HTML/CSS/JS, no framework)
build/             App icon: icon.svg is the source, the PNG / ICNS / ICO files are generated from it
native/            ipod_sg_raw: raw SCSI helper for iPods on macOS (MIT, see native/LICENSE)
test/              Tests against a simulated iPod
PROTOCOL.md        The wire protocol
```

If you're building your own tool on top of the iPod channel, the useful files to read are `PROTOCOL.md`, `lib/protocol.js`, `lib/ring.js` and `lib/ipod.js`.

## Credits

- **NanoApps**, which makes running your own code on the iPod nano 7 possible, and **Raphmatt**: `native/ipod_sg_raw.c` is adapted from [Raphmatt/nano7-a1717-dock](https://github.com/Raphmatt/nano7-a1717-dock) (MIT).
- Nayuki's QR Code generator algorithm (MIT), ported compactly in `renderer/qr.js`.

## License

[MIT](LICENSE). The file in `native/` keeps its own MIT license and original copyright.
