#include "ApiClient.h"

#include <hivemind/ThreadResponse.h>
#include "text_utils.h"

#include <OmniNet.h>

#include <stdexcept>
#include <cstdio>

namespace hive {

nlohmann::json ApiClient::request(const std::string& method, const std::string& path,
                                  const nlohmann::json* body) {
    using namespace OmniNet::HTTP;
    ClientConfig cfg;
    cfg.connect_timeout = std::chrono::seconds(5);
    cfg.request_timeout = std::chrono::seconds(30);

    const auto connection = connection_config();
    ClientRequest req;
    req.method(method).url(connection.base + path);
    if (!connection.api_key.empty())
        req.header("Authorization", "Bearer " + connection.api_key);
    if (body) {
        req.header("Content-Type", "application/json");
        req.body(body->dump());
    } else if (method == "POST" || method == "PATCH") {
        req.header("Content-Type", "application/json");
        req.body("{}");
    }

    auto result = Client::get_instance().send_blocking(req, cfg);
    if (!result.has_value())
        throw std::runtime_error(std::string{"request failed: "} +
                                 clientErrorName(result.error()));

    const int http_code = result->statusCode();
    const std::string response = result->bodyAsString();
    nlohmann::json j;
    try { j = nlohmann::json::parse(response); }
    catch (...) {
        // The body here is usually an edge-proxy HTML error page —
        // never show raw markup in the UI (the status label is plain
        // text; "<html>…" reads as garbage). Strip tags, collapse
        // whitespace, truncate.
        std::string clean;
        clean.reserve(response.size());
        bool in_tag = false, pending_space = false;
        for (char c : response) {
            if (c == '<') { in_tag = true; continue; }
            if (c == '>') { in_tag = false; pending_space = true; continue; }
            if (in_tag) continue;
            if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
                pending_space = true; continue;
            }
            if (pending_space && !clean.empty()) clean += ' ';
            pending_space = false;
            clean += c;
            if (clean.size() >= 160) { clean += "…"; break; }
        }
        if (clean.empty()) clean = "(empty error page)";
        throw std::runtime_error("bad JSON (HTTP " +
                                 std::to_string(http_code) + "): " + clean);
    }
    if (http_code >= 400) {
        std::string msg = "HTTP " + std::to_string(http_code);
        if (j.contains("error") && j["error"].is_string())
            msg = j["error"].get<std::string>();
        // Phase 19: carry the server's request id so users can quote it.
        if (j.contains("request_id") && j["request_id"].is_string()) {
            const std::string rid = j["request_id"].get<std::string>();
            if (!rid.empty()) msg += "  [" + rid + "]";
        }
        throw std::runtime_error(msg);
    }
    return j;
}

// ── roster ──────────────────────────────────────────────────────────────────

nlohmann::json ApiClient::list_agents() { return request("GET", "/api/agents"); }

void ApiClient::answer_approval(const std::string& agent, const nlohmann::json& prompt, bool approved) {
    nlohmann::json body{{"task",prompt.at("task")},{"id",prompt.at("id")},{"approved",approved}};
    request("POST","/api/agents/"+agent+"/approval",&body);
}

nlohmann::json ApiClient::create_agent(const std::string& name,
                                       const std::string& role,
                                       const std::string& workspace_mode,
                                       const std::string& avatar,
                                       const std::string& worker,
                                       const std::string& type,
                                       const std::string& memory,
                                       double cpus,
                                       int host_agent,
                                       std::optional<hivemind::HostTcpPorts> host_tcp_ports,
                                       nlohmann::json cli) {
    nlohmann::json body{{"name", name}, {"role", role},
                        {"workspace_mode", workspace_mode},
                        {"avatar", avatar}};
    // Phase 72: host agent (bare-metal sudo); omit when unchanged.
    if (host_agent >= 0) body["host_agent"] = host_agent == 1;
    if(!cli.is_null()) body["cli"]=std::move(cli);
    if (host_tcp_ports) body["host_tcp_ports"] =
        hivemind::host_tcp_ports_json(*host_tcp_ports);
    if (!worker.empty()) body["worker"] = worker;   // v2: must be an enrolled worker (hub 400s otherwise)
    if (!type.empty())   body["type"]   = type;     // Phase 35
    if (!memory.empty()) body["memory"] = memory;   // Phase 69
    if (cpus >= 0)       body["cpus"]   = cpus;     // Phase 69
    return request("POST", "/api/agents", &body);
}

nlohmann::json ApiClient::update_agent(const std::string& id,
                                       const std::string& name,
                                       const std::string& role,
                                       const std::string& workspace_mode,
                                       const std::string& avatar,
                                       const std::string& worker,
                                       const std::string& type,
                                       const std::string& memory,
                                       double cpus,
                                       int host_agent,
                                       std::optional<hivemind::HostTcpPorts> host_tcp_ports,
                                       nlohmann::json cli) {
    nlohmann::json body{{"name", name}, {"role", role},
                        {"workspace_mode", workspace_mode},
                        {"avatar", avatar},
                        {"worker", worker}};   // server: "" = keep current
    if (!type.empty()) body["type"] = type;    // Phase 35: "" keep, "default" clears
    if (!memory.empty()) body["memory"] = memory;  // Phase 69: "" keep, "default" clears
    if (cpus >= 0) body["cpus"] = cpus;        // Phase 69: -1 keep, 0 reset
    // Phase 72: -1 = omit (keep); 0/1 = set.
    if (host_agent >= 0) body["host_agent"] = host_agent == 1;
    if(!cli.is_null()) body["cli"]=std::move(cli);
    if (host_tcp_ports) body["host_tcp_ports"] =
        hivemind::host_tcp_ports_json(*host_tcp_ports);
    return request("PATCH", "/api/agents/" + id, &body);
}

nlohmann::json ApiClient::list_workers() { return request("GET", "/api/workers"); }

void ApiClient::mark_thread_read(const std::string& thread_id) {
    request("POST", "/api/threads/" + thread_id + "/read");
}

nlohmann::json ApiClient::list_thread_groups() {
    return request("GET", "/api/thread-groups");
}

std::string ApiClient::create_thread_group(const std::string& name) {
    nlohmann::json body{{"name", name}};
    return request("POST", "/api/thread-groups", &body).value("id", "");
}

void ApiClient::rename_thread_group(const std::string& id,
                                    const std::string& name) {
    nlohmann::json body{{"name", name}};
    request("PATCH", "/api/thread-groups/" + id, &body);
}

void ApiClient::delete_thread_group(const std::string& id) {
    request("DELETE", "/api/thread-groups/" + id);
}

void ApiClient::set_thread_group(const std::string& thread_id,
                                 const std::string& group_id) {
    nlohmann::json body{{"group_id", group_id.empty()
                                         ? nlohmann::json(nullptr)
                                         : nlohmann::json(group_id)}};
    request("PUT", "/api/threads/" + thread_id + "/group", &body);
}

nlohmann::json ApiClient::delete_agent(const std::string& id,
                                       const std::string& reassign_to) {
    std::string path = "/api/agents/" + id;
    if (!reassign_to.empty())
        path += "?reassign_to=" + text::url_escape(reassign_to);
    return request("DELETE", path);
}

nlohmann::json ApiClient::list_routines() {
    return request("GET", "/api/routines");
}

nlohmann::json ApiClient::list_global_skills() {
    return request("GET", "/api/skills");
}

void ApiClient::create_skill(const std::string& name,
                             const std::string& description,
                             const std::string& content) {
    nlohmann::json body{{"name", name}, {"description", description},
                        {"content", content}};
    request("POST", "/api/skills", &body);
}

void ApiClient::delete_skill(const std::string& name) {
    request("DELETE", "/api/skills/" + name);
}

nlohmann::json ApiClient::agent_global_skills(const std::string& agent_id) {
    return request("GET", "/api/agents/" + agent_id + "/global-skills");
}

nlohmann::json ApiClient::set_global_skill(const std::string& agent_id,
                                           const std::string& name, bool enabled) {
    nlohmann::json body{{"name", name}, {"enabled", enabled}};
    return request("POST", "/api/agents/" + agent_id + "/global-skills", &body);
}

nlohmann::json ApiClient::list_agent_skills(const std::string& agent_id) {
    return request("GET", "/api/agents/" + agent_id + "/skills");
}

nlohmann::json ApiClient::create_routine(const std::string& agent_id,
                                         const std::string& name,
                                         const std::string& prompt,
                                         const nlohmann::json& schedule) {
    nlohmann::json body{{"agent_id", agent_id}, {"name", name},
                        {"prompt", prompt}, {"schedule", schedule}};
    return request("POST", "/api/routines", &body);
}




nlohmann::json ApiClient::agent_start(const std::string& agent_id) {
    return request("POST", "/api/agents/" + agent_id + "/start");
}

nlohmann::json ApiClient::agent_stop(const std::string& agent_id) {
    return request("POST", "/api/agents/" + agent_id + "/stop");
}

nlohmann::json ApiClient::screen_start(const std::string& agent_id) {
    return request("POST", "/api/agents/" + agent_id + "/screen/start");
}

nlohmann::json ApiClient::screen_status(const std::string& agent_id) {
    return request("GET", "/api/agents/" + agent_id + "/screen");
}

nlohmann::json ApiClient::exec_log(const std::string& agent_id, int limit) {
    return request("GET", "/api/agents/" + agent_id +
                          "/exec-log?limit=" + std::to_string(limit));
}

nlohmann::json ApiClient::update_routine(const std::string& id,
                                         const std::string& name,
                                         const std::string& prompt,
                                         const nlohmann::json& schedule) {
    nlohmann::json body{{"name", name}, {"prompt", prompt},
                        {"schedule", schedule}};
    return request("PATCH", "/api/routines/" + id, &body);
}

void ApiClient::delete_routine(const std::string& id) {
    request("DELETE", "/api/routines/" + id);
}

void ApiClient::run_routine(const std::string& id) {
    request("POST", "/api/routines/" + id + "/run");
}

void ApiClient::set_routine_enabled(const std::string& id, bool enabled) {
    nlohmann::json body{{"enabled", enabled}};
    request("POST", "/api/routines/" + id + "/enabled", &body);
}

// ── threads / chat ──────────────────────────────────────────────────────────

nlohmann::json ApiClient::templates() {
    return request("GET", "/api/templates");
}

nlohmann::json ApiClient::list_threads() { return request("GET", "/api/threads"); }

nlohmann::json ApiClient::create_thread(const std::string& title,
                                        const std::vector<std::string>& agent_ids,
                                        bool reuse_dm) {
    nlohmann::json body{{"title", title}, {"agent_ids", agent_ids},
                        {"reuse_dm", reuse_dm}};
    return hivemind::validated_thread_response(
        request("POST", "/api/threads", &body), agent_ids);
}

nlohmann::json ApiClient::list_messages(const std::string& thread_id,
                                        const std::string& after_id) {
    std::string path = "/api/threads/" + thread_id + "/messages";
    if (!after_id.empty()) path += "?after=" + after_id;
    return request("GET", path);
}

nlohmann::json ApiClient::list_messages_before(
        const std::string& thread_id, const std::string& before_id) {
    // Phase 55: page back through history (server-default window).
    return request("GET", "/api/threads/" + thread_id +
                              "/messages?before=" + before_id);
}

nlohmann::json ApiClient::post_message(const std::string& thread_id,
                                       const std::string& body_text,
                                       const nlohmann::json& attachments,
                                       const std::string& steer_task) {
    nlohmann::json body{{"body", body_text}};
    if (!steer_task.empty()) body["task_id"] = steer_task;
    if (!attachments.empty()) body["attachments"] = attachments;
    auto response = request("POST", "/api/threads/" + thread_id +
                                  (steer_task.empty() ? "/messages" : "/steer"), &body);
    hivemind::validated_message_id(response);
    return response;
}

nlohmann::json ApiClient::upload_attachment(const std::string& thread_id,
                                            const std::string& filename,
                                            const std::string& bytes) {
    using namespace OmniNet::HTTP;
    ClientConfig cfg;
    cfg.connect_timeout = std::chrono::seconds(5);
    cfg.request_timeout = std::chrono::seconds(60);

    const auto connection = connection_config();
    ClientRequest req;
    req.method("POST")
       .url(connection.base + "/api/threads/" + thread_id +
            "/attachments?name=" + text::url_escape(filename));
    if (!connection.api_key.empty())
        req.header("Authorization", "Bearer " + connection.api_key);
    req.header("Content-Type", "application/octet-stream");
    req.body(bytes);

    // Mirror the hub's kMaxUpload (FileRoutes.cpp) — fail fast with a
    // clear message instead of shipping 10 MB+ into a proxy rejection.
    if (bytes.size() > 10 * 1024 * 1024)
        throw std::runtime_error("file too large (10 MB max): " + filename);

    auto result = Client::get_instance().send_blocking(req, cfg);
    if (!result.has_value())
        throw std::runtime_error(std::string{"upload failed: "} +
                                 clientErrorName(result.error()));
    const int http_code = result->statusCode();
    const std::string response = result->bodyAsString();
    if (http_code < 200 || http_code >= 300) {
        // An edge proxy (HAProxy) answers with an HTML error page, not the hub's
        // JSON — don't dump markup into the status bar, and name the
        // likely cause for the two size-related codes.
        if (response.find("<html") != std::string::npos ||
            response.find("<!DOCTYPE") != std::string::npos) {
            std::string msg = "upload rejected by proxy: HTTP " +
                              std::to_string(http_code);
            // Only 413 is certainly the size limit — a 400 here once sent
            // us chasing client_max_body_size for hours when the real bug
            // was a locale-corrupted Content-Length (omninet bc2adc4).
            if (http_code == 413)
                msg += " — file over the proxy's size limit "
                       "(edge proxy body limit)";
            throw std::runtime_error(msg);
        }
        throw std::runtime_error("upload failed: HTTP " +
                                 std::to_string(http_code) + " " + response);
    }
    try { return nlohmann::json::parse(response); }
    catch (...) {
        throw std::runtime_error("upload: bad JSON in response: " +
                                 response.substr(0, 200));
    }
}

nlohmann::json ApiClient::activity(const std::string& thread_id) {
    return request("GET", "/api/threads/" + thread_id + "/activity");
}

// ── misc ────────────────────────────────────────────────────────────────────




nlohmann::json ApiClient::cancel_agent(const std::string& agent_id) {
    // Phase 57: cancel the agent's live turn(s), any thread.
    return request("POST", "/api/agents/" + agent_id + "/cancel");
}

void ApiClient::cancel_thread(const std::string& thread_id) {
    request("POST", "/api/threads/" + thread_id + "/cancel");
}

void ApiClient::delete_thread(const std::string& thread_id) {
    request("DELETE", "/api/threads/" + thread_id);
}

void ApiClient::clear_thread(const std::string& thread_id) {
    // Phase 56: wipe the thread's messages, keep the thread.
    request("POST", "/api/threads/" + thread_id + "/clear");
}

} // namespace hive

namespace hive {

std::string ApiClient::url_encode(const std::string& v) {
    std::string out;
    for (unsigned char c : v) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '/' )
            out += (char)c;
        else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

std::shared_ptr<VideoSource> ApiClient::video_source(const nlohmann::json& attachment) const {
    using namespace OmniNet::HTTP;
    const auto config = connection_config();
    auto path = attachment.value("path", "");
    if (path.starts_with("/workspace/")) path.erase(0, 11);
    const auto url = config.base + "/api/files/video?path=" + url_encode(path) +
                     "&worker=" + url_encode(attachment.value("worker", ""));
    const auto total = attachment.value("size", int64_t{0});
    return std::make_shared<VideoSource>(total,
        [config, url, total](int64_t at, int64_t length, const std::string& tag) {
            const auto range = std::to_string(at) + "-" + std::to_string(at + length - 1);
            ClientConfig cfg;
            cfg.follow_redirects = false;
            cfg.connect_timeout = std::chrono::seconds(5);
            cfg.request_timeout = std::chrono::seconds(16);
            ClientRequest req;
            req.method("GET").url(url).header("Range", "bytes=" + range)
                .header("Authorization", "Bearer " + config.api_key)
                .header("Accept-Encoding", "identity");
            if (!tag.empty()) req.header("If-Match", tag);
            auto res = Client::get_instance().send_blocking(req, cfg);
            if (!res || res->statusCode() != 206 ||
                res->header("Content-Range") != "bytes " + range + "/" + std::to_string(total))
                throw std::runtime_error("Video range unavailable");
            return VideoBlock{res->header("ETag"), res->body()};
        });
}

std::string ApiClient::download(const std::string& path) {
    using namespace OmniNet::HTTP;
    ClientConfig cfg;
    cfg.connect_timeout = std::chrono::seconds(5);
    // Cross-rig fetches are relayed worker→hub→client and the hub
    // buffers the whole worker leg before byte 1: a cold 20MB attachment
    // can sit silent for 100s+ before a single header arrives (measured
    // 2026-10-19 with 9 concurrent FLACs). 60s truncated those downloads
    // at the transport level; 300s covers the observed worst case with
    // headroom, and the Content-Length check in OmniNet fails loud if a
    // body still arrives short.
    cfg.request_timeout = std::chrono::seconds(300);

    const auto connection = connection_config();
    ClientRequest req;
    req.method("GET").url(connection.base + path);
    if (!connection.api_key.empty())
        req.header("Authorization", "Bearer " + connection.api_key);

    // Attachment metadata can arrive while the worker/hub path is briefly
    // unable to serve the file. A single transient 400 used to leave the
    // video card, External player and Download button permanently broken
    // until the whole thread was reloaded. Retry the shared path a bounded
    // number of times, and retain the server's error body for diagnosis.
    std::string last_error;
    for (int attempt = 0; attempt < 3; ++attempt) {
        auto result = Client::get_instance().send_blocking(req, cfg);
        if (!result.has_value()) {
            last_error = std::string{"download failed: "} +
                         clientErrorName(result.error());
        } else if (result->statusCode() >= 400) {
            last_error = "download HTTP " +
                         std::to_string(result->statusCode());
            const std::string detail = result->bodyAsString();
            if (!detail.empty()) last_error += ": " + detail;
        } else {
            return result->bodyAsString();
        }
        if (attempt < 2) {
            std::this_thread::sleep_for(
                attempt == 0 ? std::chrono::milliseconds(250)
                             : std::chrono::seconds(1));
        }
    }
    throw std::runtime_error(last_error);
}

} // namespace hive
