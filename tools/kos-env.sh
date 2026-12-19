#!/bin/sh
# Source from the repo root to select the patched KallistiOS in vendor/kos:
#
#   . tools/kos-env.sh
#
# Create that tree first with tools/setup-kos.sh.
if [ -n "${BASH_SOURCE:-}" ]; then
    _pop_self="${BASH_SOURCE[0]}"
else
    _pop_self="$0"
fi

POP_REPO="$(cd "$(dirname "$_pop_self")/.." && pwd)"
unset _pop_self

if [ ! -f "$POP_REPO/vendor/kos/environ.sh" ]; then
    echo "kos-env.sh: no KallistiOS at $POP_REPO/vendor/kos; run tools/setup-kos.sh" >&2
else
    . "$POP_REPO/vendor/kos/environ.sh"
    echo "KOS_BASE=$KOS_BASE"
fi
