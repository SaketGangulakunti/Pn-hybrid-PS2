#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# pn-hybrid end-to-end verification.
#
# Recompiles the synthetic test fixtures to ARM64, assembles/links them with
# a real aarch64 toolchain, runs them under qemu-aarch64, and requires
# bit-identical results with the interpreter oracle.
#
# Toolchain resolution order:
#   1. Existing aarch64-linux-gnu-* + qemu-aarch64 on PATH
#   2. PN_A64_AS / PN_A64_LD / PN_A64_GCC / PN_QEMU env overrides
#   3. Provision by downloading Debian packages into third_party/toolchain
#      (apt-get download works without root; no system changes are made)
set -euo pipefail
cd "$(dirname "$0")/.."

TOOLROOT=${PN_TOOLCHAIN_ROOT:-third_party/toolchain}
# PATH entries must be absolute for the cross tools to resolve
case "$TOOLROOT" in
  /*) ;;
  *) TOOLROOT="$PWD/$TOOLROOT" ;;
esac
DLROOT=${PN_TOOLCHAIN_DL:-third_party/toolchain-dl}
case "$DLROOT" in
  /*) ;;
  *) DLROOT="$PWD/$DLROOT" ;;
esac

have_toolchain() {
  command -v aarch64-linux-gnu-as >/dev/null 2>&1 || \
    [ -x "$DLROOT/x/usr/bin/aarch64-linux-gnu-as" ] || \
    [ -x "$TOOLROOT/x/usr/bin/aarch64-linux-gnu-as" ] || \
    [ -x "$TOOLROOT/bin/aarch64-linux-gnu-as" ]
}

if ! have_toolchain; then
  echo "[pn] no aarch64 toolchain found - provisioning into $TOOLROOT (no root needed)"
  bash scripts/setup-aarch64-toolchain.sh
fi

if [ -x "$DLROOT/x/usr/bin/aarch64-linux-gnu-as" ]; then
  # intact extracted Debian tree (preferred): the gcc driver finds cc1,
  # freestanding headers and libs relative to its own location
  export PATH="$DLROOT/x/usr/bin:$PATH"
  [ -d "$DLROOT/x/usr/lib/x86_64-linux-gnu" ] && \
    export LD_LIBRARY_PATH="$DLROOT/x/usr/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}"
  AS=aarch64-linux-gnu-as
  LD=aarch64-linux-gnu-ld
  GCC=aarch64-linux-gnu-gcc
  QEMU="$DLROOT/x/usr/bin/qemu-aarch64"
elif [ -x "$TOOLROOT/x/usr/bin/aarch64-linux-gnu-as" ]; then
  # same, relocated via PN_TOOLCHAIN_ROOT
  export PATH="$TOOLROOT/x/usr/bin:$PATH"
  [ -d "$TOOLROOT/x/usr/lib/x86_64-linux-gnu" ] && \
    export LD_LIBRARY_PATH="$TOOLROOT/x/usr/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}"
  AS=aarch64-linux-gnu-as
  LD=aarch64-linux-gnu-ld
  GCC=aarch64-linux-gnu-gcc
  QEMU="$TOOLROOT/x/usr/bin/qemu-aarch64"
elif [ -x "$TOOLROOT/bin/aarch64-linux-gnu-as" ]; then
  export PATH="$TOOLROOT/bin:$PATH"
  [ -d "$TOOLROOT/lib" ] && export LD_LIBRARY_PATH="$TOOLROOT/lib:${LD_LIBRARY_PATH:-}"
  AS=aarch64-linux-gnu-as
  LD=aarch64-linux-gnu-ld
  GCC="aarch64-linux-gnu-gcc -B$TOOLROOT/bin/"
  QEMU="$TOOLROOT/bin/qemu-aarch64"
else
  AS=${PN_A64_AS:-aarch64-linux-gnu-as}
  LD=${PN_A64_LD:-aarch64-linux-gnu-ld}
  GCC=${PN_A64_GCC:-aarch64-linux-gnu-gcc}
  QEMU=${PN_QEMU:-qemu-aarch64}
fi

echo "[pn] E2E: as=$AS ld=$LD gcc=$GCC qemu=$QEMU"
make -j2 build/pnrecomp build/pn_unit
PN_E2E=1 \
PN_A64_AS="$AS" PN_A64_LD="$LD" PN_A64_GCC="$GCC" PN_QEMU="$QEMU" \
PN_RUNTIME_DIR=runtime \
  ./build/pn_unit

echo "[pn] E2E PASSED"
