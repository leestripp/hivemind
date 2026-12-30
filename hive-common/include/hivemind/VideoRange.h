// ============================================================================
// Bounded random access to worker video attachments. See docs/api.md.
#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace hivemind::video {
inline constexpr int64_t kMaxBlock = 512 * 1024;

struct Range {
    int64_t offset;
    int64_t length;
};

inline std::optional<Range> parse_range(std::string_view value) {
    if (!value.starts_with("bytes=")) return {};
    value.remove_prefix(6);
    auto end = value.data() + value.size();
    int64_t first{}, last{};
    auto [dash, e1] = std::from_chars(value.data(), end, first);
    if (e1 != std::errc{} || first < 0 || dash == end || *dash != '-') return {};
    auto [pos, e2] = std::from_chars(dash + 1, end, last);
    if (e2 != std::errc{} || pos != end || last < first || last - first >= kMaxBlock) return {};
    return Range{first, last - first + 1};
}

// Only canonical promoted files: attachments/<thread>/<filename>.
inline std::string mime_type(std::string_view path) {
    if (!path.starts_with("attachments/") ||
        path.find_first_of(std::string{char(92), char(13), char(10), char(0)}) != path.npos) return {};
    path.remove_prefix(12);
    auto slash = path.find('/');
    if (slash == path.npos || slash == 0 || slash > 128 ||
        path.substr(0, slash).find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") != path.npos)
        return {};
    path.remove_prefix(slash + 1);
    auto dot = path.rfind('.');
    if (path.contains('/') || path.size() > 255 || dot == 0 || dot == path.npos) return {};
    std::string ext(path.substr(dot + 1));
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (ext == "mp4" || ext == "m4v") return "video/mp4";
    if (ext == "webm") return "video/webm";
    if (ext == "mov") return "video/quicktime";
    if (ext == "mkv") return "video/x-matroska";
    if (ext == "avi") return "video/x-msvideo";
    if (ext == "3gp") return "video/3gpp";
    return {};
}
} // namespace hivemind::video
