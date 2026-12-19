#!/usr/bin/env bash
# Build pvrtex, the VQ texture encoder, into build/pvrtex.elf.
# Usage: PVRTEX_SRC=/path/to/pvrtex tools/build-pvrtex.sh
#
# VQ is ~2 bits/texel with no CPU decode: a 256x256 texture is ~18 KB vs 128 KB.
# Upstream mem.c uses ATOMIC_VAR_INIT (removed in C17); we patch that one line.
set -euo pipefail

cd "$(dirname "$0")/.."
SRC="${PVRTEX_SRC:-$HOME/Downloads/pvrtex_v1/pvrtex}"
OUT="build/pvrtex.elf"

if [[ -x "$OUT" ]]; then
    echo "pvrtex already built at $OUT"
    exit 0
fi

if [[ ! -d "$SRC" ]]; then
    echo "pvrtex source not found at $SRC" >&2
    echo "set PVRTEX_SRC to its location" >&2
    exit 1
fi

mkdir -p build
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

cp -r "$SRC"/. "$WORK"/
sed -i 's/= ATOMIC_VAR_INIT(INT_MAX);/= INT_MAX;   \/* ATOMIC_VAR_INIT removed in C17 *\//' "$WORK/mem.c"

( cd "$WORK" && make -j"$(nproc)" >/dev/null 2>&1 )

cp "$WORK/pvrtex.elf" "$OUT"
echo "built $OUT"
