// ============================================================================
// Shared CLI roster and transport contract. See docs/hive-worker.md.
// ============================================================================
#pragma once
#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace hivemind::cli {
using Json = nlohmann::json;
inline constexpr int kProtocol = 2;

inline Json engines() {
    return Json::array({"codex", "icarus", "kimi"});
}

inline bool supported(const Json& list, const std::string& engine) {
    return list.is_array() && std::find(list.begin(), list.end(), engine) != list.end();
}

inline bool active(const Json& profile) {
    return profile.is_object() && supported(engines(), profile.value("engine", ""));
}

/// Reject unknown keys, launcher arguments, paths and credentials on the wire.
inline Json profile(const Json& input) {
    if (!input.is_object())
        throw std::invalid_argument("cli must be an object");
    for (const auto& [key, v] : input.items()) {
        if (key == "features" && v.is_object())
            continue;
        if ((key != "engine" && key != "model" && key != "effort" && key != "approval" && key != "sandbox") || !v.is_string())
            throw std::invalid_argument("invalid cli field");
        const auto& s = v.get_ref<const std::string&>();
        if (s.size() > 256 || std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 32; }))
            throw std::invalid_argument("invalid cli value");
    }
    const auto engine = input.value("engine", "");
    if (!supported(engines(), engine))
        throw std::invalid_argument("unknown CLI engine");
    if (!input.value("effort", "").empty() && input.value("model", "").empty())
        throw std::invalid_argument("select a CLI model before setting effort");
    const auto approval = input.value("approval", engine == "kimi" ? "yolo" : engine == "icarus" ? "auto" : "never");
    if ((engine == "codex" && approval != "on-request" && approval != "never") ||
        (engine == "icarus" && approval != "ask" && approval != "auto") ||
        (engine == "kimi" && approval != "manual" && approval != "auto" && approval != "yolo"))
        throw std::invalid_argument("unsupported CLI approval policy");
    const auto sandbox = input.value("sandbox", "workspace-write");
    if ((engine != "codex" && input.contains("sandbox")) ||
        (sandbox != "read-only" && sandbox != "workspace-write" && sandbox != "danger-full-access"))
        throw std::invalid_argument("unsupported CLI sandbox");
    const auto features = input.value("features", Json::object());
    for (const auto& [name, mode] : features.items()) {
        if (name != "personal_memory" && name != "brain" && name != "web_search" && name != "skills" &&
            name != "browser" && name != "secrets")
            throw std::invalid_argument("unknown CLI feature");
        if (mode == "auto" || mode == "hive" || mode == "off")
            continue;
        if (mode == "native" && ((name == "personal_memory" && engine != "kimi") ||
                                 (name == "web_search" && engine != "icarus") || name == "skills"))
            continue;
        throw std::invalid_argument("unsupported provider for " + name);
    }
    Json result = {{"engine", engine},
            {"model", input.value("model", "")},
            {"effort", input.value("effort", "")},
            {"features", features}};
    if (input.contains("approval")) result["approval"] = approval;
    if (input.contains("sandbox")) result["sandbox"] = sandbox;
    return result;
}

inline Json resolved(const Json& cli) {
    auto features = cli.at("features");
    // Native search is separate from shared notes, skill discovery and URL fetch.
    if (features.value("web_search", "auto") == "auto") {
        const auto engine = cli.at("engine").get<std::string>();
        features["web_search"] = (engine == "codex" || engine == "kimi") ? "native" : "hive";
    }
    for (const auto* key : {"personal_memory", "brain", "skills", "browser", "secrets"})
        if (features.value(key, "auto") == "auto")
            features[key] = "hive";
    return features;
}
} // namespace hivemind::cli
