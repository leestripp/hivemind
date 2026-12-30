// ============================================================================
// See docs/api.md for the bounded range contract.
#include "VideoSource.h"
#include "hivemind/VideoRange.h"
#include <future>
#include <thread>

namespace hive {
std::vector<uint8_t> VideoSource::read(int64_t at, int64_t length) {
    using hivemind::video::kMaxBlock;
    if (at < 0 || at >= size_ || length <= 0) return {};
    length = std::min({length, size_ - at, kMaxBlock});
    std::vector<uint8_t> result;
    result.reserve(length);
    while (length > 0 && !cancelled_) {
        const auto start = at / kMaxBlock * kMaxBlock;
        auto it = std::find_if(blocks_.begin(), blocks_.end(),
                               [&](auto& b) { return b.first == start; });
        if (it == blocks_.end()) {
            const auto n = std::min(kMaxBlock, size_ - start);
            std::packaged_task<VideoBlock()> job([fetch = fetch_, tag = tag_, start, n] {
                return fetch(start, n, tag);
            });
            auto future = job.get_future();
            std::thread(std::move(job)).detach();
            while (future.wait_for(std::chrono::milliseconds(25)) != std::future_status::ready)
                if (cancelled_) return {};
            auto block = future.get();
            if (std::ssize(block.bytes) != n || block.tag.empty() ||
                (!tag_.empty() && tag_ != block.tag))
                throw std::runtime_error("Video changed during playback");
            received_ += n;
            tag_ = block.tag;
            if (blocks_.size() >= 4) blocks_.pop_back();
            blocks_.emplace_front(start, std::move(block.bytes));
        } else {
            blocks_.splice(blocks_.begin(), blocks_, it);
        }
        auto& bytes = blocks_.front().second;
        auto skip = at - start;
        auto take = std::min<int64_t>(length, std::ssize(bytes) - skip);
        result.insert(result.end(), bytes.begin() + skip, bytes.begin() + skip + take);
        at += take;
        length -= take;
    }
    return result;
}
} // namespace hive
