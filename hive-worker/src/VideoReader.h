// ============================================================================
// Range reads use a pinned descriptor and never traverse a symlink in attachments.
#pragma once

#include "hivemind/VideoRange.h"
#include "crypto/Crypto.h"
#include <filesystem>
#include <fcntl.h>
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <unistd.h>

namespace hivemind::video {
inline nlohmann::json read_block(const std::filesystem::path& root, const nlohmann::json& req) {
    using json = nlohmann::json;
    auto error = [](int code) { return json{{"status", code}}; };
    const auto path = req.value("path", "");
    const auto offset = req.value("offset", int64_t{-1});
    const auto count = req.value("length", int64_t{0});
    if (mime_type(path).empty() || offset < 0 || count <= 0 || count > kMaxBlock)
        return error(400);

    struct Handle {
        int fd;
        ~Handle() { if (fd >= 0) ::close(fd); }
    };
    Handle dir{::open(root.c_str(), O_DIRECTORY | O_CLOEXEC | O_RDONLY)};
    if (dir.fd < 0) return error(404);
    for (const auto& part : std::filesystem::path(path).parent_path()) {
        const int next = ::openat(dir.fd, part.c_str(), O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC | O_RDONLY);
        if (next < 0) return error(404);
        ::close(dir.fd);
        dir.fd = next;
    }
    Handle file{::openat(dir.fd, std::filesystem::path(path).filename().c_str(),
                         O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | O_RDONLY)};
    struct stat st{};
    if (file.fd < 0 || fstat(file.fd, &st) || !S_ISREG(st.st_mode)) return error(404);
    const auto tag = [](const struct stat& s) {
        return std::to_string(s.st_ino) + "-" + std::to_string(s.st_size) + "-" +
               std::to_string(s.st_ctim.tv_sec) + "-" + std::to_string(s.st_ctim.tv_nsec);
    };
    const auto version = tag(st);
    const auto expected = req.value("version", "");
    if (!expected.empty() && version != expected) return error(412);
    if (offset >= st.st_size) return {{"status", 416}, {"size", st.st_size}};
    std::vector<uint8_t> block(std::min<int64_t>(count, st.st_size - offset));
    for (size_t used = 0; used < block.size();) {
        auto n = ::pread(file.fd, block.data() + used, block.size() - used, offset + used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return error(412);
        used += n;
    }
    if (fstat(file.fd, &st) || tag(st) != version) return error(412);
    return {{"status",206},{"size",st.st_size},{"version",version},
            {"data",OmniNet::Crypto::base64Encode(block)}};
}
} // namespace hivemind::video
