// ============================================================================
// docs/api.md: range validation, sparse large file, revisions and confinement.
#include "VideoReader.h"
#include <cassert>
#include <fstream>

int main() {
    namespace fs = std::filesystem;
    using namespace hivemind::video;
    using nlohmann::json;
    assert(parse_range("bytes=5-5")->length == 1);
    assert(parse_range("bytes=0-524287")->length == kMaxBlock);
    for (auto bad : {"", "bytes=0-524288", "bytes=1-", "bytes=1-0", "bytes=-1",
                     "bytes=0-1,3-4", "bytes=0-99999999999999999999"})
        assert(!parse_range(bad));
    const auto dir = fs::temp_directory_path() / ("hive-range-" + std::to_string(getpid()));
    fs::create_directories(dir / "attachments/t");
    const auto file = dir / "attachments/t/a.MP4";
    constexpr int64_t start = 3LL << 30;
    std::ofstream(file, std::ios::binary).seekp(start) << "end";
    json req{{"path","attachments/t/a.MP4"},{"offset",start},{"length",25}};
    auto first = read_block(dir, req);
    assert(first["status"] == 206 && first["data"] == "ZW5k" && first["size"] == start + 3);
    req["version"] = first["version"];
    req["offset"] = start + 3;
    assert(read_block(dir, req)["status"] == 416);
    req["offset"] = 0;
    assert(read_block(dir, req)["status"] == 206);
    std::ofstream(file, std::ios::app) << "x";
    assert(read_block(dir, req)["status"] == 412);
    req.erase("version");
    fs::create_symlink(file, dir / "attachments/t/link.mp4");
    fs::create_directory_symlink(dir / "attachments/t", dir / "attachments/fake");
    for (auto bad : {"attachments/t/link.mp4","attachments/fake/a.MP4", "attachments/../a.mp4",
                     "attachments/t/a.txt", "private/file.mp4", "/etc/a.mp4", "attachments/t/sub/a.mp4"}) {
        req["path"] = bad;
        assert(read_block(dir, req)["status"] != 206);
    }
    fs::remove_all(dir);
}
