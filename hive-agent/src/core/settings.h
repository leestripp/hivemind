// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// §B2 fix (v0.5.1): OmniNet::DB::Database is now referenced directly in
// the class body (no pimpl), so the full type must be visible here.
#include <db/Database.h>

namespace hive {
class SettingsStore
{
public:
    /// Global default. Singleton. First call opens the DB lazily.
    /// Returns by reference because the underlying static is a true
    /// singleton — the address is stable for the process lifetime.
    static SettingsStore& instance();

    /// Per-agent settings root. Pass the same `home` and you get a handle
    /// that shares the same DbPool connection as any prior call with the
    /// same `home`. Pass a different `home` and you get a distinct DB under
    /// `<home>/hive-agent.db`.
    ///
    /// §B2 fix: returns by value (move-constructed from the internal
    /// temporary). The DbPool entry stays alive for the process duration;
    /// only the lightweight wrapper is destroyed when the returned value
    /// goes out of scope.
    static SettingsStore for_home(std::filesystem::path home);

    std::string get_string(std::string_view key, std::string_view def = "") const;
    bool        get_bool  (std::string_view key, bool              def = false) const;
    int         get_int   (std::string_view key, int               def = 0)     const;

    // -- Write --
    void set_string(std::string_view key, std::string_view value);
    void set_bool  (std::string_view key, bool              value);
    void set_int   (std::string_view key, int               value);

    // -- Atomic --
    void transaction(std::function<void(SettingsStore&)> fn);

    // -- Introspection --
    std::filesystem::path db_path() const noexcept;

    bool has_data() const noexcept;


    /// Get the persisted session-memory JSON for `session_id`. Empty if none.
    std::string get_session_memory(std::string_view session_id) const;

    /// Persist the session-memory JSON. Stores under "mem.<session_id>".
    void set_session_memory(std::string_view session_id, std::string_view json_blob);

    /// Drop the persisted session-memory for `session_id`.
    void delete_session_memory(std::string_view session_id);

    /// One MCP server config. Mirrors the McpServerConfig struct but lives
    /// in the public API so hosts can read/write the registry directly.
    struct McpServer
    {
        std::string name;
        std::string transport = "stdio";        // stdio | streamable-http
        std::string command;                    // stdio: executable
        std::vector<std::string> args;          // stdio: argv
        std::map<std::string, std::string> env; // stdio: env vars
        std::string url;                        // http: endpoint
        std::string bearer_token;               // http: Authorization header
        std::string description;
        bool enabled = true;
        // Phase 71: 'hub' = roster-seeded (hub-authoritative, read-only
        // to the agent's mcp_* tools); 'local' = agent self-service.
        std::string origin = "local";
    };

    /// Get one MCP server by name.
    std::optional<McpServer> get_mcp_server(std::string_view name) const;

    /// List all configured MCP servers.
    std::vector<McpServer> list_mcp_servers() const;

    /// Insert or replace one MCP server.
    void upsert_mcp_server(const McpServer& s);

    /// Delete one MCP server by name.
    void delete_mcp_server(std::string_view name);

    /// True if any MCP servers are registered.
    bool has_mcp_servers() const noexcept;

private:
    // §B2 fix (v0.5.1): Impl fields are now inlined directly into the class
    // (not pimpl'd). This makes SettingsStore copyable/movable so
    // for_home() can return by value without leaking.
    //
    // db_ is non-owning — the actual sqlite3 handle is owned by DbPool
    // (singleton-per-path). Multiple SettingsStore instances can share the
    // same db_ pointer safely because SQLite runs in serialized mode.
    //
    // §webui-model-edit: a shared recursive mutex is used to serialise all
    // prepared-statement access. Prepared statements do not acquire OmniNet's
    // internal database mutex, so without this two threads could step on the
    // same sqlite3 handle concurrently and silently lose writes.
    std::filesystem::path path_;
    OmniNet::DB::Database* db_ = nullptr;
    mutable std::shared_ptr<std::recursive_mutex> mutex_;

    explicit SettingsStore(std::filesystem::path db_path);
};

} // namespace hive
