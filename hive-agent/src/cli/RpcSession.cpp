// ============================================================================
// Codex and Icarus v1 use distinct dialects of line-delimited RPC.
// See docs/hive-worker.md. No native task can originate outside HiveMind.
// ============================================================================
#include "Transport.h"
#include "Usage.h"
#include "core/ReplyAccumulator.h"
#include <sys/stat.h>

namespace hive::cli {
class RpcSession final : public Driver {
    int id_ = 0;
    bool icarus_;
    std::string turn_;
    ReplyAccumulator output_;
    std::string last_item_, final_;
    std::unordered_map<std::string, std::string> items_;
    Clock::time_point stop_deadline_ = Clock::time_point::max();

    int steering_ = 0, limits_request_ = 0;
    Clock::time_point next_limits_{};
    void control() {
        if (!cancelled_) {
            if (!icarus_ && !turn_.empty() && Clock::now() >= next_limits_) {
                // Let rate-limit replies interleave with normal turn events.
                next_limits_ = Clock::now() + 60s;
                limits_request_ = ++id_;
                child_.send({{"id", limits_request_}, {"method", "account/rateLimits/read"},
                             {"params", {{"excludeResetCreditDetails", true}}}});
            }
            if (turn_.empty() || steering_)
                return;
            auto [id, text] = take_steer();
            if (id.empty())
                return;
            steering_ = ++id_;
            child_.send({{"id", steering_},
                         {"method", "turn/steer"},
                         {"params",
                          {{"threadId", session_},
                           {"expectedTurnId", turn_},
                           {"input", Json::array({{{"type", "text"}, {"text", text}}})}}}});
            return;
        }
        if (turn_.empty())
            check_cancel();
        if (stop_deadline_ == Clock::time_point::max()) {
            child_.send({{"id", ++id_},
                         {"method", "turn/interrupt"},
                         {"params", {{"threadId", session_}, {"turnId", turn_}}}});
            stop_deadline_ = Clock::now() + 4s;
        }
        if (Clock::now() > stop_deadline_)
            check_cancel();
    }
    Json receive(Clock::time_point end) {
        auto frame = child_.next(end, [this] { control(); });
        const auto method = field(frame, "method");
        if (frame.contains("id") && !method.empty()) {
            if (method == "item/commandExecution/requestApproval" ||
                method == "item/fileChange/requestApproval") {
                const auto& p = frame.at("params");
                const bool ask = options_.profile.value("approval","") == (icarus_ ? "ask" : "on-request");
                const auto action = method == "item/fileChange/requestApproval"
                    ? "Allow file changes: " + field(p,"grantRoot") + " " + field(p,"reason")
                    : field(p,"command");
                bool ok = ask && !turn_.empty() && field(p,"turnId") == turn_ &&
                    field(p,"threadId") == session_ && options_.approve && options_.approve(action);
                child_.send({{"id",frame.at("id")},{"result",{{"decision",ok?"accept":"decline"}}}});
                return Json::object();
            }
            child_.send(
                {{"id", frame["id"]},
                 {"error", {{"code", -32601}, {"message", "Interactive operation unavailable"}}}});
            throw Error("interaction_required", "CLI requires interactive input");
        }
        if (limits_request_ && frame.contains("id") && frame.at("id") == limits_request_) {
            limits_request_ = 0;
            if (frame.contains("result") && frame.at("result").contains("rateLimits")) {
                usage::limits(windows_, frame.at("result").at("rateLimits"), false);
                publish_usage();
            }
        }
        if (!icarus_ && method == "account/rateLimits/updated") {
            const auto& p = frame["params"];
            if (p.contains("rateLimits")) {
                usage::limits(windows_, p.at("rateLimits"), false);
                publish_usage();
            }
        }
        if (method == "icarus/catalog" && icarus_) {
            Json names = Json::array();
            for (const auto& t : frame.at("params").at("tools"))
                names.push_back(field(t, "name"));
            capabilities_["tools"] = names;
        }
        return frame;
    }
    Json request(const std::string& method, Json params, std::chrono::seconds timeout = 40s) {
        check_cancel();
        int id = ++id_;
        child_.send({{"method", method}, {"id", id}, {"params", std::move(params)}});
        const auto end = Clock::now() + timeout;
        for (;;) {
            auto f = receive(end);
            if (!f.contains("id") || f.at("id") != id)
                continue;
            if (f.contains("error") && !f["error"].is_null())
                failure(field(f["error"], "message"));
            if (!f["result"].is_object())
                throw Error("protocol_error", "Missing server result");
            return f.at("result");
        }
    }
    void open(const std::string& id) {
        Json params{{"cwd", options_.workspace.string()}};
        if (!model_.empty())
            params["model"] = model_;
        if (icarus_) {
            if (!valid_id(options_.agent_id) || options_.agent_id.size() > 50)
                throw Error("invalid_profile", "Invalid Icarus namespace");
            auto branch = "fork-hive-" + options_.agent_id;
            if (!id.empty() && id != branch)
                throw Error("session_mismatch", "Wrong Icarus branch");
            auto parent = options_.workspace / ".daedalus";
            auto path = parent / ("daedalus-" + branch);
            if (fs::is_symlink(parent) || fs::is_symlink(path))
                throw Error("session_mismatch", "Invalid Icarus namespace path");
            fs::create_directories(parent);
            bool created = fs::create_directory(path);
            struct stat st{};
            if (lstat(path.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
                (!id.empty() && created))
                throw Error("session_unavailable", "Icarus state missing or owned by another user");
            params["branch"] = branch;
            params["systemPrompt"] = options_.instructions;
            params["autoApprove"] = options_.profile.value("approval","auto") == "auto";
            params["desktopMcpSocket"] = options_.socket;
            params["mcp"] = false; // the session MCP is independent of global servers
            params["disabledTools"] = {"create_goal", "update_goal", "schedule_task", "set_status"};
            if (features_["skills"] != "native")
                for (auto key : {"discover_skills", "load_skill", "get_active_skills", "search_skills",
                                 "deactivate_skill", "get_skill_context"})
                    params["disabledTools"].push_back(key);
            if (features_["personal_memory"] != "native")
                for (auto key : {"remember", "forget", "memories", "memory_stats"})
                    params["disabledTools"].push_back(key);
            if (!effort_.empty())
                params["thinking"] = effort_;
        } else {
            params["developerInstructions"] = options_.instructions;
            params["approvalPolicy"] = options_.profile.value("approval","never");
            params["sandbox"] = options_.profile.value("sandbox","workspace-write");
            if (!id.empty()) {
                auto r = request("thread/read", {{"threadId", id}, {"includeTurns", false}});
                auto& thread = r.at("thread");
                validate(field(thread, "cwd"), field(thread, "id"), id);
                params["threadId"] = id;
            }
        }
        auto result = request(id.empty() || icarus_ ? "thread/start" : "thread/resume", params);
        if (!icarus_) {
            const auto sandbox = params.at("sandbox");
            const auto expected = sandbox == "workspace-write" ? "workspaceWrite" :
                                  sandbox == "read-only" ? "readOnly" : "dangerFullAccess";
            if (field(result.at("sandbox"), "type") != expected)
                throw Error("policy_mismatch", "Codex did not confirm sandbox");
        }
        if (auto reported = field(result, "model"); !reported.empty()) effective_model_ = reported;
        validate(field(result, "cwd"), field(result.at("thread"), "id"), icarus_ ? "workspace" : id);
    }
    // Protocol 1 reuses one itemId across every LLM iteration, even
    // before and after a steer. Its history endpoint requires an unopened
    // server. Read only this branch, and never replay a previous answer.
    std::string steered_answer() {
        Child reader;
        reader.start(options_, {"app-server"});
        auto deadline = Clock::now() + 10s;
        reader.send({{"id", 1}, {"method", "initialize"}, {"params", Json::object()}});
        reader.next(deadline);
        // The write-through history worker may still be flushing.
        for (int id = 2; id < 17; ++id) {
            reader.send({{"id", id},
                         {"method", "icarus/history"},
                         {"params",
                          {{"cwd", options_.workspace.string()},
                           {"branch", "fork-hive-" + options_.agent_id}}}});
            auto snapshot = reader.next(deadline);
            auto& entries = snapshot.at("result").at("entries");
            while (!entries.empty() && field(entries.back(), "role") == "system")
                entries.erase(entries.end() - 1);
            if (entries.is_array() && !entries.empty()) {
                const auto& last = entries.back();
                auto answer = field(last, "content");
                if (field(last, "role") == "assistant" && !answer.empty() &&
                    output_.user_output().ends_with(answer))
                    return answer;
            }
            std::this_thread::sleep_for(100ms);
        }
        throw Error("outcome_unknown", "Could not confirm the final Icarus reply after steering");
    }
    void read_limits() {
        // A missing account endpoint is normal for some login modes.
        try {
            auto r = request("account/rateLimits/read", {{"excludeResetCreditDetails", true}}, 2s);
            if (r.contains("rateLimits")) usage::limits(windows_, r.at("rateLimits"), false);
        } catch (const Error&) {}
    }

  public:
    explicit RpcSession(Options o) : Driver(std::move(o)), icarus_(engine_ == "icarus") {}
    void start() override {
        std::vector<std::string> args{"app-server"};
        if (!icarus_) {
            fs::create_directories(options_.home / ".codex");
            auto config = "mcp_servers.hivemind={command=" + Json(options_.relay.string()).dump() +
                          ",args=[\"--desktop-mcp\"," + Json(options_.socket).dump() +
                          "],required=true}";
            args.insert(args.end(), {"-c", config});
            auto value = features_["personal_memory"] == "native" ? "true" : "false";
            for (auto key :
                 {"features.memories", "memories.generate_memories", "memories.use_memories"})
                args.insert(args.end(), {"-c", std::string(key) + "=" + value});
            if (features_["web_search"] != "native")
                args.insert(args.end(), {"-c", "web_search=\"disabled\""});
        }
        child_.start(options_, args);
        auto r = request("initialize", {{"clientInfo", {{"name", "hivemind"}, {"version", "2"}}}});
        if (icarus_ && r.value("protocolVersion", 0) != 1)
            throw Error("protocol_error", "Icarus protocol 1 required");
        capabilities_["version"] = field(r, "userAgent").substr(0, 100);
        child_.send({{"method", "initialized"}, {"params", Json::object()}});
        if (!icarus_) {
            auto auth = request("account/read", {{"refreshToken", false}});
            if (auth.value("requiresOpenaiAuth", false) && auth["account"].is_null())
                throw Error("auth_required", "Sign in to Codex in the agent home");
            read_limits();
            next_limits_ = Clock::now() + 60s;
        }
    }
    Json list_models() override {
        Json params = Json::object(), models = Json::array();
        for (int page = 0; page < 50; ++page) {
            auto r = request("model/list", params);
            for (auto& m : r.at("data")) {
                if (model_.empty() && m.contains("isDefault") && m.at("isDefault") == true)
                    effective_model_ = field(m, "id");
                Json levels = Json::array();
                if (m.contains("supportedReasoningEfforts"))
                    for (const auto& level : m.at("supportedReasoningEfforts"))
                        levels.push_back(field(level, "reasoningEffort"));
                models.push_back({{"id", field(m, "id")}, {"levels", levels}});
            }
            auto cursor = field(r, "nextCursor");
            if (cursor.empty())
                return models;
            params["cursor"] = cursor;
        }
        throw Error("protocol_error", "Too many model pages");
    }
    std::string open_session() override {
        open("");
        return icarus_ ? "fork-hive-" + options_.agent_id : session_;
    }
    void resume_session(const std::string& id) override {
        open(id);
    }
    std::string send_message(const std::string&, const std::string& text) override {
        reporting_ = true;
        usage_ = Json::object();
        items_.clear();
        final_.clear();
        last_item_.clear();
        output_.begin();
        turn_.clear();
        Json p{{"threadId", session_}, {"input", Json::array({{{"type", "text"}, {"text", text}}})}};
        if (!icarus_ && !effort_.empty())
            p["effort"] = effort_;
        auto result = request("turn/start", p);
        turn_ = field(result.at("turn"), "id");
        if (turn_.empty())
            throw Error("protocol_error", "Missing turn ID");
        event("started");
        bool steered = false;
        std::string cause;
        for (;;) {
            auto f = receive(Clock::time_point::max());
            auto method = field(f, "method");
            if (method.empty()) {
                if (steering_ && f.contains("id") && f["id"] == steering_) {
                    steering_ = 0;
                    bool accepted = field(f["result"], "turnId") == turn_;
                    steered |= accepted;
                    steer_result(accepted);
                }
                continue;
            }
            auto& e = f["params"];
            if (field(e, "threadId") != session_)
                continue;
            auto tid = field(e, "turnId");
            if (tid.empty() && e.contains("turn"))
                tid = field(e.at("turn"), "id");
            if (tid != turn_)
                continue;
            if (method == "turn/completed") {
                const auto& t = e.at("turn");
                auto status = field(t, "status");
                if (cancelled_ || status == "interrupted")
                    throw Error("cancelled", "Turn cancelled");
                if (status != "completed")
                    failure(t.contains("error") ? field(t.at("error"), "message") : cause);
                turn_.clear();
                steering_ = 0;
                steer_result(false);
                if (icarus_ && steered && final_.empty())
                    return steered_answer();
                return final_.empty() ? output_.user_output() : final_;
            }
            if (method == "error") {
                cause = field(e["error"], "message");
                continue;
            }
            if (method == (icarus_ ? "icarus/stats" : "thread/tokenUsage/updated")) {
                auto sample = usage::rpc_sample(e, icarus_);
                if (!sample.empty()) {
                    usage_ = std::move(sample);
                    publish_usage();
                }
                continue;
            }
            if (method == "item/agentMessage/delta") {
                const auto key = field(e, "itemId");
                auto delta = field(e, "delta");
                if (!last_item_.empty() && key != last_item_)
                    output_.on_tool_call("boundary", {});
                last_item_ = key;
                if (items_[key].size() + delta.size() > kLimit)
                    throw Error("protocol_error", "CLI reply too large");
                items_[key] += delta;
                output_.append_assistant(delta);
                event("delta", delta);
            } else if (method == "item/completed" || method == "item/started") {
                auto& item = e.at("item");
                auto type = field(item, "type");
                if (type == "agentMessage" && method == "item/completed") {
                    auto text = field(item, "text");
                    auto& old = items_[field(item, "id")];
                    if (text.starts_with(old) && text.size() > old.size())
                        event("delta", text.substr(old.size()));
                    old = text;
                    if (field(item, "phase") != "commentary" && !text.empty())
                        final_ = text;
                } else if (type == "tool" || type == "commandExecution" || type == "mcpToolCall" ||
                           type == "fileChange") {
                    auto tool = field(item, "name");
                    if (tool.empty())
                        tool = type;
                    if (method == "item/started") {
                        output_.on_tool_call(tool, Json::object());
                        final_.clear();
                        event("tool_call", tool);
                    } else {
                        if (item.contains("result") && item["result"].is_object())
                            output_.on_tool_result(tool, item["result"]);
                        event("tool_result", tool);
                    }
                }
            }
        }
    }
};
std::unique_ptr<AgentSession> make_session(Options options) {
    if (options.profile.at("engine") == "kimi")
        return kimi_session(std::move(options));
    return std::make_unique<RpcSession>(std::move(options));
}
} // namespace hive::cli
