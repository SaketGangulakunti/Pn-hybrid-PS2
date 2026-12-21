# Android APK

## What's inside

```
apps/android/
  app/src/main/java/com/pnhybrid/app/
    MainActivity.kt        Vulkan SurfaceView + render loop + stats view
    TouchControlsView.kt   on-screen gamepad: D-pad, 4 face buttons, 2 analog
                           sticks, full multitouch, PS2 pad bit layout
    SettingsActivity.kt    upscaler (1x-4x) + MSAA (off/2x/4x) controls
    HybridBridge.kt        JNI surface (init/installDisc/render/input/stats/scale/msaa)
    ProjectInstaller.kt    reads manifest.json + disc.json from APK assets;
                           installs the retained disc (single file, or MERGES
                           the split parts on first launch with per-part
                           sha256 verification), all on a background thread
                           with progress
  app/src/main/cpp/
    CMakeLists.txt         NDK build: runtime + generated blocks + renderer
    pn_jni.cpp             JNI: EE thread, stats, renderer, input routing,
                           disc install (mmap -> pnrt_install_disc)
    gs_vulkan.{h,c}        Vulkan GS surface (below)
    generated/pn_blocks.s  placeholder; replaced by `pnrecomp package`
```

## Disc install flow (disc-recompiled projects)

`pnrecomp package` embeds the normalized image in APK assets (+ `disc.json`
metadata). Three modes:

| image size | assets | first-launch install |
| --- | --- | --- |
| <= 1 GiB | `disc/game.iso` | streamed copy to filesDir |
| 1 GiB..4.5 GiB | `disc/parts/pNNN.bin` + sha256 manifest | **merge**: every part streams into `filesDir/disc/game.iso.tmp`, is digested while copying (SHA-256 must match the manifest), the file is renamed atomically, then booted |
| > 4.5 GiB | not embedded | app uses `getExternalFilesDir()/disc/game.iso` (adb push), shows the exact expected path on screen when missing |

```
ProjectInstaller.install()    background thread: copy or merge parts
                               (progress -> status overlay), marker file
                               keys the image to disc.json (APK updates
                               with a new disc re-install automatically)
MainActivity                   HybridBridge.nativeInstallDisc(filesDir path)
                               then nativeInit() -> EE thread boots
pn_jni.cpp                     fopen + mmap (read-only, zero copy)
                               -> pnrt_install_disc(bytes, len)
pnrt/pn_disc.c                 PVD parse: volume id, boot chain logged;
                               pnrt_disc_get() serves the ISO9660 VFS to
                               the fallback core / IOP-CDVD bridge
```

The mapping stays alive for the process lifetime; the disc is never copied
inside the runtime (see docs/DISC_PIPELINE.md).

## Renderer chain (gs_vulkan.c)

```
GS framebuffer: 640 x 448 x scale        scale = 1..4  (the upscaler)
  render pass: MSAA samples = 1|2|4      (antialiasing, "up to 4x")
  pattern draw (hook: gsvk_set_draw_callback -> GS adapter draws)
  resolve (MSAA) -> transfer-src
  vkCmdBlitImage FILTER_LINEAR  --------->  swapchain image  (upscale filter)
  present (FIFO)
```

- the **blit is the upscaler filter** (bilinear at 2x-4x)
- **MSAA is applied at the internal resolution**, exactly like a real
  GS-level AA pass; `gsvk_set_scale()` / `gsvk_set_msaa()` rebuild the
  render pass + targets live (used by the settings screen)
- the template draws a structured pattern through the whole chain so scale
  and AA are verifiable on device; translated GS packets from the Play!
  adapter land via the draw callback

## Touch controls

`TouchControlsView` implements a PS2 virtual gamepad with multitouch region
tracking (D-pad directions with dead zones, diamond face buttons
triangle/circle/cross/square, two analog sticks with normalized axes) and
emits a pad bit mask + axes through `HybridBridge.nativeInput` to the IOP
controller module.

## Reproducible builds

Everything needed is pinned: SDK 34, build-tools 34.0.0, NDK r27, Gradle 8.7
(see `tools/manifests/toolchain.manifest`). After `tools/fetch-toolchain.sh`
the APK builds **fully offline** from the Peanuts bundle.

## Device-side Vulkan validation

For renderer debugging, bundle the SDK's Vulkan validation layers by adding
`"com.android.vulkan-1-3-validation"` to the manifest `uses-native-library`
section and setting `PN_VALIDATION=ON` (documented switch in
`app/build.gradle`); desktop-side layers come with the bundle
(`third_party/toolchain/vulkan-tools`).
