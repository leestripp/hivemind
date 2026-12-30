// SQLite settings persist across opens and roll back failed writes.
#include "core/settings.h"
#include <filesystem>
#include <cassert>
namespace fs = std::filesystem;
int main() {
    const auto dir = fs::temp_directory_path()/"hive-settings-test";
    fs::remove_all(dir);
    auto db = hive::SettingsStore::for_home(dir);
    assert(db.db_path() == dir/"hive-agent.db");
    assert(db.get_string("missing","fallback") == "fallback");
    const std::string key = "a'); DROP TABLE kv_settings; --";
    db.transaction([&](auto& tx){
        tx.set_string(key,"safe");
        tx.set_bool("enabled",true);
        tx.set_int("count",3);
    });
    try {
        db.transaction([&](auto& tx){
            tx.set_int("count",4);
            tx.set_string(key,"bad");
            throw std::runtime_error("abort");
        });
        assert(false);
    } catch (const std::runtime_error&) {}
    auto next = hive::SettingsStore::for_home(dir);
    assert(next.get_string(key)=="safe");
    assert(next.get_int("count")==3);
    assert(next.get_bool("enabled"));
    fs::remove_all(dir);
}
