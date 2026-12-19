# KallistiOS environment for the patched tree in vendor/kos.
# Installed as vendor/kos/environ.sh by tools/setup-kos.sh.

DC_TOOLCHAINS="${DC_TOOLCHAINS:-/opt/toolchains/dc}"

export KOS_ARCH="dreamcast"
if [ -n "${BASH_SOURCE:-}" ]; then
    export KOS_BASE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
else
    export KOS_BASE="$(pwd)"
fi
export KOS_PORTS="${KOS_PORTS:-${DC_TOOLCHAINS}/kos-ports}"
export KOS_CC_BASE="${DC_TOOLCHAINS}/sh-elf"
export KOS_CC_PREFIX="sh-elf"
export DC_ARM_BASE="${DC_TOOLCHAINS}/arm-eabi"
export DC_ARM_PREFIX="arm-eabi"
export DC_TOOLS_BASE="${DC_TOOLCHAINS}/bin"
export KOS_CMAKE_TOOLCHAIN="${KOS_BASE}/utils/cmake/dreamcast.toolchain.cmake"
export KOS_GENROMFS="${KOS_BASE}/utils/genromfs/genromfs"
export KOS_MAKE="make"
export KOS_LOADER="dc-tool -x"

export KOS_INC_PATHS=""
export KOS_CFLAGS=""
export KOS_CPPFLAGS=""
export KOS_LDFLAGS=""
export KOS_AFLAGS=""
export DC_ARM_LDFLAGS=""

export KOS_CFLAGS="${KOS_CFLAGS} -O2 -fomit-frame-pointer -fno-PIC -fno-PIE"
export KOS_SH4_PRECISION="-m4-single"

. "${KOS_BASE}/environ_base.sh"
