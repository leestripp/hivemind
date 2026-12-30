// Explicit homes isolate settings from each other and the process singleton.
#include "core/settings.h"
#include <filesystem>
#include <cassert>
int main() {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path()/"hive-home-isolation";
    fs::remove_all(tmp);
    auto& global = hive::SettingsStore::instance();
    assert(&global == &hive::SettingsStore::instance());
    auto a = hive::SettingsStore::for_home(tmp/"a");
    auto b = hive::SettingsStore::for_home(tmp/"b");
    assert(a.db_path() != global.db_path());
    a.set_string("option","a");
    assert(b.get_string("option").empty());
    assert(hive::SettingsStore::for_home(tmp/"a").get_string("option")=="a");
    fs::remove_all(tmp);
}
