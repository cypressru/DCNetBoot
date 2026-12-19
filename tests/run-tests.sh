#!/usr/bin/env bash
# Host-side tests. No Dreamcast needed: hashing, signature checks and the
# publishing tools are plain computation.
set -uo pipefail

cd "$(dirname "$0")/.."
PASS=0
FAIL=0

ok()  { echo "  PASS  $1"; PASS=$((PASS + 1)); }
bad() { echo "  FAIL  $1"; echo "        $2"; FAIL=$((FAIL + 1)); }

T="$(mktemp -d "${TMPDIR:-/tmp}/pop-tests.XXXXXX")"
trap 'rm -rf "$T"' EXIT

CFLAGS="-O2 -Wall -Wextra -Wno-unused-parameter -Icommon -Ithird_party/monocypher"
MONO="third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c"

echo "== building host tests =="
gcc $CFLAGS -o "$T/blake2s" tests/test_blake2s.c common/pop_blake2s.c || exit 1
gcc $CFLAGS -Iloader -o "$T/manifest" tests/test_manifest.c loader/manifest.c \
    common/pop_signed.c common/pop_blake2s.c $MONO || exit 1
gcc $CFLAGS -o "$T/chunk" tests/test_chunk.c common/pop_pack.c common/pop_blake2s.c || exit 1
gcc $CFLAGS -o "$T/parse" tests/test_parse.c common/pop_signed.c $MONO || exit 1

echo "== BLAKE2s vs hashlib =="
LENS="0 1 3 55 63 64 65 127 128 129 191 192 1000 65536 221412"
"$T/blake2s" $LENS > "$T/ours.txt"
python3 - $LENS <<'PY' > "$T/ref.txt"
import sys, hashlib
for a in sys.argv[1:]:
    n = int(a); buf = bytes(((i*31+7) & 0xff) for i in range(n))
    print(n, hashlib.blake2s(buf).hexdigest())
PY
if diff -q "$T/ours.txt" "$T/ref.txt" >/dev/null; then
    ok "blake2s matches hashlib on $(wc -l < "$T/ours.txt") lengths"
else
    bad "blake2s mismatch" "$(diff "$T/ours.txt" "$T/ref.txt" | head -4)"
fi

echo "== chunk id framing =="
ours=$("$T/chunk")
ref=$(python3 - <<'PY'
import hashlib, struct
d=bytes(((i*31+7)&255) for i in range(1000))
w=hashlib.blake2s(d).digest()[:16]
print(hashlib.blake2s(b"POPL-CHUNK-v1\0"+w+struct.pack("<QII",1000,3,777)+d[100:877]).digest()[:16].hex())
PY
)
if [[ "$ours" == "$ref" ]]; then ok "C chunk ids match the publisher"; else bad "chunk framing" "$ours != $ref"; fi

echo "== field parsers =="
if out=$("$T/parse"); then ok "u32/hex parsers reject partial, overflowing and padded input"; else bad "parsers" "$out"; fi

echo "== CIN2 publisher =="
mkdir -p "$T/root/sub" "$T/assets"
python3 - "$T/root/sub/large.bin" <<'PY'
import pathlib,sys
pathlib.Path(sys.argv[1]).write_bytes(bytes((i*13)&255 for i in range(600000)))
PY
if ./tools/pop-content "$T/root" --out "$T/index.bin" --assets "$T/assets" >/dev/null; then
    if python3 - "$T/index.bin" <<'PY'
import hashlib,struct,sys
b=open(sys.argv[1],'rb').read(); h=struct.unpack_from('<4sHHIIIIII',b)
assert h[0]==b'CIN2' and h[1:4]==(2,32,262144) and h[4]==1 and h[8]==len(b)
r=struct.unpack_from('<IHHQ16sII',b,h[5]); assert r[3]==600000 and r[6]==3
for i in range(3):
    off=i*262144; part=bytes((j*13)&255 for j in range(off,min(off+262144,600000)))
    got=hashlib.blake2s(b'POPL-CHUNK-v1\0'+r[4]+struct.pack('<QII',600000,i,len(part))+part).digest()[:16]
    assert got==b[h[6]+16*i:h[6]+16*(i+1)]
PY
    then ok "publisher emits valid chunk hashes for a 3-chunk file"; else bad "CIN2 publisher" "invalid index"; fi
else
    bad "CIN2 publisher" "pop-content failed"
fi

echo "== pack round trip =="
if [[ -f content/content.pack && -f content/assets.json ]]; then
    gcc $CFLAGS -o "$T/pack" tests/test_pack.c common/pop_pack.c common/pop_blake2s.c || exit 1
    IDS=$(python3 -c "
import json
d=json.load(open('content/assets.json'))
net=set(open('content/net_only.txt').read().split())
print(' '.join(v['id'] for v in d.values() if v['id'] not in net))
")
    if "$T/pack" content/content.pack $IDS; then ok "pack lookups"; else bad "pack" "lookup failed"; fi
else
    echo "  SKIP  no content/content.pack built"
fi

echo "== manifest trust chain =="
# Throwaway keys, so the suite never needs (or touches) keys/.
python3 - "$T/keys" <<'PY'
import pathlib, sys
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
d = pathlib.Path(sys.argv[1]); d.mkdir()
for name in ("root", "release"):
    k = Ed25519PrivateKey.generate()
    (d / f"{name}.key").write_bytes(k.private_bytes_raw())
    (d / f"{name}.pub").write_bytes(k.public_key().public_bytes_raw())
PY

expect() { # <description> <mode> <ACCEPT|REJECT>
    POP_KEYS="$T/keys" python3 tests/gen_manifest.py "$2" > "$T/m_$2.txt"
    out=$("$T/manifest" "$T/keys/root.pub" "$T/m_$2.txt" 2>&1)
    if [[ "$out" == "$3"* ]]; then ok "$1 -> ${out%% *}"; else bad "$1" "expected $3, got: $out"; fi
}

expect "valid manifest"                    good          ACCEPT
expect "rotated release key"               rotated       ACCEPT
expect "release key not chaining to root"  wrong-key     REJECT
expect "body modified after signing"       tampered      REJECT
expect "certificate signature corrupted"   bad-cert      REJECT
expect "junk after certificate"            trailing-cert REJECT
expect "non-numeric payload size"          bad-size      REJECT
expect "payload size overflows u32"        huge-size     REJECT
expect "truncated mid-signature"           truncated     REJECT
expect "not a manifest"                    garbage       REJECT

echo "== payload memory ABI =="
if [[ -n "${KOS_BASE:-}" && -f payloads/hello/hello.elf ]]; then
    OBJCOPY_TOOL="$(command -v kos-objcopy || command -v sh-elf-objcopy)"
    if ./tools/pop-verify-payload payloads/hello/hello.elf >/dev/null; then
        ok "hello.elf passes the layout check"
        cp payloads/hello/hello.elf "$T/no_layout.elf"
        "$OBJCOPY_TOOL" --strip-symbol=_arch_stack_16m "$T/no_layout.elf"
        if ./tools/pop-verify-payload "$T/no_layout.elf" >/dev/null 2>&1; then
            bad "payload ABI" "accepted an ELF without the stack override"
        else
            ok "ELF without the stack override is rejected"
        fi
    else
        bad "payload ABI" "hello.elf did not verify"
    fi
else
    echo "  SKIP  needs KOS environment and a built payloads/hello/hello.elf"
fi

echo
echo "== $PASS passed, $FAIL failed =="
[[ $FAIL -eq 0 ]]
