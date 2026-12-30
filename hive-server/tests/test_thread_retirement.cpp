// Upgrade a real pre-refactor singleton alongside a normal chat.
#include "hivemind/ThreadStore.h"
#include <sqlite3.h>
#include <cassert>
#include <filesystem>
#include <unistd.h>

int main() {
    namespace fs = std::filesystem;
    const auto db = fs::temp_directory_path() / ("retirement-" + std::to_string(getpid()) + ".db");
    ThreadStore before(db);
    auto dm = before.create_thread("Teammate", "dm", {"a"});
    auto id = before.add_message(dm.id, "user", "", "keep");
    sqlite3* conn = nullptr;
    assert(sqlite3_open(db.c_str(), &conn) == SQLITE_OK);
    assert(
        sqlite3_exec(conn,
                     "INSERT INTO threads(id,title,kind,created_at) VALUES('user','Old','user','now');"
                     "INSERT INTO messages(id,thread_id,sender_kind,body,created_at)"
                     " VALUES('old','user','agent','history','now')",
                     nullptr, nullptr, nullptr) == SQLITE_OK);
    for (int i = 0; i < 2; ++i) {
        ThreadStore after(db);
        assert(after.list_threads().size() == 1 && !after.get_thread("user"));
        assert(after.get_message(id)->body == "keep" && !after.get_message("old"));
        sqlite3_stmt* st = nullptr;
        assert(sqlite3_prepare_v2(conn, "SELECT body FROM retired_messages", -1, &st, nullptr) ==
               SQLITE_OK);
        assert(sqlite3_step(st) == SQLITE_ROW);
        assert(std::string(reinterpret_cast<const char*>(sqlite3_column_text(st, 0))) == "history");
        assert(sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    sqlite3_close(conn);
    fs::remove(db);
}
