#pragma once
// Hub-only HTTP broker. See docs/api.md.
#include <nlohmann/json.hpp>
#include <functional>
#include <string>

namespace hivemind {
class SecretStore;
namespace vault {
using nlohmann::json;
constexpr size_t kMaxFile = 20 * 1024 * 1024;
constexpr size_t kChunk = 192 * 1024;
struct Request {
    std::string host, method, path, header, credential, content_type, body;
};
struct Response {
    int status;
    std::string body;
};
using Transport = std::function<Response(const Request&)>;
bool public_ipv4(uint32_t ip);
bool valid_policy(const json& policy);
bool permitted(const json& policy, const std::string& method, const std::string& path);
Response https(const Request& request);
/// Binary content never enters tool context. The agent handles local file IO.
json perform(SecretStore& store, const std::string& agent, const json& args,
             std::string& file, const std::function<bool()>& live,
             const Transport& send = https);
}
}
