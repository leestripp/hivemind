// SPDX-License-Identifier: BSL-1.0
// src/core/SettingsStore.cpp
//
// SQLite-backed settings store for the engine. Backed by OmniNet's
// `DB::Database` (which itself wraps sqlite3) — we do NOT directly call
// sqlite3_* APIs from hive-brain. That keeps the SQLite version, error
// reporting, thread-safety policy, and prepared-statement caching in one
// place (OmniNet) instead of duplicating it here.
//
// Stored at:
//   $XDG_DATA_HOME/hive-brain/hive-agent.db        (default)
//       └─ ~/.local/share/hive-brain/hive-agent.db
//   <home>/hive-agent.db                          (per-agent override)
//
// Schema is created idempotently on first open. `schema_version` table
// keeps migrations straightforward.
//
// §B1 fix: every public method that takes a string argument now uses a
// prepared statement with `?` placeholders + `Statement::bind(...)`. No
// user-controlled value is ever concatenated into a SQL string.
//
// §B2 fix (v0.5.1): SettingsStore is no longer pimpl'd. The Impl fields
// (path_ + db_) are inlined into the class, making it copyable/movable.
// for_home() returns by value; the DbPool entry outlives all copies.

#include "core/settings.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include <nlohmann/json.hpp>
#include <db/Database.h>      // OmniNet::DB::Database — sqlite3 wrapper
#include <sqlite3.h>          // sqlite3_errcode / sqlite3_errmsg for step checks

#include "library/paths.h"   // Paths::global() for the default DB path
#include "core/Logger.h"

namespace fs = std::filesystem;

namespace {

// Per-DB-path mutex pool. SettingsStore copies for the same DB path share the
// same mutex so that prepared-statement access is serialised across all
// handles that point at the same SQLite file.
std::shared_ptr<std::recursive_mutex> mutex_for_path(const fs::path& p)
{
    static std::mutex mu;
    static std::unordered_map<std::string, std::weak_ptr<std::recursive_mutex>> map;

    std::lock_guard<std::mutex> lk(mu);
    const std::string key = p.lexically_normal().string();
    auto it = map.find(key);
    if (it != map.end()) {
        if (auto sp = it->second.lock()) {
            return sp;
        }
    }
    auto sp = std::make_shared<std::recursive_mutex>();
    map[key] = sp;
    return sp;
}

// Throw if the last SQLite result on this handle is an actual error (not
// SQLITE_DONE or SQLITE_OK). OmniNet's Statement::step() returns false for
// both "no more rows" and any error, so callers must check the handle error
// state explicitly to avoid silently ignoring failed writes.
void throw_on_step_error(OmniNet::DB::Database* db, int allowed = SQLITE_DONE)
{
    if (!db || !db->handle()) return;
    const int rc = sqlite3_errcode(db->handle());
    if (rc != SQLITE_OK && rc != allowed) {
        const char* msg = sqlite3_errmsg(db->handle());
        throw OmniNet::DB::DatabaseException(
            std::string("SQLite step failed: ") + (msg ? msg : "unknown"), rc);
    }
}

}  // anonymous namespace

namespace hive {

// ============================================================================
// Schema
// ============================================================================
namespace {

constexpr int kSchemaVersion = 6;

constexpr const char* kSchemaSql = R"sql(
CREATE TABLE IF NOT EXISTS schema_version (
    version INTEGER PRIMARY KEY
);

CREATE TABLE IF NOT EXISTS kv_settings (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

-- §v0.5.0: schema v2 adds description, bearer_token, enabled for full
-- parity with McpServerConfig. Pre-v2 DBs get an in-place ALTER TABLE
-- migration below.
CREATE TABLE IF NOT EXISTS mcp_servers (
    name        TEXT PRIMARY KEY,
    transport   TEXT NOT NULL DEFAULT 'stdio',
    command     TEXT,
    args_json   TEXT,
    env_json    TEXT,
    url         TEXT,
    bearer_token TEXT,
    description TEXT,
    enabled     INTEGER NOT NULL DEFAULT 1,
    origin      TEXT NOT NULL DEFAULT 'local'
);

)sql";

/// Per-version migrations. Called when schema_version table reports
/// a value less than kSchemaVersion. Each entry bumps v → v+1.
void migrate_to_v2(OmniNet::DB::Database& db)
{
    // v2: add mcp_servers.description / bearer_token / enabled.
    // ALTER TABLE columns; idempotent (catch "duplicate column" errors).
    // Column names are constants — no user input flows here, raw execute()
    // is safe.
    auto add_col = [&](const std::string& col, const std::string& def) {
        try {
            db.execute("ALTER TABLE mcp_servers ADD COLUMN " + col + " " + def);
        } catch (...) {
            // Column already exists — fine.
        }
    };
    add_col("bearer_token", "TEXT");
    add_col("description",  "TEXT");
    add_col("enabled",      "INTEGER NOT NULL DEFAULT 1");
}

void migrate_to_v6(OmniNet::DB::Database& db)
{
    // v6 (Phase 71): mcp_servers.origin — 'hub' rows are owned by the
    // roster seed (hub-authoritative, read-only to the agent); 'local'
    // rows are agent self-service (mcp_add) and survive re-seeds.
    // Existing rows predate self-service: every one of them came from
    // the boot seed, so mark them 'hub'.
    try {
        db.execute("ALTER TABLE mcp_servers ADD COLUMN origin TEXT NOT NULL DEFAULT 'local'");
        db.execute("UPDATE mcp_servers SET origin = 'hub'");
    } catch (...) {
        // Column already exists — fine.
    }
}

void ensure_schema(OmniNet::DB::Database& db)
{
    db.execute(kSchemaSql);

    // schema_version row. The constants here are integer literals — no
    // user input. Raw execute() is safe.
    int current_version = 0;
    auto row = db.queryOne("SELECT version FROM schema_version LIMIT 1");
    if (row.has_value() && !row->empty()) {
        try {
            current_version = std::stoi((*row)[0]);
        } catch (...) {
            current_version = 0;
        }
    } else {
        db.execute("INSERT INTO schema_version(version) VALUES (" +
                   std::to_string(kSchemaVersion) + ")");
        current_version = kSchemaVersion;
    }

    // Run any pending per-version migrations.
    if (current_version < 2) migrate_to_v2(db);
    if (current_version < 6) migrate_to_v6(db);

    // Update the stored version if it advanced.
    if (current_version != kSchemaVersion) {
        // SQLite's UPSERT pattern. Set to current version.
        db.execute("DELETE FROM schema_version");
        db.execute("INSERT INTO schema_version(version) VALUES (" +
                   std::to_string(kSchemaVersion) + ")");
    }
}

}  // anonymous namespace

// ============================================================================
// Prepared-statement helpers (§B1 fix)
// ============================================================================
//
// Every public method on SettingsStore that takes a string parameter
// routes through these helpers instead of concatenating into a SQL
// string. Bind accepts int, int, double, std::string, std::string_view
// — overloads on the argument type do the right thing.
//
// The fold expression `(stmt.bind(idx++, arg), ...)` expands left-to-right
// so idx increments cleanly across positions 1..N.
namespace {

template <typename... Args>
void bind_args(OmniNet::DB::Database::Statement& stmt, Args&&... args)
{
    int idx = 1;
    (stmt.bind(idx++, std::forward<Args>(args)), ...);
}

/// Execute a prepared statement (no result rows). Used for INSERT /
/// UPDATE / DELETE. Locks the per-path mutex and verifies that step()
/// finished with SQLITE_DONE rather than an error code.
template <typename... Args>
void exec_prepared(std::recursive_mutex& mu,
                   OmniNet::DB::Database& db,
                   const std::string& sql,
                   Args&&... args)
{
    std::lock_guard<std::recursive_mutex> lk(mu);
    auto stmt = db.prepare(sql);
    bind_args(stmt, std::forward<Args>(args)...);
    stmt.step();  // INSERT/UPDATE/DELETE — discard the "no row" return.
    throw_on_step_error(&db, SQLITE_DONE);
}

/// Query first row via a prepared statement.
template <typename... Args>
std::optional<std::vector<std::string>>
query_one_prepared(std::recursive_mutex& mu,
                   OmniNet::DB::Database& db,
                   const std::string& sql,
                   Args&&... args)
{
    std::lock_guard<std::recursive_mutex> lk(mu);
    auto stmt = db.prepare(sql);
    bind_args(stmt, std::forward<Args>(args)...);
    if (!stmt.step()) {
        throw_on_step_error(&db, SQLITE_DONE);
        return std::nullopt;
    }
    std::vector<std::string> row;
    for (int i = 0; i < stmt.columnCount(); ++i) {
        row.push_back(stmt.columnText(i));
    }
    return row;
}

/// Query all rows via a prepared statement.
std::vector<std::vector<std::string>>
query_all_prepared(std::recursive_mutex& mu,
                   OmniNet::DB::Database& db, const std::string& sql)
{
    std::lock_guard<std::recursive_mutex> lk(mu);
    std::vector<std::vector<std::string>> rows;
    auto stmt = db.prepare(sql);
    while (stmt.step()) {
        std::vector<std::string> row;
        for (int i = 0; i < stmt.columnCount(); ++i) {
            row.push_back(stmt.columnText(i));
        }
        rows.push_back(std::move(row));
    }
    throw_on_step_error(&db, SQLITE_DONE);
    return rows;
}

}  // anonymous namespace (prepared-statement helpers)

// ============================================================================
// Per-path singleton DB pool. One sqlite3 handle per unique db_path so
// a SettingsStore copy (or two for_home(home) calls) shares the same
// connection. Opens lazily on first use.
// ============================================================================
class DbPool
{
public:
    static DbPool& instance()
    {
        static DbPool p;
        return p;
    }

    OmniNet::DB::Database& get(const fs::path& path)
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = dbs_.find(path);
        // If the cached handle's file was removed out from under us,
        // drop the stale handle and reopen. (Real users stop hive-brain
        // before nuking the DB — but tests delete the file constantly.)
        if (it != dbs_.end() && !fs::exists(path)) {
            dbs_.erase(it);
            it = dbs_.end();
        }
        if (it == dbs_.end()) {
            // Open + migrate + store.
            fs::create_directories(path.parent_path());
            auto db = std::make_unique<OmniNet::DB::Database>();
            db->open(path.string());
            db->setBusyTimeout(std::chrono::milliseconds(5000));
            ensure_schema(*db);
            it = dbs_.emplace(path, std::move(db)).first;
        }
        return *it->second;
    }

private:
    std::mutex mu_;
    std::unordered_map<fs::path, std::unique_ptr<OmniNet::DB::Database>> dbs_;
};

// ============================================================================
// SettingsStore ctor
// ============================================================================

SettingsStore::SettingsStore(fs::path db_path) {
    path_  = std::move(db_path);
    mutex_ = mutex_for_path(path_);
    db_    = &DbPool::instance().get(path_);
}
// ============================================================================
// instance() / for_home()
// ============================================================================
fs::path default_db_path()
{
    // XDG_DATA_HOME/hive-brain/hive-agent.db (default
    // ~/.local/share/hive-brain/hive-agent.db) — matches the plan.
    fs::path dir = fs::path(Paths::global().user_data_root());
    fs::create_directories(dir);
    return dir / "hive-agent.db";
}

SettingsStore& SettingsStore::instance() {
    static SettingsStore store(default_db_path());
    return store;
}

SettingsStore SettingsStore::for_home(fs::path home) {
    fs::create_directories(home);
    return SettingsStore(home / "hive-agent.db");
}

// ============================================================================
// Read
// ============================================================================
std::string SettingsStore::get_string(std::string_view key, std::string_view def) const
{
    auto row = query_one_prepared(
        *mutex_,
        *db_,
        "SELECT value FROM kv_settings WHERE key = ?",
        std::string(key));
    if (!row.has_value()) return std::string(def);
    return row->empty() ? std::string(def) : (*row)[0];
}

bool SettingsStore::get_bool(std::string_view key, bool def) const
{
    auto v = get_string(key, "");
    if (v.empty()) return def;
    return v == "1" || v == "true" || v == "yes";
}

int SettingsStore::get_int(std::string_view key, int def) const
{
    auto v = get_string(key, "");
    if (v.empty()) return def;
    try { return std::stoi(v); } catch (...) { return def; }
}

// ============================================================================
// Write
// ============================================================================
void SettingsStore::set_string(std::string_view key, std::string_view value)
{
    exec_prepared(
        *mutex_,
        *db_,
        "INSERT INTO kv_settings(key, value) VALUES(?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
        std::string(key), std::string(value));
}

void SettingsStore::set_bool(std::string_view key, bool value)
{
    set_string(key, value ? "1" : "0");
}

void SettingsStore::set_int(std::string_view key, int value)
{
    set_string(key, std::to_string(value));
}

// ============================================================================
// Atomic
// ============================================================================
void SettingsStore::transaction(std::function<void(SettingsStore&)> fn)
{
    // OmniNet::DB::Database::transaction takes a no-arg lambda but our
    // API needs to pass `*this` so the callback can chain. Trampoline.
    std::lock_guard<std::recursive_mutex> lk(*mutex_);
    SettingsStore& self = *this;
    db_->transaction([&self, &fn]() { fn(self); });
}

// ============================================================================
// Introspection
// ============================================================================
fs::path SettingsStore::db_path() const noexcept { return path_; }

bool SettingsStore::has_data() const noexcept
{
    // §fix (2026-07-18): SQLite prepare/step can throw; this function is
    // noexcept, so an escaping exception would call std::terminate.
    try {
        std::lock_guard<std::recursive_mutex> lk(*mutex_);
        // Cheap kv_settings probe — one row, one column, no bindings.
        auto stmt = db_->prepare("SELECT 1 FROM kv_settings LIMIT 1");
        return stmt.step();
    } catch (...) {
        return false;
    }
}

// ============================================================================
// Per-session memory
std::string SettingsStore::get_session_memory(std::string_view session_id) const
{
    return get_string("mem." + std::string(session_id), "");
}

void SettingsStore::set_session_memory(std::string_view session_id, std::string_view json_blob)
{
    set_string("mem." + std::string(session_id), json_blob);
}

void SettingsStore::delete_session_memory(std::string_view session_id)
{
    exec_prepared(
        *mutex_,
        *db_,
        "DELETE FROM kv_settings WHERE key = ?",
        "mem." + std::string(session_id));
}

// Local MCP server registry
namespace {
SettingsStore::McpServer row_to_mcp(const std::vector<std::string>& r)
{
    // SELECT order: name, transport, command, args_json, env_json, url,
    //               bearer_token, description, enabled
    SettingsStore::McpServer s;
    if (r.size() < 9) return s;
    s.name         = r[0];
    if (r.size() >= 10 && !r[9].empty()) s.origin = r[9];
    s.transport    = r[1].empty() ? "stdio" : r[1];
    s.command      = r[2];
    s.url          = r[5];
    s.bearer_token = r[6];
    s.description  = r[7];
    s.enabled      = (r[8] == "1" || r[8] == "true");
    if (!r[3].empty()) {
        try {
            auto j = nlohmann::json::parse(r[3]);
            if (j.is_array()) {
                for (const auto& a : j) s.args.push_back(a.get<std::string>());
            }
        } catch (...) { /* leave empty */ }
    }
    if (!r[4].empty()) {
        try {
            auto j = nlohmann::json::parse(r[4]);
            if (j.is_object()) {
                for (auto it = j.begin(); it != j.end(); ++it) {
                    s.env[it.key()] = it.value().get<std::string>();
                }
            }
        } catch (...) { /* leave empty */ }
    }
    return s;
}
}  // anonymous namespace

std::optional<SettingsStore::McpServer> SettingsStore::get_mcp_server(std::string_view name) const
{
    auto row = query_one_prepared(
        *mutex_,
        *db_,
        "SELECT name, transport, command, args_json, env_json, url, "
        "bearer_token, description, enabled, origin FROM mcp_servers WHERE name = ?",
        std::string(name));
    if (!row.has_value()) return std::nullopt;
    return row_to_mcp(*row);
}

std::vector<SettingsStore::McpServer> SettingsStore::list_mcp_servers() const
{
    std::vector<McpServer> out;
    auto rows = query_all_prepared(
        *mutex_,
        *db_,
        "SELECT name, transport, command, args_json, env_json, url, "
        "bearer_token, description, enabled, origin FROM mcp_servers ORDER BY name");
    out.reserve(rows.size());
    for (const auto& row : rows) {
        out.push_back(row_to_mcp(row));
    }
    return out;
}

void SettingsStore::upsert_mcp_server(const McpServer& s)
{
    nlohmann::json args_j = s.args;
    nlohmann::json env_j  = s.env;
    exec_prepared(
        *mutex_,
        *db_,
        "INSERT INTO mcp_servers(name, transport, command, args_json, env_json, "
        "url, bearer_token, description, enabled, origin) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(name) DO UPDATE SET "
        "transport=excluded.transport, command=excluded.command, "
        "args_json=excluded.args_json, env_json=excluded.env_json, "
        "url=excluded.url, bearer_token=excluded.bearer_token, "
        "description=excluded.description, enabled=excluded.enabled, "
        "origin=excluded.origin",
        s.name, s.transport, s.command,
        args_j.dump(), env_j.dump(),
        s.url, s.bearer_token, s.description,
        static_cast<int>(s.enabled), s.origin);
}

void SettingsStore::delete_mcp_server(std::string_view name)
{
    exec_prepared(
        *mutex_,
        *db_,
        "DELETE FROM mcp_servers WHERE name = ?",
        std::string(name));
}

bool SettingsStore::has_mcp_servers() const noexcept
{
    // §fix (2026-07-18): SQLite prepare/step can throw; this function is
    // noexcept, so an escaping exception would call std::terminate.
    try {
        std::lock_guard<std::recursive_mutex> lk(*mutex_);
        auto stmt = db_->prepare("SELECT 1 FROM mcp_servers LIMIT 1");
        return stmt.step();
    } catch (...) {
        return false;
    }
}

} // namespace hive
