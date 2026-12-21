#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Assemble the "Peanuts Native" bundle: a single offline ZIP containing
# everything required to build, run and test pn-hybrid with no network.
#
# Prerequisite: tools/fetch-toolchain.sh has provisioned third_party/toolchain.
set -euo pipefail
cd "$(dirname "$0")/.."

TC=third_party/toolchain
OUT=peanuts-native-bundle
ZIP="peanuts-native-bundle-1.0.0.zip"

[ -d "$TC/android-ndk" ] || { echo "run tools/fetch-toolchain.sh first"; exit 1; }
[ -f "$TC/toolchain.lock" ] || { echo "toolchain.lock missing"; exit 1; }

echo "[pn] verifying toolchain hashes against $TC/toolchain.lock"
fail=0
while read -r name hash; do
  f=$(ls "$TC/downloads" | grep -i "${name%%-*}" | head -1 || true)
  [ -n "$f" ] || continue
  now=$(sha256sum "$TC/downloads/$f" | cut -d' ' -f1)
  if [ "$now" != "$hash" ]; then
    echo "  MISMATCH: $name"; fail=1
  else
    echo "  ok: $name"
  fi
done < "$TC/toolchain.lock"
[ "$fail" = 0 ] || { echo "hash verification failed"; exit 1; }

echo "[pn] staging bundle at $OUT/"
rm -rf "$OUT"
mkdir -p "$OUT"

# 1. the repository itself (sources, docs, DB schema, scripts, tests)
rsync -a --exclude build --exclude third_party --exclude .git \
      --exclude "$OUT" ./ "$OUT/pn-hybrid/"

# 2. the complete provisioned toolchain (SDK, NDK, Gradle, qemu, cross tools)
cp -a "$TC" "$OUT/pn-hybrid/third_party/toolchain"

# 3. the user-sourced Play! core (already cloned by fetch-cores.sh)
if [ -d third_party/play- ]; then
  mkdir -p "$OUT/pn-hybrid/third_party"
  cp -a third_party/play- "$OUT/pn-hybrid/third_party/play-"
fi

# 4. gradle caches (offline dependency resolution)
if [ -d "$HOME/.gradle/caches" ]; then
  mkdir -p "$OUT/pn-hybrid/gradle-cache"
  cp -a "$HOME/.gradle/caches" "$OUT/pn-hybrid/gradle-cache/caches"
fi

# 5. verification manifest
{
  echo "pn-hybrid Peanuts Native bundle 1.0.0"
  echo "generated: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "components (hashes):"
  sed 's/^/    /' "$TC/toolchain.lock"
} > "$OUT/BUNDLE.txt"

echo "[pn] creating $ZIP (this may take a while)"
rm -f "$ZIP"
(cd "$OUT" && zip -qr "../$ZIP" .)

echo "[pn] done: $ZIP"
echo "[pn] the bundle builds fully offline: unzip -> cd pn-hybrid -> make -> scripts/run-e2e.sh"
