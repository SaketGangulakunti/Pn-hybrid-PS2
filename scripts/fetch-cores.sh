#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Clone the pinned open-source fallback cores (user-sourced; nothing is
# redistributed by this repository - see adapters/play/README.md).
set -euo pipefail
cd "$(dirname "$0")/.."

mkdir -p third_party
LOCK=third_party/cores.lock

# Pinned upstream revision of the Play! core.
# Update deliberately; record the new hash in cores.lock after review.
PLAY_REPO=https://github.com/jpd002/Play-
PLAY_TAG=0.51

if [ ! -d third_party/play-/.git ]; then
  echo "[pn] cloning $PLAY_REPO (tag $PLAY_TAG) into third_party/play-"
  git clone --depth 1 --branch "$PLAY_TAG" "$PLAY_REPO" third_party/play-
fi

PLAY_HASH=$(git -C third_party/play- rev-parse HEAD)
echo "play $PLAY_TAG $PLAY_HASH" > "$LOCK"
echo "[pn] recorded $LOCK:"
cat "$LOCK"
echo
echo "[pn] build with: cmake -B build -DPN_ENABLE_PLAY=ON   (or make -DPN_HAS_PLAY=1)"
echo "[pn] licensing: Play! is GPL-3.0-or-later; see docs/LICENSING.md"
