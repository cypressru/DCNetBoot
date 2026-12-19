# Security model

The console has no MMU and no privilege separation: whatever the loader jumps
to owns the machine. The loader's job is to make sure that is only code the
holder of the root key approved.

## Trust chain

1. The boot stub and loader come off read-only media and are trusted as such.
   The loader contains the Ed25519 root public key (`common/pop_rootkey.h`).
2. The root key signs only release public keys. The release key signs the
   manifest and the catalogue. A compromised or rotated release key is
   replaced on the server without new discs.
3. The manifest names the default payload (the launcher) by BLAKE2s-256 and
   size. The catalogue names titles by asset id (BLAKE2s-256 truncated to 128
   bits).
4. Payload images are written to RAM, hashed, and compared in constant time
   before the first instruction runs. Assets and CIN2 chunks are hashed before
   any reader sees them.

5. The rooms demo's room list and Lua script are signed documents too, and
   the Lua state has no `io`, `os`, `package`, `debug` or file loading.

HTTP and the session transport are plain TCP. They carry nothing that is
trusted for its origin.

## Ordering in the loader

- Both signatures are checked before the manifest body is parsed.
- The payload size is checked against the region before fetching, and the
  fetch is bounded by the declared size.
- The operand cache is purged before the image is written, so no stale dirty
  line from the previous payload can be written back over verified bytes.
  The image is written and hashed through the uncached P2 alias, and the
  instruction cache is synced over it before the call.
- Nothing runs between verification and the call except the network settle
  wait, resident-block setup and device quiesce, none of which touch the
  payload region.

## Known limits

- **Rollback.** Signed manifests have no expiry or sequence number, and the
  loader has no persistent storage to remember one. Someone on the network
  path can replay an older signed manifest and its payload.
- **Selection is as trusted as the payload that makes it.** A payload asks
  for its successor by asset id; the loader checks the bytes against that id
  but not that the id came from the catalogue. Any verified payload already
  has full control of the machine, so this adds no capability, but an engine
  that runs untrusted scripts must not expose the selection field to them.
- **No confidentiality.** Payloads and assets are sent in the clear.
- **Development fallback.** `ALLOW_UNVERIFIED_FALLBACK=1` runs the romdisk
  payload without checks. It defaults to 0.
- **Root key on disc.** A leaked root private key means pressing new discs.
  `tools/pop-keygen` writes private keys to `keys/` (gitignored); keep the
  root key offline.
