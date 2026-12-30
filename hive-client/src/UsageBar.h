// ============================================================================
// GTK conversation footer. The hub supplies session counters and account windows.
// ============================================================================
#pragma once
#include <glibmm/markup.h>
#include <nlohmann/json.hpp>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace hive {
struct UsageBar {
    std::string markup, detail;

    static std::string compact(int n) {
        if (n < 1000) return std::to_string(n);
        std::ostringstream s;
        s << std::fixed << std::setprecision(n < 10000 ? 1 : 0) << n / 1000.0 << "k";
        return s.str();
    }
    static std::string percent(double n) {
        if (n > 0 && n < 1) return "<1";
        if (n > 99 && n < 100) return ">99";
        return std::to_string(std::lround(n));
    }
    void add(const nlohmann::json& agent, std::time_t now) {
        using J = nlohmann::json;
        const auto status = agent.value("cli_status", J::object());
        if (!status.is_object() || !status.contains("usage") ||
            !status.at("usage").is_object() || agent.value("state","") == "offline") return;
        const auto& u = status.at("usage");
        auto escape = [](const std::string& s) { return Glib::Markup::escape_text(s).raw(); };
        auto name = agent.value("name", "");
        auto model = u.value("model", "");
        if (model.empty()) model = status.value("engine", "");
        std::string row = "<b>" + escape(name) + "</b>  " + escape(model);
        std::string tip = name + " · " + model;
        auto counter = [&](const char* key, const char* label) {
            if (!u.contains(key) || !u[key].is_number_integer()) return;
            int n = u.at(key);
            if (n < 0) return;
            row += std::string("  ·  ") + label + " " + compact(n);
            tip += std::string("\n") + label + " " + std::to_string(n);
        };
        counter("response_tokens", "Tokens");
        int total = u.value("total_tokens", -1), cap = u.value("max_context_size", 0);
        if (total >= 0 && cap > 0) {
            bool estimate = u.value("estimated", false);
            row += "  ·  Context " + std::string(estimate ? "~" : "") +
                   escape(percent(total * 100.0 / cap)) + "%";
            tip += std::string(estimate ? "\nEstimated context " : "\nContext ") +
                   std::to_string(total) + " of " + std::to_string(cap);
        }
        counter("cached_tokens", "Cached");
        for (const auto& w : u.value("allowances", J::array())) {
            if (!w.is_object() || status.value("engine", "") == "icarus") continue;
            auto reset = w.value("reset_epoch", int64_t{});
            double left = w.value("remaining", -1.0);
            if (left < 0 || left > 100 || (reset && reset <= now)) continue;
            auto label = w.value("label", "");
            const char* color = left < 20 ? "#db515b" : left <= 50 ? "#cc8b22" : "#2aab80";
            row += "  ·  <span foreground=\"" + std::string(color) + "\"><b>" + escape(label) +
                   " " + escape(percent(left)) + "% left</b></span>";
            std::ostringstream line;
            line << "\n" << label << " · " << std::fixed << std::setprecision(2) << left << "% left";
            std::tm local{};
            std::time_t stamp = reset;
            if (reset && localtime_r(&stamp, &local)) {
                auto mins = (reset - now + 59) / 60;
                line << " · Resets " << std::put_time(&local, "%a %d %b %H:%M %Z") << " (in ";
                if (mins >= 1440) line << mins / 1440 << "d ";
                if (mins >= 60) line << (mins / 60) % 24 << "h ";
                line << mins % 60 << "m)";
            }
            tip += line.str();
        }
        if (!markup.empty()) { markup += "\n"; detail += "\n\n"; }
        markup += row;
        detail += tip;
    }
};
} // namespace hive
