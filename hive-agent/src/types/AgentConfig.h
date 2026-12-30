// Runtime inputs owned by the HiveMind tool supervisor.
#pragma once
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace hive {
struct AgentConfig {
    std::filesystem::path project_root, agent_home;
    std::string agent_name, system_prompt;
    std::vector<std::filesystem::path> skills_dirs;
    std::set<std::string> skills_disabled;
};
} // namespace hive
