# DCNetBoot

A network boot platform for the Sega Dreamcast. A small loader on the boot disc
fetches signed payloads over the Broadband Adapter, verifies them and runs
them; a toolkit linked into each payload provides a content-addressed asset
store, a session transport and the handoff back to the loader.

SH-4, KallistiOS, C23. Developed on real hardware over dcload-ip.

![Architecture](docs/images/architecture.png)

## When it was made

- August 2026.

## What it does

- Boots from a disc (or ODE) into a loader that never changes. Everything
  else (launcher, games, assets) is served from the network, so an update is
  a server-side upload rather than a new disc.
- Verifies before it runs anything: an Ed25519 chain from a root key baked
  into the loader, then a BLAKE2s-256 check of the payload image.
- Chain-loads: the launcher picks a title, returns to the loader, the loader
  fetches and verifies that title, and the title returns to the launcher when
  it exits.
- Gives payloads a content-addressed asset store (RAM, optional disc pack,
  then network), a KOS filesystem that streams large files in hash-checked
  256 KiB chunks, and one multiplexed TCP connection with a latency-first
  windowed bulk channel and two channels for game messages.
- Ships host-side tools to generate keys, sign and serve content, publish
  payloads and data directories, and check that a payload ELF respects the
  memory map.

## How it works

- **Two programs, one machine.** The loader links at `0x8CEC0000`; payloads
  link at the normal `0x8C010000` and libpop moves their stack and heap
  ceiling below a 128 KB resident block that the two share. Each runs its own
  KallistiOS. See [the memory map](docs/images/memory-map.png) and
  `common/pop_abi.h`.
- **Boot.** The disc's `1ST_READ.BIN` is a stub that copies `LOADER.BIN` to
  its link address and calls it. The loader reads the server address from
  `SERVER.TXT`, brings up DHCP and fetches `/manifest`.
- **Verify.** The manifest is a signed envelope: the root key signs a release
  key, the release key signs the body. Only then is the body parsed for the
  payload's hash and size. The image is written straight to `0x8C010000`
  through the uncached P2 alias (it is too big to buffer anywhere else),
  hashed in place and compared in constant time.
- **Hand off.** The loader masks ASIC events and interrupts, syncs the
  instruction cache and calls the payload through `pop_call_payload`, which
  saves the callee-saved registers that KOS's exit path does not restore.
  The payload returns with `arch_return()`, never `exit()`.
- **Chain-load.** A payload cannot load its successor over itself, so it
  writes the successor's asset id into the resident block and returns. The
  id came from the signed catalogue and is the hash of the image, so the
  loader verifies the fetched bytes against it.
- **Assets.** Every asset is named by the first 128 bits of its BLAKE2s-256.
  Large files are listed in a CIN2 index with a hash per 256 KiB chunk; no
  chunk is visible to a reader before it matches. Details in
  [docs/verified-ranges.md](docs/verified-ranges.md).
- **Transport.** One TCP connection, four channels. Bulk data is pulled in
  windows sized from measured bandwidth so a control frame never waits behind
  an asset; measured worst-case control RTT under load is 5 ms. See
  [docs/transport.md](docs/transport.md).
- **Security model in brief.** HTTP is plain and the server is untrusted;
  signatures and hashes carry all the trust. Known limits (no rollback
  protection, no confidentiality) are in [docs/security.md](docs/security.md).
- **KallistiOS fixes.** Two TCP bugs found while chasing a loader memory leak
  (passive close parked sockets in TIME_WAIT; `connect()` leaked buffers
  allocated by `setsockopt()`), applied as a patch to a pinned upstream
  commit. See [docs/kos-patches.md](docs/kos-patches.md).

## How to use it

- **Toolchain.** A KallistiOS `sh-elf` toolchain under `/opt/toolchains/dc`
  (override with `DC_TOOLCHAINS`), kos-ports with Lua, `mkdcdisc` for disc
  images, `kos-tool`/`dc-tool-ip` for dcload, and Python 3 with
  `cryptography` (and `pillow` for texture conversion).
- **Patched KOS.** Build it once into `vendor/kos`; the system install is not
  touched:

  ```sh
  tools/setup-kos.sh                                  # fetches upstream
  KOS_GIT=/opt/toolchains/dc/kos tools/setup-kos.sh   # or use a local clone
  . tools/kos-env.sh
  ```

- **Keys.** Generate a root and release key pair. This writes `keys/`
  (gitignored) and regenerates `common/pop_rootkey.h`, so do it before
  building the loader:

  ```sh
  tools/pop-keygen
  ```

- **Build the loader and a payload.**

  ```sh
  make POP_SERVER=192.168.1.10:9080    # toolkit, hello payload, loader
  make launcher nettest luabench       # more payloads
  tools/pop-verify-payload payloads/launcher/launcher.elf
  ```

- **Sign and serve.** `pop-serve` signs the manifest for whatever payload it
  is given (re-signing when the file changes) and signs the catalogue on each
  request:

  ```sh
  tools/pop-catalogue                  # publish payloads, write the catalogue
  tools/pop-serve --payload payloads/launcher/launcher.bin
  tools/pop-serve --payload payloads/hello/payload.bin   # smoke test
  ```

  `--corrupt-payload` and `--wrong-key` serve content the loader must refuse.
  Titles beyond the demos are described in `content/titles.json`
  ([docs/catalogue.md](docs/catalogue.md)).

- **Boot over dcload-ip.**

  ```sh
  ./dcload.sh --ip <console address>
  ```

- **Burn a disc** (or copy to an ODE):

  ```sh
  make cdi POP_SERVER=192.168.1.10:9080   # build/dcnetboot.cdi
  ```

  `SERVER.TXT` on the disc holds the server address and can be edited
  without rebuilding.

- **Tests.** `tests/run-tests.sh` runs on the host: BLAKE2s against
  `hashlib`, chunk framing against the publisher, parser bounds, and the
  manifest accept/reject matrix with throwaway keys. With a console on the
  network, `DC_IP=<addr> tests/hw-accept.sh` checks the same rejections on
  hardware.

## Status

- Verified on real hardware before this public cut: disc boot with no dcload,
  DHCP, signed manifest, Ed25519 chain on the SH-4, payload fetch and BLAKE2s
  check, BBA reset, handoff and return; repeated launcher -> title -> launcher
  cycles with flat loader memory; the transport and Lua figures in `docs/`.
- The changes made while preparing this repository (stricter parsers, the
  transport frame checks, the dcache purge before writing a payload, CIN2-only
  VFS, build fixes) compile cleanly and pass the host tests but have **not**
  been run on a console yet.
- The loader runs 16 load cycles per boot. TCP does not survive a full
  `net_shutdown()`/`net_init()` in this KOS, so the BBA is only hard-reset
  before the final handoff.
- Loader text is ~560 KB, mostly Monocypher and the KOS network stack. Fine
  for the 1280 KB region, large for something meant to be immutable.
- No rollback protection: an old signed manifest can be replayed.
- Payload sessions (accounts, matchmaking) are out of scope here; the
  resident block reserves room for a session token but the loader leaves it
  empty.

## Art

- `docs/images/architecture.svg` / `.png`: boot, fetch, verify, store, run.
- `docs/images/memory-map.svg` / `.png`: the shared 16 MB layout.
- Both drawn by hand as SVG and rendered with `rsvg-convert`.

## Licence

MIT, see [LICENSE](LICENSE).

Monocypher (`third_party/monocypher`) is under its own licence, see
`third_party/monocypher/LICENCE.md`. KallistiOS is fetched at build time under
the KOS licence.
