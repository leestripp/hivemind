// ============================================================================
// One owner drives a persistent CLI. interrupt() may run on the NDJSON reader.
// See docs/hive-worker.md and plan.md.
// ============================================================================
#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace hive::cli {
using Json = nlohmann::json;
namespace fs = std::filesystem;
struct Error : std::runtime_error {
    std::string code;
    Error(std::string key, const char* safe_message)
        : std::runtime_error(safe_message), code(std::move(key)) {}
};

struct Options {
    fs::path executable, workspace, home, relay;
    std::string socket, instructions, agent_id;
    Json profile;
    std::function<void(const Json&)> event;
    std::function<bool(std::string)> approve;
};

/** Native IDs remain private to the supervisor. One send is one Hive task. */
class AgentSession {
  public:
    virtual ~AgentSession() = default;
    virtual void start() = 0;
    virtual Json capabilities() const = 0;
    virtual Json list_models() = 0;
    virtual std::string open_session() = 0;
    virtual void resume_session(const std::string& id) = 0;
    virtual std::string send_message(const std::string& task, const std::string& text) = 0;
    virtual bool steer(std::string request, std::string text) = 0;
    virtual void interrupt() noexcept = 0;
    virtual Json get_usage() const = 0;
    virtual void shutdown() noexcept = 0;
};

std::unique_ptr<AgentSession> make_session(Options options);
std::string field(const Json& j, const char* key);
bool valid_id(const std::string& id);
[[noreturn]] void failure(const std::string& detail);
} // namespace hive::cli
