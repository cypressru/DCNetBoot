# Catalogue and titles

The launcher fetches `/catalogue`, a signed document (see
`common/pop_signed.h`) listing titles. Body format, one field per line:

```
pop-catalogue 1

title gallery
name Gallery
cover <32 hex asset id> <bytes>
payload <32 hex asset id> <bytes>

title example
name Example Lua Title
engine luaengine
content <32 hex asset id> <bytes>
```

- `payload` is a raw payload image stored as an asset. The loader fetches
  `/asset/<id>` and checks the BLAKE2s-128 of the bytes against the id.
- `engine` names another title whose payload this one runs; `content` is the
  id of a CIN2 index (`docs/verified-ranges.md`) the engine mounts with
  `pop_vfs_mount`. Titles sharing an engine share one download.
- Unknown lines are ignored so the server can add fields old launchers skip.

## Publishing

`tools/pop-catalogue` publishes the in-repo demo payloads and writes
`content/catalogue.txt`, which `pop-serve` signs on each request. Extra titles
go in `content/titles.json`:

```json
[
  {"slug": "myengine", "name": "My Engine",
   "payload": "~/src/myengine/myengine.elf", "objcopy": true},
  {"slug": "mygame", "name": "My Game", "engine": "myengine",
   "content_dir": "~/src/mygame/data", "max_bytes": 2300000}
]
```

- `payload` may be a raw `.bin` or, with `"objcopy": true`, an ELF converted
  with `objcopy -O binary`. ELFs are checked with `tools/pop-verify-payload`
  (entry at 0x8C010000, libpop's stack override present, image clear of the
  payload stack).
- `content_dir` is published with `tools/pop-content`; `content_include`
  limits it to some subdirectories, and `content_overlay` lays a second
  directory on top.
- `cover` names an entry in `content/assets.json` from `tools/pop-assets`.
