// ============================================================================
// Worker-side CLI reconciliation. See docs/hive-worker.md.
// ============================================================================
#pragma once
#include <filesystem>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <unordered_map>
#include <iostream>

namespace hwfleet {
/// Record acceptance before writing to the agent pipe. Never persist task inputs.
/// Only unacknowledged replies and recent dispatch receipts survive a restart.
class TaskJournal {
    using Json = nlohmann::json;
    using Path = std::filesystem::path;
    Path dir_;
    std::mutex mutex_;
    std::unordered_map<std::string, Json> active_;

    static bool valid(const std::string& id) {
        return id.size() == 40 && id.starts_with("cli-") &&
               id.find_first_not_of("0123456789abcdefABCDEF-", 4) == std::string::npos;
    }
    bool store(const std::string& id, const Json& data) {
        const auto tmp = dir_ / (id + ".tmp");
        std::ofstream out(tmp);
        out << data.dump();
        out.close();
        std::error_code ec;
        if (!out.fail()) {
            std::filesystem::rename(tmp, dir_ / id, ec);
            if (!ec)
                return true;
        }
        std::cerr << "worker: CLI receipt write failed\n";
        return false;
    }
    Json lookup(const std::string& id) {
        if (auto i = active_.find(id); i != active_.end())
            return i->second;
        if (!valid(id))
            return nullptr;
        std::ifstream in(dir_ / id);
        if (!in)
            return nullptr;
        auto row = Json::parse(in, nullptr, false);
        return row.is_object() ? row : Json(nullptr);
    }
    static Json failure(const std::string& agent, const std::string& id, const std::string& thread) {
        return {{"op", "task_result"},
                {"task", id},
                {"agent", agent},
                {"thread_id", thread},
                {"error_code", "outcome_unknown"},
                {"error", "Worker lost contact with this turn. Check the workspace before retrying."},
                {"body", ""}};
    }

  public:
    explicit TaskJournal(Path dir) : dir_(std::move(dir)) {
        namespace fs = std::filesystem;
        fs::create_directories(dir_);
        if (fs::is_symlink(dir_) || chmod(dir_.c_str(), 0700) != 0)
            throw std::runtime_error("cannot secure CLI receipt directory");
        for (auto& e : fs::directory_iterator(dir_)) {
            std::error_code ec;
            if (valid(e.path().filename()) &&
                fs::file_time_type::clock::now() - e.last_write_time(ec) > std::chrono::hours(24 * 7) &&
                !ec)
                fs::remove(e.path(), ec);
        }
    }
    /// A non-null response means the caller must NOT submit the prompt.
    Json begin(const Json& frame) {
        std::lock_guard lk(mutex_);
        auto id = frame.value("id", ""), agent = frame.value("agent_id", ""),
             thread = frame.value("thread_id", "");
        auto unknown = failure(agent, id, thread);
        if (!valid(id))
            return unknown;
        auto row = lookup(id);
        if (row.is_object() && row.value("agent", "") == agent && row.value("thread_id", "") == thread)
            return row;
        if (std::filesystem::exists(dir_ / id) || !store(id, unknown))
            return unknown;
        active_[id] = {{"op", "task_snapshot"}, {"task", id}, {"agent", agent},
                       {"thread_id", thread},   {"text", ""}, {"seq", 0},
                       {"stage", "dispatched"}};
        return nullptr;
    }
    bool record(Json& event) {
        std::lock_guard lk(mutex_);
        auto id = event.value("task", "");
        auto i = active_.find(id);
        if (i == active_.end() || i->second["agent"] != event.at("agent"))
            return false;
        auto& row = i->second;
        if (row["op"] == "task_result")
            return false;
        event["thread_id"] = row.at("thread_id");
        if (event["op"] == "task_result") {
            if (!event.value("error", "").empty() && !event.contains("error_code"))
                event["error_code"] = "outcome_unknown";
            row = event;
            store(id, row);
        } else if (event["op"] == "task_delta") {
            event["seq"] = row["seq"] = row["seq"].get<uint64_t>() + 1;
            auto& text = row["text"].get_ref<std::string&>();
            auto& delta = event["text"].get_ref<const std::string&>();
            size_t n = std::min(8192 - text.size(), delta.size());
            while (n && n < delta.size() && (delta[n] & 0xc0) == 0x80)
                --n;
            text.append(delta, 0, n);
        } else if (event["op"] == "task_ack")
            row["stage"] = event.at("stage");
        return true;
    }
    Json resume(const Json& req) {
        std::lock_guard lk(mutex_);
        auto id = req.value("task", ""), agent = req.value("agent_id", ""),
             thread = req.value("thread_id", "");
        auto row = lookup(id);
        if (!row.is_object() || row.value("agent", "") != agent ||
            (!thread.empty() && row.value("thread_id", "") != thread))
            return failure(agent, id, thread);
        return row;
    }
    void acknowledge(const Json& req) {
        std::lock_guard lk(mutex_);
        auto id = req.value("task", "");
        auto row = lookup(id);
        if (row.is_object() && row.value("op", "") == "task_result" &&
            row.at("agent") == req.at("agent_id")) {
            store(id, failure(row.at("agent"), id, row.at("thread_id")));
            active_.erase(id);
        }
    }
};
} // namespace hwfleet
