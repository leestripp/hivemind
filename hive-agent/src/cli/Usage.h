// ============================================================================
// Optional CLI telemetry. Provider responses and identity never leave the agent.
// ============================================================================
#pragma once
#include "AgentSession.h"
#include <cmath>
#include <ctime>
#include <optional>
#include <climits>

namespace hive::cli::usage {
inline std::optional<int> count(const Json& j, const char* key) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_number_integer() || *it < 0 || *it > INT_MAX)
        return {};
    return it->get<int>();
}

inline int64_t iso_epoch(const std::string& stamp) {
    std::tm t{};
    auto tail = strptime(stamp.c_str(), "%Y-%m-%dT%H:%M:%S", &t);
    if (!tail) return 0;
    if (*tail == '.') {
        ++tail;
        while (*tail >= '0' && *tail <= '9') ++tail;
    }
    tail = strptime(tail, "%z", &t);
    if (!tail || *tail) return 0;
    const auto offset = t.tm_gmtoff;
    return timegm(&t) - offset;
}

// Keep the last valid snapshot when a CLI omits limits or reports a
// different pool (e.g. Codex review credits). Zero remaining is meaningful.
inline void limits(Json& snapshot, const Json& windows, bool kimi) {
    if (!windows.is_object()) return;
    auto pool = field(windows, "limitId");
    if (!kimi && !pool.empty() && pool != "codex") return;
    Json rows = Json::array();
    for (std::string_view key : {"primary", "secondary", "limit5h", "limit7d", "monthCode", "monthTotal"}) {
        auto it = windows.find(key);
        if (it == windows.end() || !it->is_object()) continue;
        const auto& w = *it;
        auto used = w.find(kimi ? "usedRatio" : "usedPercent");
        if (used == w.end() || !used->is_number()) continue;
        double value = used->get<double>() * (kimi ? 100.0 : 1.0);
        if (!std::isfinite(value) || value < 0 || value > 100) continue;
        std::string label;
        int64_t reset = 0;
        if (kimi) {
            if (key == "limit5h") label = "5h";
            else if (key == "limit7d") label = "Weekly";
            else if (key == "monthCode") label = "Code/mo";
            else if (key == "monthTotal") label = "Monthly";
            else continue;
            reset = iso_epoch(field(w, "resetAt"));
        } else {
            if (key != "primary" && key != "secondary") continue;
            auto mins = count(w, "windowDurationMins").value_or(0);
            if (!mins) continue;
            if (mins == 10080) label = "Weekly";
            else if (mins % 1440 == 0) label = std::to_string(mins / 1440) + "d";
            else if (mins % 60 == 0) label = std::to_string(mins / 60) + "h";
            else label = std::to_string(mins) + "m";
            if (auto r = w.find("resetsAt"); r != w.end() && r->is_number_integer())
                reset = r->get<int64_t>();
        }
        if (reset < 0 || reset > 253402300799LL) continue;
        rows.push_back({{"label", label}, {"remaining", 100.0 - value}, {"reset_epoch", reset}});
    }
    if (!rows.empty() || windows.empty()) snapshot = std::move(rows);
}

inline Json rpc_sample(const Json& event, bool icarus) {
    Json sample = Json::object();
    if (icarus) {
        for (auto key : {"prompt_tokens", "completion_tokens", "total_tokens", "cached_tokens",
                         "max_context_size", "message_count", "response_tokens"})
            if (auto n = count(event, key)) sample[key] = *n;
        if (auto n = count(event, "cache_read")) sample["cached_tokens"] = *n;
        if (auto n = count(event, "iteration")) sample["iterations"] = *n;
        if (sample.contains("total_tokens") && (!sample.contains("response_tokens") ||
            sample.at("response_tokens") != sample.at("total_tokens")))
            sample["estimated"] = true;
    } else if (event.contains("tokenUsage")) {
        const auto& u = event.at("tokenUsage");
        if (!u.contains("last")) return sample;
        const auto& last = u.at("last");
        for (auto [from, to] : {std::pair{"inputTokens", "prompt_tokens"},
                                {"cachedInputTokens", "cached_tokens"},
                                {"outputTokens", "completion_tokens"}, {"totalTokens", "total_tokens"}})
            if (auto n = count(last, from)) sample[to] = *n;
        if (auto n = count(last, "totalTokens")) sample["response_tokens"] = *n;
        if (auto n = count(u, "modelContextWindow")) sample["max_context_size"] = *n;
    }
    return sample;
}

inline Json kimi_sample(const Json& turn) {
    const Json* usage = turn.contains("usage") ? &turn.at("usage") : nullptr;
    if (turn.contains("steps") && turn.at("steps").is_array())
        for (const auto& step : turn.at("steps"))
            if (step.contains("usage") && step.at("usage").is_object()) usage = &step.at("usage");
    Json sample = Json::object();
    if (!usage) return sample;
    const auto& u = *usage;
    const auto cache = count(u, "input_cache_read");
    auto input = count(u, "input_tokens"), output = count(u, "output_tokens");
    if (auto other = count(u, "input_other")) {
        int64_t sum = int64_t(*other) + cache.value_or(0) + count(u, "input_cache_creation").value_or(0);
        if (sum > INT_MAX) return sample;
        input = int(sum);
        output = count(u, "output");
    }
    auto total = count(u, "total_tokens");
    if (input && output && *input <= INT_MAX - *output) total = *input + *output;
    if (!total) return sample;
    if (cache) sample["cached_tokens"] = *cache;
    if (input) sample["prompt_tokens"] = *input;
    if (output) sample["completion_tokens"] = *output;
    sample["response_tokens"] = sample["total_tokens"] = *total;
    return sample;
}
} // namespace hive::cli::usage
