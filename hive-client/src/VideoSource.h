// ============================================================================
// Seekable, memory-only video input for playbin. See docs/client.md.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <list>
#include <string>
#include <vector>

namespace hive {
struct VideoBlock {
    std::string tag;
    std::vector<uint8_t> bytes;
};

/** Reads on the decoder thread. Cancellation never waits for the HTTP timeout. */
class VideoSource {
public:
    using Fetch = std::function<VideoBlock(int64_t, int64_t, const std::string&)>;
    VideoSource(int64_t size, Fetch fetch) : size_(size), fetch_(std::move(fetch)) {}
    int64_t size() const { return size_; }
    void cancel() { cancelled_ = true; }
    int64_t received() const { return received_; }
    bool cancelled() const { return cancelled_; }
    std::vector<uint8_t> read(int64_t at, int64_t length);
private:
    int64_t size_;
    Fetch fetch_;
    std::atomic<int64_t> received_{0};
    std::atomic<bool> cancelled_{false};
    std::string tag_;
    std::list<std::pair<int64_t, std::vector<uint8_t>>> blocks_;
};
} // namespace hive
