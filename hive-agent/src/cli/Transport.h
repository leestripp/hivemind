// ============================================================================
// Linux child transport for the local app servers. See docs/hive-worker.md.
// ============================================================================
#pragma once
#include "AgentSession.h"
#include <chrono>
#include <thread>
#include <mutex>

namespace hive::cli {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr size_t kLimit = 16 * 1024 * 1024;
void send_line(int fd, const Json& frame);
Json read_line(int fd, std::string& buffer, Clock::time_point deadline,
               const std::function<void()>& tick = {});

/** A private process group, with no inherited worker or grant descriptors. */
class Child {
    int fd_ = -1;
    pid_t pid_ = -1;
    std::string buffer_;
    std::jthread drain_;

  public:
    Child() = default;
    Child(const Child&) = delete;
    ~Child() {
        stop();
    }
    void start(const Options& options, std::vector<std::string> args,
               const std::string& kimi_home = {});
    void stop() noexcept;
    void drain();
    void send(const Json& frame) {
        send_line(fd_, frame);
    }
    Json next(Clock::time_point deadline, const std::function<void()>& tick = {}) {
        return read_line(fd_, buffer_, deadline, tick);
    }
};

class Driver : public AgentSession {
  protected:
    Options options_;
    Child child_;
    std::string session_, engine_, model_, effort_;
    Json features_, usage_ = Json::object(), capabilities_;
    // Account windows outlive individual token samples. Only the token
    // sample is returned by get_usage() for permanent reply history.
    Json windows_ = Json::array(), published_;
    std::string effective_model_;
    bool reporting_ = false;
    Json snapshot() const {
        Json result = usage_;
        result["model"] = effective_model_.empty() ? model_ : effective_model_;
        result["allowances"] = windows_;
        return result;
    }
    void publish_usage() {
        if (!reporting_ || !options_.event) return;
        auto next = snapshot();
        if (published_ == next) return;
        published_ = next;
        options_.event({{"kind", "usage"}, {"usage", std::move(next)}});
    }
    std::atomic<bool> cancelled_{false};
    void event(std::string kind, std::string text = {}) {
        if (options_.event)
            options_.event({{"kind", kind}, {"text", text}});
    }
    std::mutex steer_mutex_;
    std::string steer_id_, guidance_;
    std::pair<std::string, std::string> take_steer() {
        std::lock_guard lk(steer_mutex_);
        if (guidance_.empty())
            return {};
        std::string text;
        text.swap(guidance_);
        return {steer_id_, std::move(text)};
    }
    void steer_result(bool accepted) {
        std::string id;
        {
            std::lock_guard lk(steer_mutex_);
            id.swap(steer_id_);
            guidance_.clear();
        }
        if (!id.empty())
            options_.event({{"kind", "steer_result"}, {"id", id}, {"accepted", accepted}});
    }
    void check_cancel() const {
        if (cancelled_)
            throw Error("cancelled", "Turn cancelled");
    }
    void validate(const std::string& cwd, const std::string& actual, const std::string& requested);

  public:
    explicit Driver(Options options);
    bool steer(std::string request, std::string text) override {
        std::lock_guard lk(steer_mutex_);
        if (cancelled_ || !steer_id_.empty() || request.empty() || text.empty())
            return false;
        steer_id_ = std::move(request);
        guidance_ = std::move(text);
        return true;
    }
    void interrupt() noexcept override {
        cancelled_ = true;
    }
    Json get_usage() const override {
        return usage_;
    }
    Json capabilities() const override {
        auto report = capabilities_;
        report["usage"] = snapshot();
        return report;
    }
    void shutdown() noexcept override {
        child_.stop();
    }
};
std::unique_ptr<AgentSession> kimi_session(Options options);
} // namespace hive::cli
