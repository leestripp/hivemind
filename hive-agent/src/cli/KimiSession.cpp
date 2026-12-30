// ============================================================================
// Kimi Code's local KAP server. See docs/hive-worker.md.
// ============================================================================
#include "Transport.h"
#include "Usage.h"
#include <http/HttpClient.h>
#include <fstream>
#include <map>
#include <algorithm>

namespace hive::cli {
class KimiSession final : public Driver {
    std::string origin_, token_, base_;
    fs::path profile_;
    std::map<std::string,std::string> default_efforts_;
    bool put_ = false;
    Json request(std::string path, Json body = nullptr, std::string verb = "POST") {
        OmniNet::HTTP::ClientRequest rq;
        rq.method(body.is_null() ? "GET" : verb)
            .url(origin_ + "/api/v1" + path)
            .header("Authorization", "Bearer " + token_)
            .header("Content-Type", "application/json");
        if (!body.is_null())
            rq.body(body.dump());
        OmniNet::HTTP::ClientConfig config;
        config.follow_redirects = false;
        config.request_timeout = (path == "/oauth/usage" || path == "/config") ? 2s : path.ends_with(":wait") ? 4s : 15s;
        config.connect_timeout = 2s;
        auto r = OmniNet::HTTP::Client::get_instance().send_blocking(rq, config);
        if (!r)
            throw Error("connection_lost", "Kimi server unavailable");
        auto j = Json::parse(r->body(), nullptr, false);
        if (r->statusCode() < 200 || r->statusCode() >= 300 || !j.is_object() ||
            j.value("code", -1) != 0 || !j.contains("data"))
            failure(std::to_string(r->statusCode()) + " " + field(j, "msg"));
        return j.at("data");
    }
    void read_limits() {
        try {
            auto data = request("/oauth/usage");
            if (field(data, "kind") == "ok") {
                usage::limits(windows_, data.at("quota").at("usages"), true);
                publish_usage();
            }
        } catch (const Error&) {
            // KAP supports non-subscription providers without OAuth quotas.
        } catch (const Json::exception&) {}
    }
    void configure() {
        // Private ephemeral configuration. Session data and login stay in
        // this runtime account's persistent Kimi home.
        const auto home = options_.home / ".kimi-code";
        profile_ = fs::path(options_.socket).parent_path() / "kimi";
        fs::create_directories(profile_ / "agents");
        for (auto name : {"database", "sessions", "locks", "file-history", "workspace-trust"})
            fs::create_directories(home / name);
        for (auto name : {"config.toml", "credentials", "oauth", "region", "device_id", "skills",
                          "database", "sessions", "locks", "file-history", "workspace-trust"})
            if (fs::exists(home / name))
                fs::create_symlink(home / name, profile_ / name);
        Json server{{"command", options_.relay.string()},
                    {"args", {"--desktop-mcp", options_.socket}},
                    {"deferred", false}};
        std::ofstream mcp(profile_ / "mcp.json"), agent(profile_ / "agents/hivemind.md");
        mcp << Json{{"mcpServers", {{"hivemind", server}}}}.dump();
        agent << "---\nname: hivemind\ndescription: HiveMind teammate\n";
        if (features_["web_search"] != "native")
            agent << "disallowedTools: [WebSearch]\n";
        agent << "---\n$" << "{base_prompt}\n\n" << options_.instructions << "\n";
        mcp.close();
        agent.close();
        if (!mcp || !agent)
            throw Error("invalid_profile", "Cannot write private Kimi profile");
    }
    void open(std::string id) {
        check_cancel();
        Json config{{"permission_mode", options_.profile.value("approval","yolo")}};
        if (!model_.empty())
            config["model"] = model_;
        if (!effort_.empty())
            config["thinking"] = effort_;
        bool resume = !id.empty();
        if (!resume) {
            config["profile"] = "hivemind";
            auto created = request("/sessions", {{"workspace_root", options_.workspace.string()},
                                                 {"agent_config", config}});
            id = field(created, "id");
        }
        if (!valid_id(id))
            throw Error("session_mismatch", "Invalid Kimi session");
        base_ = "/sessions/" + id;
        auto info = request(base_);
        if (!resume && !field(info, "model").empty()) effective_model_ = field(info, "model");
        validate(field(info, "cwd"), field(info, "id"), id);
        if (field(info, "activity") != "idle")
            throw Error("session_busy", "Kimi session is busy");
        if (resume) {
            // KAP patches preserve omitted values. Resolve defaults from
            // this CLI so clearing an override also clears the live session.
            const auto selected = model_.empty() ? effective_model_ : model_;
            if (!selected.empty()) config["model"] = selected;
            if (auto it = default_efforts_.find(selected);
                effort_.empty() && it != default_efforts_.end())
                config["thinking"] = it->second;
            request(base_ + "/profile", {{"agent_config", config}});
        }
    }
    Json turns(long long after) {
        Json rows = Json::array();
        long long before = -1;
        for (int n = 0; n < 100; ++n) {
            auto page = request(base_ + "/agents/main/turns?page_size=10" +
                                (before < 0 ? "" : "&before_ordinal=" + std::to_string(before)));
            long long first = -1;
            for (auto& row : page.at("turns")) {
                auto ordinal = row.at("ordinal").get<long long>();
                if (first < 0 || first > ordinal)
                    first = ordinal;
                if (ordinal > after)
                    rows.push_back(std::move(row));
            }
            if (!page.value("has_more", false) || first <= after + 1) {
                std::sort(rows.begin(), rows.end(),
                          [](auto& a, auto& b) { return a.at("ordinal") < b.at("ordinal"); });
                return rows;
            }
            if (before >= 0 && first >= before)
                break;
            before = first;
        }
        throw Error("protocol_error", "Invalid Kimi turn cursor");
    }

  public:
    using Driver::Driver;
    ~KimiSession() override {
        shutdown();
        std::error_code ec;
        if (!profile_.empty())
            fs::remove_all(profile_, ec);
    }
    void start() override {
        configure();
        child_.start(options_, {"web", "--json", "--host", "127.0.0.1", "--port", "0"},
                     profile_.string());
        auto hello = child_.next(Clock::now() + 25s, [this] { check_cancel(); });
        child_.drain();
        origin_ = field(hello, "origin");
        token_ = field(hello, "token");
        auto version = field(hello, "kimi_agent_protocol_version");
        constexpr std::string_view prefix = "http://127.0.0.1:";
        if (!origin_.starts_with(prefix) || origin_.size() <= prefix.size() ||
            origin_.size() > prefix.size() + 5 ||
            origin_.find_first_not_of("0123456789", prefix.size()) != std::string::npos ||
            std::stoi(origin_.substr(prefix.size())) < 1 ||
            std::stoi(origin_.substr(prefix.size())) > 65535 || token_.empty() ||
            token_.find_first_of("\r\n\0", 0, 3) != std::string::npos || !version.starts_with("1."))
            throw Error("protocol_error", "Invalid Kimi startup or KAP version");
        capabilities_["kap"] = version;
        auto meta = request("/meta");
        put_ = meta.value("capabilities", Json::object()).value("prompt_submit_ack", false);
    }
    Json list_models() override {
        Json result = Json::array();
        auto models = request("/models");
        if (models.at("items").empty())
            throw Error("auth_required", "Configure a Kimi account or provider in the agent home");
        for (auto& m : models.at("items")) {
            const auto id = field(m, "model");
            if (m.contains("default_effort") && m.at("default_effort").is_string())
                default_efforts_[id] = field(m, "default_effort");
            result.push_back({{"id", id}, {"levels", m.value("support_efforts", Json::array())}});
        }
        if (model_.empty()) {
            // The session may omit its inherited model. Only publish a
            // default that actually occurs in the public model catalog.
            try {
                auto selected = field(request("/config"), "default_model");
                for (const auto& row : result)
                    if (field(row, "id") == selected) effective_model_ = selected;
            } catch (const Error&) {
            } catch (const Json::exception&) {}
        }
        read_limits();
        return result;
    }
    std::string open_session() override {
        open("");
        return session_;
    }
    void resume_session(const std::string& id) override {
        open(id);
    }
    std::string send_message(const std::string& task, const std::string& text) override {
        if (!valid_id(task))
            throw Error("protocol_error", "Invalid Kimi task identifier");
        reporting_ = true;
        auto refresh = Clock::now() + 60s;
        usage_ = Json::object();
        long long cursor = -1;
        auto previous = request(base_ + "/agents/main/turns?page_size=1");
        for (auto& t : previous.at("turns"))
            cursor = std::max(cursor, t.at("ordinal").get<long long>());
        check_cancel();
        Json body{{"content", Json::array({{{"type", "text"}, {"text", text}}})}};
        if (!put_)
            body["prompt_id"] = task;
        auto ack = request(base_ + "/prompts" + (put_ ? "/" + task : ""), body, put_ ? "PUT" : "POST");
        if (put_ ? !ack.value("submitted", false)
                 : (field(ack, "status") != "running" && field(ack, "status") != "queued"))
            throw Error("prompt_rejected", "Kimi rejected the prompt");
        event("started");
        std::map<std::string, std::string> seen;
        std::string final;
        bool observed = false, stopping = false;
        auto deadline = Clock::now() + 45s;
        for (;;) {
            if (!cancelled_ && Clock::now() >= refresh) {
                read_limits();
                refresh = Clock::now() + 60s;
            }
            if (cancelled_ && !stopping) {
                stopping = true;
                deadline = Clock::now() + 5s;
                request(base_ + ":cancel", {{"include_background", false}});
            }
            if ((stopping || !observed) && Clock::now() > deadline)
                throw Error(stopping ? "cancelled" : "timeout", "Kimi turn acknowledgement timed out");
            auto state = request(base_ + ":wait", {{"timeout_ms", 200}});
            if (!stopping) for (auto& interaction : state.at("pending_interactions")) {
                auto id = field(interaction,"interaction_id");
                if (!valid_id(id) || field(interaction,"session_id") != session_ ||
                    field(interaction,"kind") != "approval")
                    throw Error("interaction_required","Unsupported Kimi interaction");
                const auto& r = interaction.at("request");
                auto detail = field(r,"tool_name") + " " + field(r,"action");
                if (r.contains("tool_input_display")) detail += "\n" + r.at("tool_input_display").dump();
                bool ok = options_.approve && options_.approve(detail);
                request(base_ + "/interactions/" + id,
                        {{"kind","approval"},{"decision",ok?"approved":"rejected"}});
            }
            if (!stopping && field(state.at("session"), "activity") != "idle") {
                auto [request_id, guidance] = take_steer();
                if (!request_id.empty()) {
                    try {
                        request(base_ + "/steer",
                                {{"prompt_id", request_id},
                                 {"content", Json::array({{{"type", "text"}, {"text", guidance}}})}});
                        steer_result(true);
                    } catch (const Error&) {
                        steer_result(false);
                    }
                }
            }
            bool active = false;
            for (auto& turn : turns(cursor)) {
                observed = true;
                active = field(turn, "status") == "running" || field(turn, "continuation") == "turn";
                auto sample = usage::kimi_sample(turn);
                if (!sample.empty()) {
                    usage_ = std::move(sample);
                    publish_usage();
                }
                for (auto& item : turn.at("items")) {
                    auto& last = seen[item.at("item_id").get<std::string>()];
                    if (field(item, "type") == "assistant_message") {
                        auto part = field(item, "text");
                        if (part.starts_with(last) && part.size() > last.size())
                            event("delta", part.substr(last.size()));
                        if (!part.empty())
                            final = part;
                        last = std::move(part);
                    } else if (field(item, "type") == "tool_call") {
                        if (last.empty()) {
                            event("tool_call", field(item, "name"));
                            last = "running";
                            final.clear();
                        }
                        if (last != "done" && field(item, "status") == "ended") {
                            event("tool_result", field(item, "name"));
                            last = "done";
                        }
                    }
                }
                if (field(turn, "status") == "ended")
                    cursor = turn.at("ordinal");
            }
            const auto& info = state.at("session");
            if (active || field(info, "activity") != "idle")
                continue;
            check_cancel();
            if (!observed)
                continue;
            auto outcome = field(info, "last_turn_outcome");
            if (outcome != "completed")
                failure(outcome);
            steer_result(false);
            read_limits();
            return final;
        }
    }
};
std::unique_ptr<AgentSession> kimi_session(Options options) {
    return std::make_unique<KimiSession>(std::move(options));
}
} // namespace hive::cli
