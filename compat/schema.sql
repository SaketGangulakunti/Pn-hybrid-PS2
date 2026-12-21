-- pn-hybrid compatibility database schema (SQLite 3).
-- Structural/behavioral metadata only. No copyrighted content: rows store
-- hashes, coverage numbers and notes produced by legally-owned test runs.

PRAGMA journal_mode = WAL;

CREATE TABLE IF NOT EXISTS binaries (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    name        TEXT NOT NULL,
    sha256      TEXT NOT NULL UNIQUE,   -- content hash (identification only)
    format      TEXT NOT NULL,          -- elf | iso | bin
    size_bytes  INTEGER NOT NULL,
    region      TEXT DEFAULT '',        -- user-provided label (e.g. PAL/NTSC)
    source      TEXT DEFAULT '',       -- provenance note (user's own dump)
    notes       TEXT DEFAULT '',
    added_ts    TEXT DEFAULT (datetime('now'))
);

CREATE TABLE IF NOT EXISTS analyses (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    binary_id     INTEGER NOT NULL REFERENCES binaries(id) ON DELETE CASCADE,
    ts            TEXT DEFAULT (datetime('now')),
    tool_version  TEXT NOT NULL,
    profile       TEXT NOT NULL,
    blocks_total  INTEGER NOT NULL,
    blocks_native INTEGER NOT NULL,
    blocks_fb     INTEGER NOT NULL,
    instr_total   INTEGER NOT NULL,
    instr_native INTEGER NOT NULL,
    native_pct    REAL NOT NULL,
    reasons_json  TEXT NOT NULL DEFAULT '{}'
);

-- Boot-tested binaries ("bbots"): what actually ran, and how.
CREATE TABLE IF NOT EXISTS bbots (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    binary_id     INTEGER NOT NULL UNIQUE REFERENCES binaries(id) ON DELETE CASCADE,
    boot_status   TEXT NOT NULL,        -- boots | partial | black | untested
    gs_notes      TEXT DEFAULT '',      -- observed GS packet behavior
    dma_patterns  TEXT DEFAULT '',      -- observed DMA usage summary
    ee_coverage   REAL DEFAULT 0,      -- % of EE executed natively
    vu_coverage   REAL DEFAULT 0,       -- % of VU work handled by modules
    fallback_rate REAL DEFAULT 0,       -- fallback blocks / total executed
    tested_ts     TEXT DEFAULT (datetime('now'))
);

CREATE TABLE IF NOT EXISTS runs (
    id              INTEGER PRIMARY KEY AUTOINCREMENT,
    binary_id       INTEGER NOT NULL REFERENCES binaries(id) ON DELETE CASCADE,
    kind            TEXT NOT NULL,      -- interp | hybrid-native | target-apk
    ts              TEXT DEFAULT (datetime('now')),
    cycles          INTEGER NOT NULL,
    native_blocks   INTEGER NOT NULL,
    fallback_blocks INTEGER NOT NULL,
    exit_code       INTEGER NOT NULL,
    mailbox         INTEGER NOT NULL,
    platform        TEXT DEFAULT ''     -- host, qemu-aarch64, android device
);

CREATE INDEX IF NOT EXISTS idx_analyses_bin ON analyses(binary_id);
CREATE INDEX IF NOT EXISTS idx_bbots_bin   ON bbots(binary_id);
CREATE INDEX IF NOT EXISTS idx_runs_bin     ON runs(binary_id);
