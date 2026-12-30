// ============================================================================
// Worker-facing owner of one persistent CLI and the Hive MCP endpoint.
// ============================================================================
#pragma once
#include "AgentSession.h"
#include "types/AgentConfig.h"
#include "types/BaseTool.h"

namespace hive::cli {
int relay(const std::string& socket);
class Supervisor {
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    Supervisor(const AgentConfig&, std::string id, Json profile, std::function<void(Json)> emit);
    ~Supervisor();
    void register_tool(std::unique_ptr<hive::BaseTool> tool);
    Json start();
    Json run(const Json& task);
    void answer(const Json& frame);
    void steer(const Json& frame);
    void cancel(const std::string& id);
};
} // namespace hive::cli
