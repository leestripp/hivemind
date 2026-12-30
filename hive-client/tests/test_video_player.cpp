// ============================================================================
// Cache checks by default. An optional silent MP4 exercises GTK playback under Xvfb.
#include "GstVideoPlayer.h"
#include "../src/ApiClient.h"
#include <gtkmm.h>
#include <cassert>
#include <fstream>
#include <thread>
#include <filesystem>
#include <iostream>

int main(int argc, char** argv) {
    using namespace hive;
    constexpr int64_t block = 524288;
    int reads = 0;
    VideoSource cache(block + 3, [&](int64_t at, int64_t n, const std::string& tag) {
        assert(tag == (reads++ ? "1" : ""));
        return VideoBlock{"1", std::vector<uint8_t>(n, at ? 7 : 3)};
    });
    assert(cache.read(block-1, 5) == std::vector<uint8_t>({3,7,7,7}));
    assert(cache.read(0, 1).front() == 3 && reads == 2);
    assert(cache.read(block+3, 1).empty());
    cache.cancel();
    assert(cache.read(0, 4).empty());
    if (argc < 2) return 0;

    auto app = Gtk::Application::create();
    app->register_application();
    GstVideoPlayer player;
    assert(player.available());
    const std::string path = argv[1];
    const auto size = std::filesystem::file_size(path);
    std::atomic<int64_t> received = 0;
    auto source = std::make_shared<VideoSource>(size,
        [&](int64_t at, int64_t count, const std::string&) {
            std::ifstream file(path, std::ios::binary);
            std::vector<uint8_t> bytes(count);
            file.seekg(at).read(reinterpret_cast<char*>(bytes.data()), count);
            assert(file);
            received += count;
            return VideoBlock{"1",std::move(bytes)};
        });
    if (argc == 3) {
        auto settings = nlohmann::json::parse(std::ifstream(argv[2]));
        ApiClient api(settings.at("server"));
        api.set_api_key(settings.at("api_key"));
        source = api.video_source(settings.at("attachment"));
    }
    auto wait = [&](int ms) {
        for (int i = 0; i < 1000; ++i) {
            while (g_main_context_iteration(nullptr, FALSE)) {}
            if (player.position_ms() >= ms) return;
            assert(player.last_error().empty());
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        assert(false && "playback did not advance");
    };
    player.play(source);
    wait(400);
    std::cout << "at first frame " << source->received() << "/" << size << std::endl;
    assert(source->received() > 0 && source->received() < static_cast<int64_t>(size));
    player.toggle_pause();
    player.seek(10);
    player.toggle_pause();
    wait(9800);
    std::cout << "seek position " << player.position_ms() << std::endl;
    player.stop();
    assert(source->cancelled());
}
