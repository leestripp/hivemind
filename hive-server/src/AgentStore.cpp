// =============================================================================
// src/AgentStore.cpp — roster persistence (HiveMind 2.0, Plan.md Phase 1)
// =============================================================================
#include "hivemind/DbUtil.h"
#include "hivemind/AgentStore.h"
#include "hivemind/CliProfile.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {
using hivemind::db::uuid_v4;
using hivemind::db::iso_now;
using hivemind::db::bind_text;
using hivemind::db::col_text;
inline void exec_sql(sqlite3* db, const char* sql) {
    hivemind::db::exec_sql(db, sql, "AgentStore");
}










RosterAgent row_to_agent(sqlite3_stmt* st) {
    RosterAgent a;
    auto col = [&](int i) {
        const auto* p = sqlite3_column_text(st, i);
        return p ? reinterpret_cast<const char*>(p) : "";
    };
    a.id             = col(0);
    a.name           = col(1);
    a.role           = col(2);
    a.workspace_mode = col(3);
    if (a.workspace_mode == "host") a.workspace_mode = "shared";  // legacy normalize
    a.container_id   = col(4);
    a.created_at     = col(5);
    a.updated_at     = col(6);
    a.avatar         = col(7);
    a.worker         = col(8);
    if (a.worker.empty()) a.worker = "local";
    a.mcp_servers    = col(9);
    if (a.mcp_servers.empty()) a.mcp_servers = "[]";
    a.type           = col(10);   // Phase 35
    a.memory         = col(11);   // Phase 69
    a.cpus           = sqlite3_column_double(st, 12);  // Phase 69
    a.host_agent     = sqlite3_column_int(st, 13) != 0;  // Phase 72
    a.host_tcp_ports = hivemind::host_tcp_ports_from_db(col(14));
    auto raw = nlohmann::json::parse(col(15));
    if (!raw.empty()) a.cli = hivemind::cli::profile(raw);
    return a;
}

constexpr const char* kSelectCols =
    "SELECT id, name, role, workspace_mode, container_id,"
    "       created_at, updated_at, avatar, worker,"
    "       mcp_servers, type, memory, cpus, host_agent,"
    "       host_tcp_ports, cli FROM agents";

} // namespace

AgentStore::AgentStore() {
    db_path_ = fs::path{std::getenv("HOME") ? std::getenv("HOME") : "."}
             / ".local" / "share" / "hivemind" / "agents.db";
    fs::create_directories(db_path_.parent_path());
    ensure_schema();
}

AgentStore::AgentStore(fs::path db) : db_path_(std::move(db)) {
    fs::create_directories(db_path_.parent_path());
    ensure_schema();
}

AgentStore::~AgentStore() = default;

fs::path AgentStore::agents_base_dir() {
    return fs::path{std::getenv("HOME") ? std::getenv("HOME") : "."}
         / ".local" / "share" / "hivemind" / "agents";
}

sqlite3* AgentStore::open_conn() {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path_.string().c_str(), &db) != SQLITE_OK) {
        std::string msg = db ? sqlite3_errmsg(db) : "out of memory";
        if (db) sqlite3_close(db);
        throw std::runtime_error("AgentStore open failed: " + msg);
    }
    // Wait up to 5s on a contended write lock instead of
    // failing instantly — concurrent POSTs (phone notification
    // catch-up bursts) otherwise 500 with "database is locked".
    sqlite3_busy_timeout(db, 5000);
    return db;
}

void AgentStore::ensure_schema() {
    sqlite3* db = open_conn();
    exec_sql(db,
        "CREATE TABLE IF NOT EXISTS agents ("
        "  id TEXT PRIMARY KEY,"
        "  name TEXT NOT NULL UNIQUE,"
        "  role TEXT NOT NULL DEFAULT '',"
        "  workspace_mode TEXT NOT NULL DEFAULT 'shared',"
        "  container_id TEXT NOT NULL DEFAULT '',"
        "  created_at TEXT NOT NULL,"
        "  updated_at TEXT NOT NULL"
        ")");
    // Legacy approval data is inert; retained only for non-destructive upgrades.
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN require_approval"
                     " INTEGER NOT NULL DEFAULT 0",
                 nullptr, nullptr, nullptr);
    // avatar picker (2026-08-24): chosen avatar id; "" = auto palette hash.
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN avatar"
                     " TEXT NOT NULL DEFAULT ''",
                 nullptr, nullptr, nullptr);
    // Phase 30 (2026-08-26): which hive-worker runs this agent's container;
    // "local" = the server's own podman.
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN mcp_servers"
                     " TEXT NOT NULL DEFAULT '[]'", nullptr, nullptr, nullptr);
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN worker"
                     " TEXT NOT NULL DEFAULT 'local'",
                 nullptr, nullptr, nullptr);
    // Phase 35 (2026-09-01): agent type — "" = standard, "gpu" = GPU
    // workhorse. The worker maps type -> image + device flags.
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN type"
                     " TEXT NOT NULL DEFAULT ''",
                 nullptr, nullptr, nullptr);
    // Phase 69 (2026-09-30): per-agent container resources. memory is a
    // podman size string ("4g", "1536m"; "" = worker default), cpus a
    // core count (0 = worker default). Caps, not reservations.
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN memory"
                     " TEXT NOT NULL DEFAULT ''",
                 nullptr, nullptr, nullptr);
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN cpus"
                     " REAL NOT NULL DEFAULT 0",
                 nullptr, nullptr, nullptr);
    // Phase 72 (2026-10-12): host agent — bare-metal on the worker as
    // user hivex-<name> with sudo, no sandbox; default is a container agent.
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN host_agent"
                     " INTEGER NOT NULL DEFAULT 0",
                 nullptr, nullptr, nullptr);
    // Container-only host TCP allowlist. Missing legacy rows default to []:
    // upgrading the hub never opens host-loopback access by itself.
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN host_tcp_ports"
                     " TEXT NOT NULL DEFAULT '[]'",
                 nullptr, nullptr, nullptr);
    sqlite3_exec(db, "ALTER TABLE agents ADD COLUMN cli TEXT NOT NULL DEFAULT '{}'",
                 nullptr, nullptr, nullptr);
    sqlite3_close(db);
}

RosterAgent AgentStore::create_agent(const std::string& name,
                                     const std::string& role,
                                     const std::string& workspace_mode,
                                     const std::string& avatar,
                                     const std::string& worker,
                                     const std::string& type,
                                     const std::string& memory,
                                     double cpus,
                                     bool host_agent,
                                     hivemind::HostTcpPorts host_tcp_ports, nlohmann::json cli) {
    cli = hivemind::cli::profile(cli);
    if (name.empty())
        throw std::invalid_argument("agent name must not be empty");
    if (get_agent_by_name(name))
        throw std::invalid_argument("an agent named '" + name + "' already exists");

    RosterAgent a;
    a.id             = uuid_v4();
    a.name           = name;
    a.role           = role;
    a.workspace_mode = (workspace_mode.empty() || workspace_mode == "host")
                           ? "shared" : workspace_mode;
    a.avatar         = avatar;
    a.worker         = worker.empty() ? "local" : worker;   // Phase 30
    a.type           = type;                                    // Phase 35
    a.memory         = memory;                                  // Phase 69
    a.cpus           = cpus > 0 ? cpus : 0;                     // Phase 69
    a.cli = std::move(cli);
    a.host_agent     = host_agent;                              // Phase 72
    a.host_tcp_ports = hivemind::normalize_host_tcp_ports(std::move(host_tcp_ports));
    a.created_at     = iso_now();
    a.updated_at     = a.created_at;

    sqlite3* db = open_conn();
    sqlite3_stmt* st = nullptr;
    const char* sql =
        "INSERT INTO agents (id, name, role, workspace_mode,"
        "                   container_id, created_at, updated_at,"
        "                   avatar, worker, type, memory, cpus,"
        "                   host_agent, host_tcp_ports, cli)"
        " VALUES (?,?,?,?,'',?,?,?,?,?,?,?,?,?,?)";
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) {
        std::string msg = sqlite3_errmsg(db);
        sqlite3_close(db);
        throw std::runtime_error("AgentStore insert prepare failed: " + msg);
    }
    bind_text(st, 1, a.id);
    bind_text(st, 2, a.name);
    bind_text(st, 3, a.role);
    bind_text(st, 4, a.workspace_mode);
    bind_text(st, 5, a.created_at);
    bind_text(st, 6, a.updated_at);
    bind_text(st, 7, a.avatar);
    bind_text(st, 8, a.worker);
    bind_text(st, 9, a.type);
    bind_text(st, 10, a.memory);
    sqlite3_bind_double(st, 11, a.cpus);
    sqlite3_bind_int(st, 12, a.host_agent ? 1 : 0);
    bind_text(st, 13, hivemind::host_tcp_ports_dump(a.host_tcp_ports));
    bind_text(st, 14, a.cli.dump());
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    sqlite3_close(db);
    if (!ok) throw std::runtime_error("AgentStore insert failed");
    return a;
}

std::optional<RosterAgent> AgentStore::get_agent(const std::string& id) {
    sqlite3* db = open_conn();
    sqlite3_stmt* st = nullptr;
    std::string sql = std::string{kSelectCols} + " WHERE id = ?";
    std::optional<RosterAgent> out;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
        bind_text(st, 1, id);
        if (sqlite3_step(st) == SQLITE_ROW) out = row_to_agent(st);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

std::optional<RosterAgent> AgentStore::get_agent_by_name(const std::string& name) {
    sqlite3* db = open_conn();
    sqlite3_stmt* st = nullptr;
    std::string sql = std::string{kSelectCols} + " WHERE name = ?";
    std::optional<RosterAgent> out;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
        bind_text(st, 1, name);
        if (sqlite3_step(st) == SQLITE_ROW) out = row_to_agent(st);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

std::vector<RosterAgent> AgentStore::list_agents() {
    sqlite3* db = open_conn();
    sqlite3_stmt* st = nullptr;
    std::string sql = std::string{kSelectCols} + " ORDER BY created_at ASC";
    std::vector<RosterAgent> out;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) out.push_back(row_to_agent(st));
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

RosterAgent AgentStore::update_agent(const std::string& id,
                                     const std::string& name,
                                     const std::string& role,
                                     const std::string& workspace_mode,
                                     const std::string& avatar,
                                     const std::string& worker,
                                     const std::string& mcp_servers,
                                     const std::string& type,
                                     const std::string& memory,
                                     double cpus,
                                     int host_agent,
                                     std::optional<hivemind::HostTcpPorts> host_tcp_ports,
                                     std::optional<nlohmann::json> cli) {
    if (cli) cli = hivemind::cli::profile(*cli);
    auto existing = get_agent(id);
    if (!existing)
        throw std::invalid_argument("agent not found: " + id);
    if (name.empty())
        throw std::invalid_argument("agent name must not be empty");
    if (auto clash = get_agent_by_name(name); clash && clash->id != id)
        throw std::invalid_argument("an agent named '" + name + "' already exists");

    std::string now = iso_now();
    sqlite3* db = open_conn();
    sqlite3_stmt* st = nullptr;
    const char* sql =
        "UPDATE agents SET name=?, role=?, workspace_mode=?,"
        " updated_at=?, avatar=?,"
        " worker = CASE WHEN ? = '' THEN worker ELSE ? END,"
        " mcp_servers = CASE WHEN ? = '' THEN mcp_servers ELSE ? END,"
        // Phase 35: "" = keep current, "default" = explicit clear to standard
        " type = CASE WHEN ? = '' THEN type WHEN ? = 'default' THEN '' ELSE ? END,"
        // Phase 69: memory same contract as type; cpus < 0 = keep,
        // 0 = reset to the worker default.
        " memory = CASE WHEN ? = '' THEN memory WHEN ? = 'default' THEN '' ELSE ? END,"
        " cpus = CASE WHEN ? < 0 THEN cpus ELSE ? END,"
        // Phase 72: -1 = keep current, 0/1 = set.
        " host_agent = CASE WHEN ? < 0 THEN host_agent ELSE ? END,"
        // nullopt = keep; an explicit empty array revokes every grant.
        " host_tcp_ports = CASE WHEN ? IS NULL THEN host_tcp_ports ELSE ? END,"
        " cli = COALESCE(?,cli)"
        " WHERE id=?";
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) {
        std::string msg = sqlite3_errmsg(db);
        sqlite3_close(db);
        throw std::runtime_error("AgentStore update prepare failed: " + msg);
    }
    bind_text(st, 1, name);
    bind_text(st, 2, role);
    bind_text(st, 3, (workspace_mode.empty() || workspace_mode == "host")
                         ? "shared" : workspace_mode);
    bind_text(st, 4, now);
    bind_text(st, 5, avatar);
    bind_text(st, 6, worker);
    bind_text(st, 7, worker);
    bind_text(st, 8, mcp_servers);
    bind_text(st, 9, mcp_servers);
    bind_text(st, 10, type);
    bind_text(st, 11, type);
    bind_text(st, 12, type);
    bind_text(st, 13, memory);
    bind_text(st, 14, memory);
    bind_text(st, 15, memory);
    sqlite3_bind_double(st, 16, cpus);
    sqlite3_bind_double(st, 17, cpus);
    sqlite3_bind_int(st, 18, host_agent);
    sqlite3_bind_int(st, 19, host_agent);
    const std::string rendered_ports = host_tcp_ports
        ? hivemind::host_tcp_ports_dump(
              hivemind::normalize_host_tcp_ports(*host_tcp_ports))
        : "";
    if (host_tcp_ports) bind_text(st, 20, rendered_ports);
    else                sqlite3_bind_null(st, 20);
    bind_text(st, 21, rendered_ports);
    if (cli) bind_text(st, 22, cli->dump());
    else sqlite3_bind_null(st, 22);
    bind_text(st, 23, id);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    sqlite3_close(db);
    if (!ok) throw std::runtime_error("AgentStore update failed");

    auto updated = get_agent(id);
    return *updated;
}

bool AgentStore::delete_agent(const std::string& id) {
    sqlite3* db = open_conn();
    sqlite3_stmt* st = nullptr;
    const char* sql = "DELETE FROM agents WHERE id = ?";
    bool ok = false;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK) {
        bind_text(st, 1, id);
        ok = sqlite3_step(st) == SQLITE_DONE && sqlite3_changes(db) > 0;
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return ok;
}

nlohmann::json agent_directory_json(const std::vector<RosterAgent>& agents) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& a : agents)
        arr.push_back({{"id", a.id},
                       {"name", a.name},
                       {"worker", a.worker}});
    return arr;
}
