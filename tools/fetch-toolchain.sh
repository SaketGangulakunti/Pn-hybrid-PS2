#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Provision every toolchain component of the "Peanuts Native" bundle into
# third_party/toolchain (user-space; no root required).
#
# - idempotent: skips components that are already present
# - records SHA-256 of every downloaded archive in toolchain.lock (TOFU)
# - after this script, the repo builds and runs fully OFFLINE
set -euo pipefail
cd "$(dirname "$0")/.."

TC=third_party/toolchain
mkdir -p "$TC" "$TC/downloads"
LOCK="$TC/toolchain.lock"
touch "$LOCK"

sha() { sha256sum "$1" | cut -d' ' -f1; }

have_lock() { grep -q "^$1 " "$LOCK"; }
lock() { echo "$1 $(sha "$2")" >> "$LOCK"; }

fetch() {  # fetch <name> <url> <dest-file>
  local name="$1" url="$2" dest="$3"
  if [ -f "$dest" ] && have_lock "$name"; then
    echo "[pn] $name: already provisioned (skipping)"
    return 0
  fi
  echo "[pn] downloading $name"
  curl -L --fail -o "$dest" "$url"
  lock "$name" "$dest"
}

# ---------------------------------------------------------------- Android SDK
if [ ! -d "$TC/android/cmdline-tools" ]; then
  fetch android-cmdline-tools \
    https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip \
    "$TC/downloads/cmdtools.zip"
  unzip -q "$TC/downloads/cmdtools.zip" -d "$TC/downloads/cmdtools-x"
  mkdir -p "$TC/android/cmdline-tools"
  mv "$TC/downloads/cmdtools-x/cmdline-tools" "$TC/android/cmdline-tools/latest"
fi
SDKMANAGER="$TC/android/cmdline-tools/latest/bin/sdkmanager"
export ANDROID_HOME="$TC/android"
yes | "$SDKMANAGER" --sdk_root="$TC/android" \
  "platform-tools" "platforms;android-34" "build-tools;34.0.0" >/dev/null

# ---------------------------------------------------------------- Android NDK
if [ ! -d "$TC/android-ndk" ]; then
  fetch android-ndk \
    https://dl.google.com/android/repository/android-ndk-r27-linux.zip \
    "$TC/downloads/ndk.zip"
  unzip -q "$TC/downloads/ndk.zip" -d "$TC/downloads/ndk-x"
  mv "$TC/downloads/ndk-x/android-ndk-r27" "$TC/android-ndk"
fi

# ---------------------------------------------------------------- Gradle
if [ ! -d "$TC/gradle" ]; then
  fetch gradle https://services.gradle.org/distributions/gradle-8.7-bin.zip \
    "$TC/downloads/gradle.zip"
  unzip -q "$TC/downloads/gradle.zip" -d "$TC"
fi

# install the gradle wrapper into the Android project (gradlew + wrapper jar)
if [ ! -f apps/android/gradle/wrapper/gradle-wrapper.jar ]; then
  (cd apps/android && "$TC/gradle/gradle-8.7/bin/gradle" wrapper --gradle-version 8.7 \
     --distribution-type bin -q)
  mv apps/android/gradlew apps/android/gradlew.orig
  cp scripts/android-gradlew-shim.sh apps/android/gradlew
fi

# ------------------------------------------------------ Vulkan tools (desktop)
if [ ! -d "$TC/vulkan-tools" ]; then
  fetch vulkan-validation-layers \
    https://github.com/KhronosGroup/Vulkan-ValidationLayers/releases/download/v1.3.290.0/vulkantools-linux-x86_64-1.3.290.0.tar.xz \
    "$TC/downloads/vulkantools.tar.xz"
  mkdir -p "$TC/vulkan-tools"
  tar -xf "$TC/downloads/vulkantools.tar.xz" -C "$TC/vulkan-tools" --strip-components=1
fi

# --------------------------------------------- aarch64 toolchain + qemu (user)
if [ ! -x "$TC/bin/aarch64-linux-gnu-as" ]; then
  PN_TOOLCHAIN_ROOT="$TC" bash scripts/setup-aarch64-toolchain.sh
fi

# ------------------------------------------------------------------ Play! core
if [ "${PN_FETCH_CORES:-1}" = "1" ]; then
  bash scripts/fetch-cores.sh || echo "[pn] skipping Play! core (network git clone failed)"
fi

echo
echo "[pn] provisioning complete. Lock file:"
sed 's/^/    /' "$LOCK"
echo "[pn] next: make -j$(nproc) && scripts/run-e2e.sh"
echo "[pn] offline bundle: bash tools/make-peanuts-zip.sh"
