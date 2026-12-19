#!/usr/bin/env bash
# Create vendor/kos: upstream KallistiOS at a pinned commit plus
# patches/kos-dcnetboot.patch, then build it.
#
#   tools/setup-kos.sh                      # fetch from GitHub
#   KOS_GIT=/opt/toolchains/dc/kos tools/setup-kos.sh   # use a local clone
#
# Needs the sh-elf toolchain under $DC_TOOLCHAINS (default /opt/toolchains/dc).
# The system KOS install is not modified.
set -euo pipefail

KOS_COMMIT=0dd8e8e889ec5554c4b1a7e417ac1e800c9d0d61
KOS_GIT="${KOS_GIT:-https://github.com/KallistiOS/KallistiOS.git}"
JOBS="${JOBS:-2}"

cd "$(dirname "$0")/.."
REPO="$PWD"
DEST="$REPO/vendor/kos"

if [[ -f "$DEST/.dcnetboot-setup" ]]; then
    echo "vendor/kos already set up (remove it to start again)"
else
    [[ -e "$DEST" ]] && { echo "vendor/kos exists but is incomplete; remove it first" >&2; exit 1; }

    scratch="$(mktemp -d "${TMPDIR:-/tmp}/kos-setup.XXXXXX")"
    trap 'rm -rf "$scratch"' EXIT

    if git -C "$KOS_GIT" cat-file -e "$KOS_COMMIT^{commit}" 2>/dev/null; then
        src="$KOS_GIT"
    else
        git -C "$scratch" init -q src
        git -C "$scratch/src" fetch -q --depth 1 "$KOS_GIT" "$KOS_COMMIT"
        src="$scratch/src"
    fi

    mkdir -p "$scratch/tree"
    # examples/ is large and not needed to build the library.
    git -C "$src" archive "$KOS_COMMIT" | tar -x -C "$scratch/tree" --anchored --exclude=examples
    patch -d "$scratch/tree" -p1 --quiet < "$REPO/patches/kos-dcnetboot.patch"
    cp "$REPO/patches/kos-environ.sh" "$scratch/tree/environ.sh"
    echo "$KOS_COMMIT" > "$scratch/tree/.dcnetboot-setup"

    mkdir -p "$REPO/vendor"
    mv "$scratch/tree" "$DEST"
fi

# KOS's environment scripts are not nounset-clean.
set +u
# shellcheck disable=SC1091
. "$DEST/environ.sh"
set -u
make -C "$DEST" -j"$JOBS"
make -C "$DEST/utils/genromfs"
echo "KallistiOS ready: . tools/kos-env.sh"
