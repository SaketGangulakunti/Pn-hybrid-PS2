// SPDX-License-Identifier: GPL-3.0-or-later
#include "pn/db.hpp"

#include <sqlite3.h>

#include <cstdio>
#include <cstring>
#include <sstream>
#include <stdexcept>

namespace pn {

CompatDB::~CompatDB() {
  if (db_) sqlite3_close((sqlite3*)db_);
}

void CompatDB::open(const std::string& path, const std::string& schema_sql) {
  if (db_) sqlite3_close((sqlite3*)db_);
  db_ = nullptr;
  path_ = path;
  if (sqlite3_open(path.c_str(), (sqlite3**)&db_) != SQLITE_OK) {
    std::string err = db_ ? sqlite3_errmsg((sqlite3*)db_) : "open failed";
    throw std::runtime_error("cannot open db " + path + ": " + err);
  }
  exec("PRAGMA foreign_keys = ON;");
  exec(schema_sql.c_str());
}

void CompatDB::exec(const char* sql) {
  char* err = nullptr;
  if (sqlite3_exec((sqlite3*)db_, sql, nullptr, nullptr, &err) != SQLITE_OK) {
    std::string e = err ? err : "unknown";
    sqlite3_free(err);
    throw std::runtime_error(std::string("sqlite: ") + e);
  }
}

int64_t CompatDB::upsert_binary(const DbBinary& b) {
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)db_,
        "INSERT INTO binaries(name, sha256, format, size_bytes, region, source, notes) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7) "
        "ON CONFLICT(sha256) DO UPDATE SET "
        "name=excluded.name, format=excluded.format, size_bytes=excluded.size_bytes, "
        "region=excluded.region, source=excluded.source, notes=excluded.notes",
        -1, &st, nullptr) != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg((sqlite3*)db_));
  sqlite3_bind_text(st, 1, b.name.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 2, b.sha256.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 3, b.format.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int64(st, 4, b.size);
  sqlite3_bind_text(st, 5, b.region.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 6, b.source.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 7, b.notes.c_str(), -1, SQLITE_TRANSIENT);
  if (sqlite3_step(st) != SQLITE_DONE) {
    sqlite3_finalize(st);
    throw std::runtime_error(sqlite3_errmsg((sqlite3*)db_));
  }
  sqlite3_finalize(st);
  st = nullptr;
  sqlite3_prepare_v2((sqlite3*)db_,
                    "SELECT id FROM binaries WHERE sha256=?1", -1, &st, nullptr);
  sqlite3_bind_text(st, 1, b.sha256.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_step(st);
  int64_t id = sqlite3_column_int64(st, 0);
  sqlite3_finalize(st);
  return id;
}

void CompatDB::add_analysis(const DbAnalysis& a) {
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)db_,
        "INSERT INTO analyses(binary_id, tool_version, profile, blocks_total, "
        "blocks_native, blocks_fb, instr_total, instr_native, native_pct, reasons_json) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)",
        -1, &st, nullptr) != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg((sqlite3*)db_));
  sqlite3_bind_int64(st, 1, a.binary_id);
  sqlite3_bind_text(st, 2, a.tool_version.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 3, a.profile.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int64(st, 4, a.blocks_total);
  sqlite3_bind_int64(st, 5, a.blocks_native);
  sqlite3_bind_int64(st, 6, a.blocks_fb);
  sqlite3_bind_int64(st, 7, a.instr_total);
  sqlite3_bind_int64(st, 8, a.instr_native);
  sqlite3_bind_double(st, 9, a.native_pct);
  sqlite3_bind_text(st, 10, a.reasons_json.c_str(), -1, SQLITE_TRANSIENT);
  if (sqlite3_step(st) != SQLITE_DONE) {
    sqlite3_finalize(st);
    throw std::runtime_error(sqlite3_errmsg((sqlite3*)db_));
  }
  sqlite3_finalize(st);
}

void CompatDB::upsert_bbot(const DbBbot& b) {
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)db_,
        "INSERT INTO bbots(binary_id, boot_status, gs_notes, dma_patterns, "
        "ee_coverage, vu_coverage, fallback_rate) VALUES(?1,?2,?3,?4,?5,?6,?7) "
        "ON CONFLICT(binary_id) DO UPDATE SET "
        "boot_status=excluded.boot_status, gs_notes=excluded.gs_notes, "
        "dma_patterns=excluded.dma_patterns, ee_coverage=excluded.ee_coverage, "
        "vu_coverage=excluded.vu_coverage, fallback_rate=excluded.fallback_rate",
        -1, &st, nullptr) != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg((sqlite3*)db_));
  sqlite3_bind_int64(st, 1, b.binary_id);
  sqlite3_bind_text(st, 2, b.boot_status.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 3, b.gs_notes.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 4, b.dma_patterns.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_double(st, 5, b.ee_coverage);
  sqlite3_bind_double(st, 6, b.vu_coverage);
  sqlite3_bind_double(st, 7, b.fallback_rate);
  if (sqlite3_step(st) != SQLITE_DONE) {
    sqlite3_finalize(st);
    throw std::runtime_error(sqlite3_errmsg((sqlite3*)db_));
  }
  sqlite3_finalize(st);
}

void CompatDB::add_run(const DbRun& r) {
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)db_,
        "INSERT INTO runs(binary_id, kind, cycles, native_blocks, "
        "fallback_blocks, exit_code, mailbox, platform) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8)",
        -1, &st, nullptr) != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg((sqlite3*)db_));
  sqlite3_bind_int64(st, 1, r.binary_id);
  sqlite3_bind_text(st, 2, r.kind.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int64(st, 3, r.cycles);
  sqlite3_bind_int64(st, 4, r.native_blocks);
  sqlite3_bind_int64(st, 5, r.fallback_blocks);
  sqlite3_bind_int64(st, 6, r.exit_code);
  sqlite3_bind_int64(st, 7, r.mailbox);
  sqlite3_bind_text(st, 8, r.platform.c_str(), -1, SQLITE_TRANSIENT);
  if (sqlite3_step(st) != SQLITE_DONE) {
    sqlite3_finalize(st);
    throw std::runtime_error(sqlite3_errmsg((sqlite3*)db_));
  }
  sqlite3_finalize(st);
}

std::vector<DbBinary> CompatDB::list_binaries(const std::string& like) {
  std::vector<DbBinary> out;
  std::string sql = "SELECT id,name,sha256,format,size_bytes,region,source,notes "
                    "FROM binaries";
  if (!like.empty()) sql += " WHERE name LIKE ?1";
  sql += " ORDER BY id";
  sqlite3_stmt* st = nullptr;
  sqlite3_prepare_v2((sqlite3*)db_, sql.c_str(), -1, &st, nullptr);
  if (!like.empty()) sqlite3_bind_text(st, 1, like.c_str(), -1, SQLITE_TRANSIENT);
  while (sqlite3_step(st) == SQLITE_ROW) {
    DbBinary b;
    b.id = sqlite3_column_int64(st, 0);
    b.name = (const char*)sqlite3_column_text(st, 1);
    b.sha256 = (const char*)sqlite3_column_text(st, 2);
    b.format = (const char*)sqlite3_column_text(st, 3);
    b.size = sqlite3_column_int64(st, 4);
    b.region = (const char*)sqlite3_column_text(st, 5);
    b.source = (const char*)sqlite3_column_text(st, 6);
    b.notes = (const char*)sqlite3_column_text(st, 7);
    out.push_back(b);
  }
  sqlite3_finalize(st);
  return out;
}

bool CompatDB::get_binary_by_hash(const std::string& sha256, DbBinary& out) {
  sqlite3_stmt* st = nullptr;
  sqlite3_prepare_v2((sqlite3*)db_,
      "SELECT id,name,sha256,format,size_bytes,region,source,notes "
      "FROM binaries WHERE sha256=?1", -1, &st, nullptr);
  sqlite3_bind_text(st, 1, sha256.c_str(), -1, SQLITE_TRANSIENT);
  bool found = sqlite3_step(st) == SQLITE_ROW;
  if (found) {
    out.id = sqlite3_column_int64(st, 0);
    out.name = (const char*)sqlite3_column_text(st, 1);
    out.sha256 = (const char*)sqlite3_column_text(st, 2);
    out.format = (const char*)sqlite3_column_text(st, 3);
    out.size = sqlite3_column_int64(st, 4);
    out.region = (const char*)sqlite3_column_text(st, 5);
    out.source = (const char*)sqlite3_column_text(st, 6);
    out.notes = (const char*)sqlite3_column_text(st, 7);
  }
  sqlite3_finalize(st);
  return found;
}

std::vector<DbBbot> CompatDB::list_bbots() {
  std::vector<DbBbot> out;
  sqlite3_stmt* st = nullptr;
  sqlite3_prepare_v2((sqlite3*)db_,
      "SELECT id,binary_id,boot_status,gs_notes,dma_patterns,"
      "ee_coverage,vu_coverage,fallback_rate FROM bbots ORDER BY id", -1, &st, nullptr);
  while (sqlite3_step(st) == SQLITE_ROW) {
    DbBbot b;
    b.id = sqlite3_column_int64(st, 0);
    b.binary_id = sqlite3_column_int64(st, 1);
    b.boot_status = (const char*)sqlite3_column_text(st, 2);
    b.gs_notes = (const char*)sqlite3_column_text(st, 3);
    b.dma_patterns = (const char*)sqlite3_column_text(st, 4);
    b.ee_coverage = sqlite3_column_double(st, 5);
    b.vu_coverage = sqlite3_column_double(st, 6);
    b.fallback_rate = sqlite3_column_double(st, 7);
    out.push_back(b);
  }
  sqlite3_finalize(st);
  return out;
}

std::vector<DbAnalysis> CompatDB::analyses_of(int64_t binary_id) {
  std::vector<DbAnalysis> out;
  sqlite3_stmt* st = nullptr;
  sqlite3_prepare_v2((sqlite3*)db_,
      "SELECT id,binary_id,tool_version,profile,blocks_total,blocks_native,"
      "blocks_fb,instr_total,instr_native,native_pct,reasons_json "
      "FROM analyses WHERE binary_id=?1 ORDER BY id DESC LIMIT 50", -1, &st, nullptr);
  sqlite3_bind_int64(st, 1, binary_id);
  while (sqlite3_step(st) == SQLITE_ROW) {
    DbAnalysis a;
    a.id = sqlite3_column_int64(st, 0);
    a.binary_id = sqlite3_column_int64(st, 1);
    a.tool_version = (const char*)sqlite3_column_text(st, 2);
    a.profile = (const char*)sqlite3_column_text(st, 3);
    a.blocks_total = sqlite3_column_int64(st, 4);
    a.blocks_native = sqlite3_column_int64(st, 5);
    a.blocks_fb = sqlite3_column_int64(st, 6);
    a.instr_total = sqlite3_column_int64(st, 7);
    a.instr_native = sqlite3_column_int64(st, 8);
    a.native_pct = sqlite3_column_double(st, 9);
    a.reasons_json = (const char*)sqlite3_column_text(st, 10);
    out.push_back(a);
  }
  sqlite3_finalize(st);
  return out;
}

std::vector<DbRun> CompatDB::runs_of(int64_t binary_id, int limit) {
  std::vector<DbRun> out;
  sqlite3_stmt* st = nullptr;
  sqlite3_prepare_v2((sqlite3*)db_,
      "SELECT id,binary_id,kind,cycles,native_blocks,fallback_blocks,"
      "exit_code,mailbox,platform FROM runs WHERE binary_id=?1 "
      "ORDER BY id DESC LIMIT ?2", -1, &st, nullptr);
  sqlite3_bind_int64(st, 1, binary_id);
  sqlite3_bind_int(st, 2, limit);
  while (sqlite3_step(st) == SQLITE_ROW) {
    DbRun r;
    r.id = sqlite3_column_int64(st, 0);
    r.binary_id = sqlite3_column_int64(st, 1);
    r.kind = (const char*)sqlite3_column_text(st, 2);
    r.cycles = sqlite3_column_int64(st, 3);
    r.native_blocks = sqlite3_column_int64(st, 4);
    r.fallback_blocks = sqlite3_column_int64(st, 5);
    r.exit_code = sqlite3_column_int64(st, 6);
    r.mailbox = sqlite3_column_int64(st, 7);
    r.platform = (const char*)sqlite3_column_text(st, 8);
    out.push_back(r);
  }
  sqlite3_finalize(st);
  return out;
}

std::string CompatDB::export_json() {
  std::ostringstream o;
  o << "{\n  \"binaries\": [\n";
  auto bins = list_binaries();
  bool first = true;
  for (auto& b : bins) {
    if (!first) o << ",\n";
    first = false;
    o << "    {\"id\": " << b.id << ", \"name\": \"" << b.name
      << "\", \"sha256\": \"" << b.sha256 << "\", \"format\": \"" << b.format
      << "\", \"size\": " << b.size << "}";
  }
  o << "\n  ],\n  \"bbots\": [\n";
  first = true;
  for (auto& b : list_bbots()) {
    if (!first) o << ",\n";
    first = false;
    char buf[256];
    snprintf(buf, sizeof buf,
             "    {\"binary_id\": %lld, \"boot_status\": \"%s\", "
             "\"ee_coverage\": %.2f, \"vu_coverage\": %.2f, "
             "\"fallback_rate\": %.4f}",
             (long long)b.binary_id, b.boot_status.c_str(), b.ee_coverage,
             b.vu_coverage, b.fallback_rate);
    o << buf;
  }
  o << "\n  ]\n}\n";
  return o.str();
}

std::string CompatDB::export_markdown() {
  std::ostringstream o;
  o << "# pn-hybrid compatibility report\n\n";
  o << "Structural and behavioral metadata only; no copyrighted content.\n\n";
  o << "## Boot-tested binaries (bbots)\n\n";
  o << "| id | binary | status | EE native % | VU module % | fallback rate |\n";
  o << "|----|--------|--------|-------------|--------------|---------------|\n";
  auto bins = list_binaries();
  std::map<int64_t, std::string> names;
  for (auto& b : bins) names[b.id] = b.name;
  for (auto& b : list_bbots()) {
    char buf[512];
    snprintf(buf, sizeof buf, "| %lld | %s | %s | %.2f | %.2f | %.4f |\n",
             (long long)b.binary_id, names[b.binary_id].c_str(),
             b.boot_status.c_str(), b.ee_coverage, b.vu_coverage, b.fallback_rate);
    o << buf;
  }
  o << "\n## Analysed binaries\n\n";
  o << "| id | binary | profile | blocks (native/fb) | native instr % |\n";
  o << "|----|--------|---------|--------------------|----------------|\n";
  for (auto& b : bins) {
    for (auto& a : analyses_of(b.id)) {
      char buf[512];
      snprintf(buf, sizeof buf, "| %lld | %s | %s | %lld (%lld/%lld) | %.2f |\n",
               (long long)b.id, b.name.c_str(), a.profile.c_str(),
               (long long)a.blocks_total, (long long)a.blocks_native,
               (long long)a.blocks_fb, a.native_pct);
      o << buf;
    }
  }
  return o.str();
}

}  // namespace pn
