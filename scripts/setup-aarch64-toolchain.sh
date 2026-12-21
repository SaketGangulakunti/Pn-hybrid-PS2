#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Provision a user-space aarch64 toolchain + qemu (no root required) into
# third_party/toolchain by downloading Debian packages and extracting them.
# Used by scripts/run-e2e.sh and the E2E part of the Peanuts bundle.
set -euo pipefail
cd "$(dirname "$0")/.."

ROOT=${PN_TOOLCHAIN_ROOT:-third_party/toolchain}
DL=third_party/toolchain-dl
mkdir -p "$ROOT" "$DL" "$ROOT/bin" "$ROOT/lib"

need_pkg() { [ -d "$DL/$1" ] || return 0; }

dl() {
  local pkg="$1"
  if ls "$DL/$pkg"_*.deb >/dev/null 2>&1; then return 0; fi
  echo "[pn] downloading $pkg"
  (cd "$DL" && apt-get download "$pkg")
}

extract_all() {
  for f in "$DL"/*.deb; do
    dpkg -x "$f" "$DL/x"
  done
}

for p in binutils-aarch64-linux-gnu gcc-aarch64-linux-gnu \
         gcc-14-aarch64-linux-gnu cpp-14-aarch64-linux-gnu \
         libc6-dev-arm64-cross libgcc-14-dev-arm64-cross \
         libsframe1 qemu-user; do
  dl "$p"
done
extract_all

# collect binaries + libs into ROOT
cp -an "$DL"/x/usr/bin/aarch64-linux-gnu-* "$ROOT/bin/" 2>/dev/null || true
cp -an "$DL"/x/usr/bin/qemu-aarch64 "$ROOT/bin/" 2>/dev/null || true
for libdir in "$DL"/x/usr/lib/x86_64-linux-gnu "$DL"/x/usr/lib/gcc-cross/aarch64-linux-gnu; do
  if [ -d "$libdir" ]; then
    cp -an "$libdir"/*.so* "$ROOT/lib/" 2>/dev/null || true
  fi
done
# cross gcc also needs its internal libs and include dirs
cp -an "$DL"/x/usr/lib/gcc-cross "$ROOT/lib-static" 2>/dev/null || true
cp -an "$DL"/x/usr/libexec/gcc-cross "$ROOT/libexec" 2>/dev/null || true
mkdir -p "$ROOT/usr-lib"
cp -an "$DL"/x/usr/lib/gcc-cross/aarch64-linux-gnu "$ROOT/usr-lib/" 2>/dev/null || true
cp -an "$DL"/x/usr/libexec/gcc-cross "$ROOT/usr-lib/" 2>/dev/null || true
# gcc's -B prefix must also find its internal executables (cc1/collect2):
# copy them next to the cross binaries so `gcc -B$ROOT/bin/` works.
for d in "$DL"/x/usr/libexec/gcc-cross/aarch64-linux-gnu/*/; do
  cp -an "$d"* "$ROOT/bin/" 2>/dev/null || true
done

echo "[pn] toolchain provisioned under $ROOT"
echo "    export PATH=\"$ROOT/bin:\$PATH\""
echo "    export LD_LIBRARY_PATH=\"$ROOT/lib:\${LD_LIBRARY_PATH:-}\""
echo "    use: aarch64-linux-gnu-gcc -B$ROOT/bin/ ...   (gcc needs -B to find binutils)"
