# CLI reference

`pnrecomp` is the single entry point of the pipeline; the Qt GUI drives the
same binary, so results are identical.

```
pnrecomp <command> [options]

commands:
  analyze <bin> [--json] [--profile research|compat|max-native]
      [--base 0xVA] [--entry 0xVA]
      decode + classify + coverage; prints a markdown report, or the full
      analysis manifest as JSON with --json

  recomp <bin> -o DIR [--profile P] [--quiet-asm] [-v]
      [--base 0xVA] [--entry 0xVA]
      full pipeline: writes DIR/pn_blocks.s, DIR/pn_image.bin,
      DIR/manifest.json; when <bin> is a disc image also DIR/disc/game.iso
      + DIR/disc/disc.json (disc retention, see docs/DISC_PIPELINE.md)

  package <recomp-dir> --target apk|native
      [--apps-root DIR] [--name NAME]
      apk:    copies apps/android into <dir>/package-apk, wires the
              generated blocks + image into the NDK build; embeds the
              retained disc as assets/disc/game.iso
      native: produces <dir>/package-native (Makefile + runtime + driver
              + the retained disc)

  run-fallback <bin> [--max-cycles N] [--record] [--db PATH]
      execute the binary on the reference interpreter core (oracle mode);
      --record appends a run row to the compatibility DB

  report <bin> [-o OUT.md] [--blocks-csv CSV] [--profile P]
      compatibility/analysis report (markdown), per-block CSV for the
      fallback-trigger visualizer

  db <file> list|bbots|export [--json]
      compatibility database tools (see docs/DATABASE.md)

  iso info IMAGE
      disc summary: physical layout, volume id, logical sectors and the
      PS2 boot chain (BOOT2 file, its ELF header and sha256). Works on
      PS1 discs too (reported as PlayStation 1).
  iso list IMAGE [DIR] [-r]
      list a directory (root by default); -r = recursive walk
  iso extract IMAGE CROMPATH [HOSTFILE]
      extract one file (default name = the cdrom basename)
  iso cat IMAGE CROMPATH
      dump a disc file to stdout
  iso build ELF -o IMAGE [--volume-id V] [--boot-name NAME]
      wrap a big-endian EE ELF into a minimal bootable disc image
      (SYSTEM.CNF + boot ELF at the root; the shared test-ROM builder
      behind the GUI's "Make test ROM" button)

  batch <dir> -o OUTROOT [--profile P]
      recompile every supported input in <dir> into OUTROOT/<name>/
      (.elf .iso .bin .img .mdf .nrg .gz .cue)

  version
```

`<bin>` inputs (analyze/recomp/run-fallback/report/batch): PS2 EE ELF,
disc images (plain ISO9660, .gz-compressed ISO, raw 2352-sector
BIN/CUE/IMG/MDF, NRG with header) and raw BIN memory images. `--base` and
`--entry` override the raw-BIN defaults (load VA 0x00100000, entry = base);
they are ignored for ELF and disc inputs. Disc detection, rejection
messages (PS1 / UDF-only / wrong-endian ELF) and retention are documented
in docs/DISC_PIPELINE.md.

Examples:

```sh
pnrecomp analyze dump.bin --json | jq '.stats'
pnrecomp analyze dump.bin --base 0x00120000 --entry 0x00120000 --json
pnrecomp recomp game.elf -o out/research --profile compat
pnrecomp recomp rip.iso.gz -o out/from-disc      # disc image in, disc out
pnrecomp package out/from-disc --target apk --name mygame
pnrecomp iso info rip.img                       # layout + boot chain
pnrecomp iso list game.iso -r                  # recursive contents
pnrecomp iso list rip.cue                      # cue sheets resolve to their
                                               # data track automatically
pnrecomp iso extract game.iso system.cnf cnf.txt
pnrecomp run-fallback game.elf --max-cycles 5000000 --record
pnrecomp db compat/pn-compat.sqlite bbots
pnrecomp batch dumps/ -o batch-out --profile research
```

Exit codes: 0 success; 1 error (message on stderr); 2 usage.
