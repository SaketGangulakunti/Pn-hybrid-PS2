# Legal framework

## Scope of the project

pn-hybrid is a **hardware-behavior research, binary-translation study and
system-architecture experimentation** tool. It is an original
implementation: its own decoder, analysis, ARM64 emitter, dispatcher,
interpreter, GUI, CLI, database and build system.

## What this project does NOT contain or produce

- no copyrighted game content of any kind (no ISOs, no assets, no samples)
- no BIOS images (the BIOS window reads zero; production booting uses
  BIOS-free HLE through the Play! adapter layer)
- no circumvention of copy protection or DRM
- no derived works of game code distributed by this repository

## What the user provides

- legally obtained PS2 binaries (their own dumps / homebrew / licensed
  content they own) — analyzed locally, never uploaded anywhere
- optional legally obtained BIOS dumps (only meaningful once a full LLE
  core is wired through the Play! adapter)
- the open-source cores (Play! is cloned by the user via
  `scripts/fetch-cores.sh`)

## What the pipeline outputs

The output APK / executable contains: translations of the *user's* binary
(the user's own responsibility under their local law), this project's
runtime (GPL-3.0), and — when the user enabled it — the user-sourced GPL
cores. The output **must not include copyrighted game assets**; the pipeline
embeds only code translations and structural metadata, and the repository
explicitly warns against any other use.

## Applicable constraints

Reverse engineering for interoperability and research is legal in many
jurisdictions (e.g. EU Directive 2009/24/EC art. 6; DMCA exemptions for
security research in the US; corresponding research exceptions elsewhere),
but the exact conditions vary. **Users are responsible for compliance with
their local law.** This project documents, for transparency, that:

- no decryption keys or security circumvention code exists in this repo
- all emulation cores are obtained from their official upstreams by the user
- the compatibility database stores only structural and behavioral metadata
  (hashes, coverage, notes), never content
