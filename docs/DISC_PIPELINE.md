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
```

## Limitations (documented, deliberate)

* UDF-only masters must be re-dumped with an ISO9660 bridge.
* CHD, ECM, DAA and other repacked formats are not supported; convert to
  one of the supported layouts first.
* Raw audio tracks are ignored (the fallback core owns SPU-side audio).
* `pn_disc_read_file` is whole-file; streaming reads for huge files are a
  v2 concern for the IOP bridge.
* Loading a full DVD image retains it in host RAM during recomp
  (~2× peak for raw-2352 inputs). The Android path streams via mmap and
  never copies.
