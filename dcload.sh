#!/usr/bin/env bash
# Build the loader and run it on a console over dcload-ip.
#
#   ./dcload.sh [--ip <addr>] [--no-build] [--reset]
#
# DC_IP may be set instead of --ip; without either, kos-tool's own default
# applies.
set -euo pipefail

cd "$(dirname "$0")"
# shellcheck disable=SC1091
. tools/kos-env.sh >/dev/null

DC_IP="${DC_IP:-}"
DO_BUILD=1
DO_RESET=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --ip) DC_IP="$2"; shift 2 ;;
        --no-build) DO_BUILD=0; shift ;;
        --reset) DO_RESET=1; shift ;;
        *) echo "unknown option: $1" >&2; exit 1 ;;
    esac
done

[[ $DO_BUILD -eq 1 ]] && make

TOOL_ARGS=()
[[ -n "$DC_IP" ]] && TOOL_ARGS+=(-t "$DC_IP")

if [[ $DO_RESET -eq 1 ]]; then
    kos-tool "${TOOL_ARGS[@]}" -r || true
    sleep 8
fi

# -l: legacy 1024-byte dcload packets. The loader uses INIT_NET, which moves
# the console onto fs_dclsocket, and this KOS's fs_dclsocket only speaks those.
exec kos-tool "${TOOL_ARGS[@]}" -l -x loader/loader.elf 2>&1 | tee last-run.log
