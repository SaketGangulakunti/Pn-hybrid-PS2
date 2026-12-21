// SPDX-License-Identifier: GPL-3.0-or-later
// Compatibility database layer (SQLite). Stores structural and behavioral
// metadata only - hashes, coverage, fallback rates, run records. No game
// content ever enters the database.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace pn {

struct DbBinary {
  int64_t id = 0;
  std::string name, sha256, format;
  int64_t size = 0;
  std::string region, source, notes;
};

struct DbAnalysis {
  int64_t id = 0;
  int64_t binary_id = 0;
  std::string tool_version, profile;
  int64_t blocks_total = 0, blocks_native = 0, blocks_fb = 0;
  int64_t instr_total = 0, instr_native = 0;
  double native_pct = 0;
  std::string reasons_json;
};

struct DbBbot {
  int64_t id = 0;
  int64_t binary_id = 0;
  std::string boot_status, gs_notes, dma_patterns;
  double ee_coverage = 0, vu_coverage = 0, fallback_rate = 0;
};

struct DbRun {
  int64_t id = 0;
  int64_t binary_id = 0;
  std::string kind, platform;
  int64_t cycles = 0, native_blocks = 0, fallback_blocks = 0;
  int64_t exit_code = 0, mailbox = 0;
};

class CompatDB {
 public:
  ~CompatDB();
  // Opens (creating if needed) and applies compat/schema.sql.
  void open(const std::string& path, const std::string& schema_sql);
  bool ok() const { return db_ != nullptr; }
  std::string path() const { return path_; }

  int64_t upsert_binary(const DbBinary& b);           // by sha256; returns id
  void add_analysis(const DbAnalysis& a);
  void upsert_bbot(const DbBbot& b);                  // by binary_id
  void add_run(const DbRun& r);

  std::vector<DbBinary> list_binaries(const std::string& like = "");
  bool get_binary_by_hash(const std::string& sha256, DbBinary& out);
  std::vector<DbBbot> list_bbots();
  std::vector<DbAnalysis> analyses_of(int64_t binary_id);
  std::vector<DbRun> runs_of(int64_t binary_id, int limit = 20);

  // Whole-table export for the GUI browser / reports.
  std::string export_json();
  std::string export_markdown();

 private:
  void* db_ = nullptr;  // sqlite3*
  std::string path_;
  void exec(const char* sql);
};

}  // namespace pn
