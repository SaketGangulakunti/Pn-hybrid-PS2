# Disc pipeline: proper images, disc retention and the runtime VFS

pn-hybrid 1.1 turns disc images into first-class pipeline inputs. Any
`pnrecomp` command that takes a binary now accepts real PS2 disc dumps, the
disc travels with the produced project, and the runtime exposes a canonical
ISO9660 reader to the fallback core.

## Supported inputs

| format | detection | notes |
|---|---|---|
| plain ISO9660 (2048-byte sectors) | PVD signature at LBA 16 | the standard `.iso` rip, DVD ISO9660/UDF-bridge masters |
| gzip-compressed ISO (`.iso.gz`, `.gz`) | `1F 8B` magic, zlib inflate | decompressed in memory; the compat-DB sha256 stays keyed on the original file |
| raw 2352-byte sector dumps (`.bin`/`.cue`, `.img`, `.mdf`) | sync pattern `00 FF×10 00` | per-sector Mode1 (data at +16) and Mode2/Form1 (data at +24) slicing; 150-sector pregap auto-probed at open |
| `.cue` sheets | first `FILE "..."` entry | resolved to its data track, relative to the sheet |
| NRG with header | PVD probed at +300 KiB and +150 KiB | NRG1-style headers; the ISO9660 filesystem after the header is read directly |
| PS2 EE ELF | `\x7FELF`, 32-bit, big-endian, `EM_MIPS` | unchanged from 1.0 |
| raw BIN memory image | anything else (with `--base`/`--entry`) | research convention, default load VA `0x00100000` |

Clear rejections with actionable messages:

* **PlayStation 1 disc** — `SYSTEM.CNF` has `BOOT=` (not `BOOT2`): PS1
  R3000A executables are out of scope. `pnrecomp iso info` still reads them.
* **UDF-only volume** — ECMA-167 `BEA01/NSR02/NSR03/TEA01` descriptors but
  no ISO9660 PVD: re-dump as ISO9660 or an ISO9660-bridged image.
* **Little-endian ELF32** — likely an IOP IRX module: those run on the
  R3000A side and belong to the fallback core, not the EE recompiler.
* **64-bit ELF** — host PC executable, not a PS2 binary.

## The boot chain

```
disc image -> [layout normalization] -> ISO9660 PVD
    -> SYSTEM.CNF -> BOOT2 = cdrom0:\BOOT.ELF;1
    -> case/version-insensitive lookup (multi-extent records aggregated)
    -> BOOT2 ELF -> (ELF32 BE EM_MIPS) -> EE RAM image -> recomp
```

The lookup is case-insensitive and ignores `;N` version suffixes, matching
real-world masters (`boot2 = cdrom0:\SCUS_XXX.XX;1`, subdirectories, files
without version numbers). Multi-extent record chains (>4 GB files on
DVD9-style masters) are concatenated.

## Retail-size images: streaming, not freezing

Since 1.3.1 any input above **128 MiB** takes the streamed path:

* SHA-256 is computed in 1 MiB chunks with live progress (GUI hosts get
  `(stage, fraction)` ticks and may cancel cooperatively).
* The ISO9660 layer reads sectors through a file-backed source
  (`pn_disc_host_read_file` in `recomp/src/binary.cpp`) — the image never
  exists in RAM; only the boot ELF is resident.
* Disc retention (`write_disc_2048`) copies/normalizes the image
  **disk-to-disk** in bounded memory, with progress.
* gzip inputs above the threshold are rejected with a clear
  "gunzip to plain .iso first" message (plain ISOs of any size stream).

Measured: a 1.2 GiB image loads + hashes + analyzes in ~5 s at ~37 MiB of
RSS (`tests/test_streamed_disc` in the host suite asserts the whole
behavior, including a mid-hash cancel).

## One implementation, every consumer

`runtime/pn_disc.c` (+ `runtime/include/pnrt/pn_disc.h`) is the canonical
ISO9660 layer, in the same spirit as the global decoder `pn_decode.c`:

* freestanding C11, no libc — hand-rolled byte loops, no `memset`/`memcpy`
  emissions (verified by `nm -u` on the aarch64 object), so it links into
  the bare-metal native executable exactly like `pnrt.c` does
* consumed by the host loader (`recomp/src/binary.cpp`), the recomp
  pipeline (disc retention), the CLI (`pnrecomp iso ...`) and the Android
  runtime (`pnrt_install_disc`)
* stack-bounded (~2.4 KB per staging level); walk/iter nest per directory
  level and are intended for hosted use

## Disc retention

When the input is a disc image, `pnrecomp recomp` writes the whole
(normalized) disc into the project:

```
<outdir>/disc/game.iso    plain 2048-byte image (raw-2352 and gzip inputs
                          are normalized; plain ISOs are byte-identical)
<outdir>/disc/disc.json   layout, volume id, boot file, logical sectors,
                          source sha256
```

`manifest.json` gains `disc_layout`, `disc_gzip`, `disc_logical_sectors`,
`disc_volume_id` and `iso_boot_file` fields.

`pnrecomp package` carries the disc into both targets:

* `--target native` — `<dir>/package-native/disc/game.iso`
* `--target apk` — `app/src/main/assets/disc/game.iso` (plus `disc.json`),
  installed to the app's files dir on first launch by `ProjectInstaller`
  and mapped into the runtime via
  `HybridBridge.nativeInstallDisc(path)` → JNI `mmap` → `pnrt_install_disc`

## Runtime disc VFS

The runtime exposes the installed disc through the installed-disc
singleton:

```c
int  pnrt_install_disc(const uint8_t* iso2048, uint64_t len); /* 0 = ok  */
int  pnrt_disc_present(void);
const pn_disc* pnrt_disc_get(void);   /* then pn_disc_*() APIs */
```

This is the seam the Play! adapter and the future IOP/CDVD bridge use to
read IOP modules, streamed assets and everything else the EE recompiler
does not translate — without duplicating ISO9660 logic on the Android side.
The image provider (mmap, asset, malloc) is the caller's choice; the
freestanding contract only requires the bytes to outlive the installation.

## Inspection commands

```
pnrecomp iso info  IMAGE            # layout, volume id, boot chain, boot ELF
pnrecomp iso list  IMAGE [DIR] [-r] # directory contents (recursive with -r)
pnrecomp iso extract IMAGE CROM [HOSTFILE]
pnrecomp iso cat   IMAGE CROM       # dump a file to stdout
pnrecomp iso build ELF -o IMAGE [--volume-id V] [--boot-name NAME]
                                    # wrap an EE ELF into a bootable ROM
```

`iso build` is the shared test-ROM builder (engine: `recomp/src/iso_build.cpp`,
GUI: "Make test ROM"). It produces the minimal image the disc layer accepts:
PVD with the chosen volume id at LBA 16, terminator at LBA 17, root directory
(SYSTEM.CNF + boot ELF) at LBA 18, SYSTEM.CNF at LBA 19, the ELF payload from
LBA 20. The layout is byte-identical to the E2E fixtures, so anything built
this way recompiles and qemu-verifies exactly like the test suite.

## Real-world validation (open-source ROMs)

Tested against freely-distributable, user-downloadable content (nothing
from these sources ships with the project):

* **FreeDVDBoot** (GPL-3.0, github.com/CTurt/FreeDVDBoot) — its prebuilt
  “All PS2 Slims” image is a real hybrid ISO9660+UDF DVD master: mounts
  cleanly, recursive walk shows the `VIDEO_TS` tree, boot chain correctly
  reported as “no SYSTEM.CNF” (it is a DVD-player exploit disc, not a
  BOOT2 disc); `iso extract`/`iso cat` of the `.IFO` files round-trip
  byte-identically.
* **Open PS2 Loader** v1.1.0 (AFL-3.0) and **wLaunchELF_ISR** (AFL/GPL
  variants) — their release `ELF`s are **little-endian** EE executables
  (the ps2sdk homebrew toolchain emits LE), so they are rejected with the
  precise wrong-endian message; see the roadmap below.

## Limitations (documented, deliberate)

* UDF-only masters must be re-dumped with an ISO9660 bridge.
* **Little-endian EE executables** (all ps2sdk homebrew: OPL, wLaunchELF,
  GSM, …) are detected and rejected with a precise message. Retail disc
  binaries are big-endian, which is the current recompilation scope.
  Roadmap (top priority): an endianness flag on the seam state, LE fetch
  in the shared decoder path, endian-agnostic quick paths in the emitter
  (drop the inline `rev`) and an LE oracle fixture set.
* CHD, ECM, DAA and other repacked formats are not supported; convert to
  one of the supported layouts first.
* Raw audio tracks are ignored (the fallback core owns SPU-side audio).
* `pn_disc_read_file` is whole-file; streaming reads for huge files are a
  v2 concern for the IOP bridge.
* Loading a full DVD image retains it in host RAM during recomp
  (~2× peak for raw-2352 inputs). The Android path streams via mmap and
  never copies.
