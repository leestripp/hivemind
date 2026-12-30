// FileRoutes.cpp — Phase 18: chat attachments + shared-workspace files API.
#include "hivemind/routes/FileRoutes.h"
#include "hivemind/AgentStore.h"
#include "hivemind/WorkerChannel.h"

#include "hivemind/Files.h"
#include "hivemind/VideoRange.h"
#include "crypto/Crypto.h"
#include "hivemind/ServerConfig.h"
#include "hivemind/ThreadStore.h"
#include "hivemind/routes/RouteUtil.h"

#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace fs = std::filesystem;

using namespace hivemind::routes;   // path_segments, send_json, …
namespace {

constexpr std::size_t kMaxUpload = 10 * 1024 * 1024;  // OmniNet body cap

} // namespace

// Phase H: pick the connected worker that owns /workspace. Phase 1
// assumes a single worker; with several connected we take the first
// (multi-worker ?worker= selection is deferred).
std::optional<std::string> pick_worker(WorkerChannel* wchannel,
                                       AgentStore& agents,
                                       const std::string& want = "") {
    if (!wchannel) return std::nullopt;
    // Explicit selection (?worker=) wins; must be connected.
    if (!want.empty()) {
        if (wchannel->is_online(want)) return want;
        return std::nullopt;
    }
    auto ws = wchannel->connected_workers();
    if (ws.empty()) return std::nullopt;
    // Prefer the connected worker that hosts the most agents (the
    // workspace lives beside its containers); tie-break alphabetical.
    std::unordered_map<std::string, int> count;
    for (auto& a : agents.list_agents()) count[a.worker]++;
    std::sort(ws.begin(), ws.end());
    std::string best;
    int best_n = -1;
    for (auto& w : ws) {
        const int n = count[w];
        if (n > best_n) { best_n = n; best = w; }
    }
    return best;
}


void register_file_routes(OmniNet::HTTP::Server& server,
                          ThreadStore& threads,
                          AgentStore& agents,
                          WorkerChannel* wchannel) {
    // ── POST /api/threads/:id/attachments?name=<filename> ─────────────
    // Raw request body is the file content (no multipart parsing; the
    // client sets ?name=). Saved into the shared workspace so containers
    // see it at /workspace/attachments/<thread_id>/<name>.
    server.post("/api/threads/:id/attachments",
        [&threads, &agents, wchannel](const OmniNet::HTTP::Request& req,
                   OmniNet::HTTP::Response& resp) {
            auto seg = path_segments(req.path());   // api threads :id attachments
            if (seg.size() < 4) { send_error(resp, 400, "missing id"); return; }
            const auto thread = threads.get_thread(seg[2]);
            if (!thread) {
                send_error(resp, 404, "thread not found"); return;
            }
            const std::string name =
                hm::files::sanitize_filename(req.queryParameter("name", ""));
            const auto body = req.body();
            if (body.empty()) {
                send_error(resp, 400, "empty upload"); return;
            }
            if (body.size() > kMaxUpload) {
                send_error(resp, 413, "file too large (10 MB max)"); return;
            }
            // Phase H: the worker owns /workspace - push the attachment
            // over the channel into attachments/<thread_id>/<name> on
            // the worker's workspace dir (agents see it at
            // /workspace/attachments/<thread_id>/<name>).
            //
            // 2026-10-20 (user attachments land on the wrong rig): with
            // the fleet split across workers, pick_worker() sends the
            // payload to the MAJORITY worker — not the worker hosting
            // the thread's agent. Bob (ubuntu-pc) got zero bytes of
            // every file lee attached (they sat on the droplet). Target
            // the worker(s) hosting the THREAD's agents instead; an
            // explicit ?worker= still wins. A thread spanning workers
            // gets the file pushed to EACH so every participant sees it
            // at the same /workspace path.
            std::vector<std::string> targets;
            if (const auto want = req.queryParameter("worker", "");
                !want.empty()) {
                if (wchannel->is_online(want)) targets.push_back(want);
            } else {
                std::unordered_set<std::string> seen;
                for (const auto& aid : thread->agent_ids) {
                    auto a = agents.get_agent(aid);
                    if (!a) continue;
                    if (wchannel->is_online(a->worker) &&
                        seen.insert(a->worker).second)
                        targets.push_back(a->worker);
                }
                if (targets.empty()) {
                    // No thread agent's worker is online — fall back to
                    // the old majority pick so an upload to a thread
                    // with no bound agents (or all offline) still
                    // lands somewhere fetchable.
                    if (auto w = pick_worker(wchannel, agents))
                        targets.push_back(*w);
                }
            }
            if (targets.empty()) {
                send_error(resp, 503, "worker not connected"); return;
            }
            // Uniquify against the first target's listing so repeated
            // same-name uploads do not clobber each other; the SAME
            // fname is used on every target so the /workspace path in
            // the message metadata resolves identically for all
            // participants.
            const std::string dir_rel = "attachments/" + seg[2];
            std::string fname = name;
            if (auto l = wchannel->list_files(targets.front(), dir_rel, 15);
                l && l->ok) {
                std::unordered_set<std::string> taken;
                for (auto& e : l->entries)
                    taken.insert(e.value("name", ""));
                if (taken.count(fname)) {
                    const fs::path nm{name};
                    const std::string stem = nm.stem().string();
                    const std::string ext  = nm.extension().string();
                    for (int i = 2; taken.count(fname); i++)
                        fname = stem + "-" + std::to_string(i) + ext;
                }
            }
            const std::string rel = dir_rel + "/" + fname;
            const std::string data(reinterpret_cast<const char*>(body.data()),
                                   body.size());
            for (const auto& w : targets) {
                auto r = wchannel->push_file(w, rel, data);
                if (!r) { send_error(resp, 503, "worker went offline"); return; }
                if (!r->ok) { send_error(resp, 502, r->error); return; }
            }
            json workers_json = json::array();
            for (const auto& w : targets) workers_json.push_back(w);
            send_json(resp, json{
                {"name", fname},
                {"rel_path", rel},
                {"path", "/workspace/" + rel},
                {"worker", targets.front()},
                {"workers", workers_json},
                {"size", body.size()},
            }, 201);
        });

    // ── GET /api/files?path=<rel> — list a workspace directory ────────
    server.get("/api/files",
        [&agents, wchannel](const OmniNet::HTTP::Request& req, OmniNet::HTTP::Response& resp) {
            // Phase H: listing comes from the WORKER's workspace dir
            // over the channel (the worker owns /workspace).
            const auto worker = pick_worker(wchannel, agents,
                req.queryParameter("worker", ""));
            if (!worker) {
                send_error(resp, 503, "worker not connected"); return;
            }
            const std::string rel = req.queryParameter("path", "");
            auto l = wchannel->list_files(*worker, rel);
            if (!l) { send_error(resp, 503, "worker went offline"); return; }
            if (!l->ok) {
                if (l->error.find("bad path") != std::string::npos)
                    send_error(resp, 404, "path not found");
                else
                    send_error(resp, 400, l->error);
                return;
            }
            json entries = l->entries;
            // dirs first, then name - stable, predictable for the UI
            std::sort(entries.begin(), entries.end(), [](const json& a,
                                                         const json& b) {
                const bool ad = a.value("kind", "") == "dir";
                const bool bd = b.value("kind", "") == "dir";
                if (ad != bd) return ad;
                return a.value("name", "") < b.value("name", "");
            });
            send_json(resp, json{{"path", rel}, {"entries", entries},
                                 {"worker", *worker}});
            // A manual UI refresh reuses this URL. Do not let a browser or
            // intermediary replay a directory listing from before a change.
            resp.setHeader("Cache-Control", "no-cache, no-store, must-revalidate");
        });

    server.get("/api/files/video",
        [&agents, wchannel](const OmniNet::HTTP::Request& req, OmniNet::HTTP::Response& resp) {
            using namespace hivemind::video;
            const auto rel = req.queryParameter("path", "");
            const auto mime = mime_type(rel);
            const auto range = parse_range(req.header("Range").value_or(""));
            if (mime.empty() || !range) {
                send_error(resp, 400, "expected video attachment and explicit range up to 512 KiB");
                return;
            }
            const auto worker = pick_worker(wchannel, agents, req.queryParameter("worker", ""));
            if (!worker) { send_error(resp, 503, "worker offline"); return; }
            std::string version;
            if (auto tag = req.header("If-Match")) {
                if (tag->size() < 3 || tag->size() > 128 || tag->front() != '"' || tag->back() != '"') {
                    send_error(resp, 400, "invalid video revision"); return;
                }
                version = tag->substr(1, tag->size() - 2);
            }
            try {
                auto reply = wchannel->video_range(*worker, rel, range->offset, range->length, version);
                const auto status = reply.value("status", 502);
                const int64_t total = reply.value("size", int64_t{0});
                if (status == 416 && total >= 0) {
                    send_error(resp, 416, "outside video");
                    resp.setHeader("Content-Range", "bytes */" + std::to_string(total));
                    return;
                }
                if (status != 206) {
                    const int code = status == 404 || status == 412 || status == 501 ||
                                     status == 503 || status == 504 ? status : 502;
                    send_error(resp, code, "video unavailable"); return;
                }
                const auto tag = reply.at("version").get<std::string>();
                const auto& data = reply.at("data").get_ref<const std::string&>();
                if (tag.empty() || tag.size() > 126 || tag.find_first_not_of("0123456789-") != tag.npos ||
                    (!version.empty() && version != tag) || total <= range->offset ||
                    std::ssize(data) > ((range->length + 2) / 3) * 4) {
                    send_error(resp, 502, "invalid video response"); return;
                }
                auto bytes = OmniNet::Crypto::base64Decode(data);
                const auto count = std::min(range->length, total - range->offset);
                if (!bytes || std::ssize(*bytes) != count) {
                    send_error(resp, 502, "short video response"); return;
                }
                resp.setStatus(206);
                resp.setContentType(mime);
                resp.setHeader("Accept-Ranges", "bytes");
                resp.setHeader("Cache-Control", "private, no-store");
                resp.setHeader("X-Content-Type-Options", "nosniff");
                resp.setHeader("ETag", '"' + tag + '"');
                resp.setHeader("Content-Range", "bytes " + std::to_string(range->offset) + "-" +
                    std::to_string(range->offset + count - 1) + "/" + std::to_string(total));
                resp.setBody(std::move(*bytes));
                apply_cors(resp);
            } catch (const nlohmann::json::exception&) {
                send_error(resp, 502, "malformed video response");
            }
        });

    server.get("/api/files/download",
        [&agents, wchannel](const OmniNet::HTTP::Request& req, OmniNet::HTTP::Response& resp) {
            // Phase H: fetch from the WORKER's workspace over the channel.
            const auto worker = pick_worker(wchannel, agents,
                req.queryParameter("worker", ""));
            if (!worker) {
                send_error(resp, 503, "worker not connected"); return;
            }
            const std::string rel = req.queryParameter("path", "");
            auto r = wchannel->fetch_file(*worker, "", rel);
            if (!r) { send_error(resp, 503, "worker went offline"); return; }
            if (!r->ok) {
                if (r->error.rfind("not found", 0) == 0)
                    send_error(resp, 404, r->error);
                else
                    send_error(resp, 400, r->error);
                return;
            }
            resp = OmniNet::HTTP::Response::ok();
            // Real MIME type for images so browsers/clients can render
            // inline; everything else stays an octet-stream download.
            const fs::path rp{rel};
            std::string ext = rp.extension().string();
            for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
            static const std::unordered_map<std::string, std::string> kMime{
                {".png", "image/png"},  {".jpg", "image/jpeg"},
                {".jpeg", "image/jpeg"}, {".gif", "image/gif"},
                {".webp", "image/webp"},
            };
            auto it = kMime.find(ext);
            if (it != kMime.end()) {
                resp.setContentType(it->second);
                resp.setHeader("Content-Disposition",
                               "inline; filename=\"" +
                               rp.filename().string() + "\"");
            } else {
                resp.setContentType("application/octet-stream");
                resp.setHeader("Content-Disposition",
                               "attachment; filename=\"" +
                               rp.filename().string() + "\"");
            }
            resp.setBody(r->data);
            apply_cors(resp);
        });

    server.post("/api/agents/:id/push-file",
        [&agents, wchannel](const OmniNet::HTTP::Request& req,
                            OmniNet::HTTP::Response& resp) {
            auto seg = path_segments(req.path());   // api agents :id push-file
            if (seg.size() < 4) { send_error(resp, 400, "missing id"); return; }
            auto agent = agents.get_agent(seg[2]);
            if (!agent) { send_error(resp, 404, "agent not found"); return; }
            if (agent->worker.empty() || agent->worker == "local") {
                send_error(resp, 400,
                    "agent runs locally — use /api/threads/:id/attachments");
                return;
            }
            if (!wchannel || !wchannel->is_online(agent->worker)) {
                send_error(resp, 503, "worker offline"); return;
            }
            std::string rel = req.queryParameter("path", "");
            while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
            if (rel.empty() || rel.find("..") != std::string::npos) {
                send_error(resp, 400, "bad path"); return;
            }
            const auto body = req.body();
            if (body.empty()) { send_error(resp, 400, "empty body"); return; }
            if (body.size() > kMaxUpload) {
                send_error(resp, 413, "file too large (10 MB max)"); return;
            }
            auto r = wchannel->push_file(agent->worker, rel,
                std::string(reinterpret_cast<const char*>(body.data()),
                            body.size()));
            if (!r) { send_error(resp, 503, "worker went offline"); return; }
            if (!r->ok) { send_error(resp, 502, r->error); return; }
            send_json(resp, json{{"pushed", rel},
                                 {"worker", agent->worker},
                                 {"bytes", r->bytes},
                                 {"note", "file is on the RIG at /workspace/" +
                                          rel + " — it was NOT copied to the "
                                          "server"}}, 201);
        });
}

