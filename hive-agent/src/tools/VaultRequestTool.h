#pragma once
// ============================================================================
// Credential-free bridge. See docs/hive-worker.md.
// ============================================================================
#include "types/BaseTool.h"
#include <filesystem>
#include <functional>

namespace hive {
class VaultRequestTool final : public BaseTool {
    using Json = nlohmann::json;
    using Call = std::function<Json(const std::string&,const Json&)>;
    std::filesystem::path root_;
    Call call_;
    bool files_;
public:
    VaultRequestTool(std::filesystem::path root, Call call, bool files)
        : root_(std::move(root)), call_(std::move(call)), files_(files) {}
    std::string get_name() const override { return "vault_request"; }
    std::string get_description() const override;
    Json get_definition() const override;
    Json execute(const Json& args, HostToolContext&) override;
};
}
