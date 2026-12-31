// hive-worker — Phase 30: remote container executor skeleton (30.2).
//
// Dials OUT to the hive-server worker channel and holds the connection:
//   hello (key auth) → welcome → heartbeat every 15s, receive loop for
//   server frames (exec arrives in 30.3), reconnect with backoff.
//
// Usage: hive-worker --server ws://host:8423 --key hmwk_... --name rig-gpu
//                    [--caps '{"gpu":true}']

#include "websocket/WebSocket.h"
#include "crypto/Crypto.h"
#include "net/Socket.h"
#include "OmniNet.h"
#include "runner.h"
#include "VideoReader.h"
#include "hostagent.h"
#include "fleet.h"
#include "TaskJournal.h"
#include "hivemind/CliProfile.h"
#include "migration_ops.h"
#include "heartbeat_watchdog.h"
#include "StarterSkills.h"
#include "hivemind/HostStats.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <condition_variable>
#include <mutex>
#include <set>
#include <chrono>
#include <sstream>
#include <cstring>
#include <iostream>
#include <string>
#include <map>
#include <memory>
#include <thread>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <sstream>
#include <random>

namespace fs = std::filesystem;
using json = nlohmann::json;
using OmniNet::WebSocket::Connection;

// systemd KillMode=mixed kills any remaining Podman exec monitors when
// the main PID exits. Let the normal control thread drain them first.
static_assert(std::atomic<bool>::is_always_lock_free);
static std::atomic<bool> g_stop{false};
static void request_stop(int) noexcept {
    g_stop.store(true, std::memory_order_relaxed);
}

// In-progress curated starter installs (id → state). Only newly-created
// workspace directories are listed here, so existing agent edits are never
// overwritten and an aborted install can clean up its own partial files.
struct SkillSync {
    std::string skill;
    std::vector<fs::path> dirs;
    int files = 0;
    int64_t bytes = 0;
};

static std::mutex sync_m;
static std::unordered_map<std::string, SkillSync> syncs;
// Phase H: in-flight workspace file pushes (id -> accumulated bytes)
static std::unordered_map<std::string, std::string> pushes;

// Phase B (v2): the fleet. Events from in-container hive-agent processes
// are forwarded to the server; set once the channel is up (see below).
static std::mutex link_mutex;
static std::function<void(const json&)> link_send;
static std::unique_ptr<hwfleet::TaskJournal> g_tasks;
// Destroy the fleet before the receipt store and outbound link it uses.
static std::unique_ptr<hwfleet::Fleet> g_fleet;
[[noreturn]] static void finish_shutdown() {
    // Stop all CLI sessions while their pipes, callbacks and journal are
    // still valid. The WebSocket reader may be blocked in recv, including
    // when the hub is unreachable. Let the OS close its descriptor without
    // unwinding stack objects still referenced by the reader and callbacks.
    g_fleet->shutdown();
    std::cerr << "worker: fleet stopped\n";
    std::_Exit(EXIT_SUCCESS);
}

static void g_send_frame(const json& f) {
    if (g_stop) return;
    std::lock_guard lk(link_mutex);
    if (link_send) link_send(f);
}
struct WorkerLink {
    ~WorkerLink() {
        std::lock_guard lk(link_mutex);
        link_send={};
    }
};

// ── 2026-10-11 (Plan.md "Agent File Sharing") ─────────────────────────
// share_file staging helpers: uuid + filename sanitizing. The blob is
// staged worker-side at workspace/shared/<uuid>/<name> BEFORE the hub
// learns the share exists; hub rows carry metadata only.

/// 32 lowercase hex chars from the kernel uuid generator.
static std::string share_uuid() {
    std::ifstream in("/proc/sys/kernel/random/uuid");
    std::string u;
    in >> u;
    std::string out;
    for (const char c : u)
        if (c != '-') out += c;
    if (out.size() != 32) {   // paranoia fallback: random_device
        std::random_device rd;
        std::ostringstream oss;
        for (int i = 0; i < 4; ++i)
            oss << std::hex << rd();
        out = oss.str().substr(0, 32);
    }
    return out;
}

/// Whitelist-sanitize a basename: ASCII [a-zA-Z0-9._-] only (anything
/// else becomes '_'), so a later length cap can never split UTF-8.
static std::string share_safe_name(std::string n) {
    for (auto& c : n) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                        c == '-';
        if (!ok) c = '_';
    }
    if (n.empty() || n == "." || n == "..") n = "file";
    if (n.size() > 128) n = n.substr(n.size() - 128);
    return n;
}

/// The shared workspace root every agent container mounts at /workspace.
static fs::path worker_workspace() {
    return fs::path{std::getenv("HOME")} / ".local/share/hive-worker/workspace";
}

/// Per-agent file-op root (2026-10-12): HOST agents (Phase 72) live
/// OUTSIDE the shared staging workspace — their file ops resolve against
/// their real workspace. Container agents and unknown ids get the
/// staging workspace ("" agent on a frame = staging, as before).
static fs::path agent_workspace(const std::string& agent_id) {
    if (g_fleet && !agent_id.empty()) {
        const std::string root = g_fleet->workspace_root(agent_id);
        if (!root.empty()) return fs::path(root);
    }
    return worker_workspace();
}

/// 2026-10-15 (Plan.md): promote an agent's attachments/<tid>/outgoing/
/// to the canonical attachments/<tid>/ and return the attachment records
/// (hub adds "worker"). Called at ATTACH time (fleet "attachment" event)
/// AND at turn end ("message" event) — files moved by the first call are
/// gone by the second, so each attachment ships exactly once. Immediate
/// promotion is the fix for attachments dying with interrupted long
/// turns (watchdog/cancel): the file reaches the hub the moment the
/// agent attaches it, not at task_result.
static json promote_outgoing(const std::string& agent_id,
                             const std::string& tid) {
    json atts = json::array();
    if (tid.empty() || !std::getenv("HOME")) return atts;
    // attach_file writes into the AGENT's workspace (host agents:
    // outside staging); the canonical copy the hub fetches stays in the
    // shared staging workspace.
    const fs::path ws = worker_workspace();
    const fs::path outdir = agent_workspace(agent_id) /
        "attachments" / tid / "outgoing";
    const fs::path canon  = ws / "attachments" / tid;
    std::error_code ec;
    // Host agents stage into the REAL workspace, so the staging-side
    // <tid> dir may not exist yet — without this every rename below
    // failed ENOENT and the attachment was silently dropped (2026-10-13
    // Bob/Forge "attachments:[]" incident).
    fs::create_directories(canon, ec);
    ec.clear();
    if (!fs::is_directory(outdir, ec)) return atts;
    ec.clear();
    for (const auto& e : fs::directory_iterator(outdir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string fname = e.path().filename().string();
        // 2026-10-15 (Lee's re-attach test): canon may already hold a
        // same-named file — an agent re-attaching a deliverable in the
        // same thread. On one filesystem rename(2) would replace it
        // silently, but the EXDEV copy_file fallback below fails
        // "File exists" and the attachment was dropped (Bob re-attaching
        // yesterday's ads from a HOST workspace). Unique-ify instead —
        // the same -N suffix rule attach_file uses within outgoing/.
        const std::string stem = e.path().stem().string();
        const std::string ext  = e.path().extension().string();
        for (int i = 2; fs::exists(canon / fname, ec); ++i)
            fname = stem + "-" + std::to_string(i) + ext;
        ec.clear();
        fs::rename(e.path(), canon / fname, ec);
        if (ec == std::errc::cross_device_link) {
            // /workspace and the staging dir may be different
            // filesystems — copy+remove.
            ec.clear();
            fs::copy_file(e.path(), canon / fname, ec);
            if (!ec) fs::remove(e.path(), ec);
        }
        if (ec) {
            std::cerr << "attachments: promote failed for "
                      << fname << ": " << ec.message() << "\n";
            ec.clear();
            continue;
        }
        const auto sz = fs::file_size(canon / fname, ec);
        atts.push_back({
            {"name", fname},
            {"rel_path", "attachments/" + tid + "/" + fname},
            {"path", "/workspace/attachments/" + tid + "/" + fname},
            {"size", ec ? 0 : (long long)sz},
        });
        ec.clear();
    }
    fs::remove(outdir, ec);   // emptied by the moves
    return atts;
}

int main(int argc, char* argv[]) {
    // Phase 72: once-per-rig host-agent support install — root-only,
    // LOCAL. Installs the hivex-* helpers + sudoers grant so per-agent
    // provision/deprovision becomes automatic from then on.
    if (argc > 1 && std::string(argv[1]) == "install-host-agent-support") {
        std::string worker_user;
        for (int i = 2; i < argc; ++i)
            if (std::string(argv[i]) == "--worker-user" && i + 1 < argc)
                worker_user = argv[++i];
        if (worker_user.empty())
            if (const char* su = std::getenv("SUDO_USER")) worker_user = su;
        return hwhostagent::install_support(worker_user);
    }
    // Phase 72: host-agent provisioning subcommands — LOCAL, root-only,
    // never reachable via the hub. Handled before any WS work.
    if (argc > 1 && (std::string(argv[1]) == "provision-host-agent" ||
                     std::string(argv[1]) == "deprovision-host-agent")) {
        const bool prov = std::string(argv[1]) == "provision-host-agent";
        std::string agent, worker_user, binary, ws_root;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--worker-user" && i + 1 < argc)
                worker_user = argv[++i];
            else if (a == "--binary" && i + 1 < argc)
                binary = argv[++i];
            else if (a == "--workspace-root" && i + 1 < argc)
                ws_root = argv[++i];
            else if (!a.empty() && a[0] != '-' && agent.empty())
                agent = a;
        }
        if (agent.empty()) {
            std::cerr << "usage: hive-worker " << argv[1]
                      << " <agent-name> [--worker-user U] [--binary PATH]\n";
            return 2;
        }
        if (worker_user.empty()) {
            if (const char* su = std::getenv("SUDO_USER")) worker_user = su;
        }
        if (binary.empty()) {
            // Default: the hive-agent binary next to this executable.
            std::error_code ec;
            fs::path self = fs::read_symlink("/proc/self/exe", ec);
            if (!ec) {
                fs::path cand = self.parent_path().parent_path()
                                / "hive-agent" / "hive-agent";
                if (fs::exists(cand)) binary = cand.string();
            }
            if (binary.empty())
                binary = "/usr/local/bin/hive-agent";   // reinstall in place
        }
        return prov ? hwhostagent::provision(agent, worker_user, binary,
                                             ws_root)
                    : hwhostagent::deprovision(agent);
    }

    std::string server = "ws://127.0.0.1:8423";
    std::string key, name, caps = R"({"arch":"x86_64"})";
    // Phase 72: worker opt-in for host agents (default OFF — a hub frame
    // alone can never conjure one). Flag OR env var.
    hwrunner::g_allow_host_agents = [] {
        if (const char* e = std::getenv("HIVE_ALLOW_HOST_AGENTS"))
            if (std::string(e) == "1" || std::string(e) == "true")
                return true;
        return false;
    }();
    // Phase 72: where host agents' persistent workspaces live (e.g. the
    // /projects RAID). NEVER cleaned up — it is the agents' drive.
    if (const char* e = std::getenv("HIVE_HOST_WORKSPACE_ROOT"))
        hwrunner::g_host_workspace_root = e;
    // Phase 72: hive-agent binary auto-provision installs (default:
    // auto-resolve next to this executable).
    if (const char* e = std::getenv("HIVE_HOST_AGENT_BINARY"))
        hwrunner::g_host_agent_binary = e;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--allow-host-agents") {
            hwrunner::g_allow_host_agents = true;
            continue;   // flag, no value
        }
        if (i + 1 >= argc) break;
        if (a == "--server") server = argv[++i];
        else if (a == "--key") key = argv[++i];
        else if (a == "--key-file") {
            // Accept a systemd credential without exposing the key in argv.
            std::ifstream credential(argv[++i]);
            if (!(credential >> key) || !key.starts_with("hmwk_") ||
                key.size() != 29 || (credential >> std::ws).peek() != EOF) {
                std::cerr << "Invalid worker credential file\n";
                return 2;
            }
        }
        else if (a == "--name") name = argv[++i];
        else if (a == "--caps") caps = argv[++i];
        else if (a == "--host-workspace-root")
            hwrunner::g_host_workspace_root = argv[++i];
        else if (a == "--host-agent-binary")
            hwrunner::g_host_agent_binary = argv[++i];
    }
    if (key.empty() || name.empty()) {
        std::cerr << "usage: hive-worker --server ws://host:8423 "
                     "(--key hmwk_... | --key-file PATH) --name <worker> [--caps '{...}']\n";
        return 2;
    }
    // Phase 35: advertise GPU capability. /dev/kfd is the AMD kernel
    // compute driver node — its presence means HIP workloads can run.
    // An explicit --caps gpu entry always wins.
    {
        auto c = json::parse(caps, nullptr, false);
        if (!c.is_object()) c = json::object();
        if (!c.contains("gpu") && fs::exists("/dev/kfd"))
            c["gpu"] = "amd";
        // Phase 72: the hub gates host-agent creation/moves on this cap.
        c["host_agents"] = hwrunner::g_allow_host_agents;
        c["video_range"] = true;
        c["cli_engines"] = hivemind::cli::engines();
        caps = c.dump();
    }
    // Ensure the shared skill-library location exists before any agent
    // mounts the workspace. Deliberately do not seed company-drive folders.
    hwrunner::seed_workspace(hwrunner::worker_dir() + "/workspace");

    const std::string url = server + "/api/workers/channel";

    // Phase B (v2): the fleet lives OUTSIDE the reconnect loop - agents
    // keep running across channel drops. Events route via g_send_frame,
    // which the connection below refreshes on every (re)connect.
    // Phase 73: stale migration staging never survives a restart (the
    // hub's sweep re-drives export/transfer for in-flight jobs).
    std::error_code mig_ec;
    fs::remove_all(fs::path(hwrunner::worker_dir()) / "migrations", mig_ec);
    // A dropped WebSocket or dead agent pipe must return EPIPE instead of
    // killing the worker with in-flight receipts and CLI sessions.
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGTERM, request_stop);
    std::signal(SIGINT, request_stop);
    g_tasks=std::make_unique<hwfleet::TaskJournal>(
        fs::path(std::getenv("HOME")?std::getenv("HOME"):".")/".local/state/hive-worker/replies");
    g_fleet = std::make_unique<hwfleet::Fleet>(
        [](const std::string& agent_id, const json& ev) {
            const std::string kind = ev.value("ev", "");
            json f;
            if (kind == "ready")
                f = {{"op","agent_status"},{"agent",agent_id},
                     {"state","ready"},{"capabilities",ev.value("capabilities",json::object())}};
            else if(kind=="steer_result")
                f={{"op","steer_result"},{"agent",agent_id},{"id",ev.value("id","")},
                   {"task",ev.value("task","")},{"accepted",ev.value("accepted",false)}};
            else if(kind=="ack")
                f={{"op","task_ack"},{"agent",agent_id},{"task",ev.value("task","")},{"stage",ev.value("stage","")}};
            else if(kind=="error")
                f={{"op","agent_status"},{"agent",agent_id},{"state","error"},{"error_code",ev.value("code","startup_failed")}};
            else if (kind == "approval")
                f = {{"op","task_approval"},{"agent",agent_id},{"task",ev.at("task")},
                     {"id",ev.at("id")},{"detail",ev.at("detail")}};
            else if (kind == "usage")
                f = {{"op","task_usage"},{"agent",agent_id},{"task",ev.at("task")},
                     {"usage",ev.at("usage")}};
            else if (kind == "delta")
                f = {{"op","task_delta"},{"agent",agent_id},
                     {"task",ev.value("task","")},
                     {"text",ev.value("text","")}};
            else if (kind == "progress")
                f = {{"op","task_progress"},{"agent",agent_id},
                     {"task",ev.value("task","")},
                     {"kind",ev.value("kind","")},
                     {"tool",ev.value("tool","")},
                     {"detail",ev.value("detail",json::object())}};
            // 2026-10-15 (Plan.md): attach_file shipped a file MID-TURN.
            // Promote it to the canonical dir and forward it to the hub
            // immediately — attachments that wait for task_result are
            // lost when a long turn is interrupted (watchdog/cancel).
            else if (kind == "attachment") {
                const std::string tid = ev.value("thread_id", "");
                json atts = promote_outgoing(agent_id, tid);
                if (atts.empty()) return;   // nothing on disk — drop
                f = {{"op","task_attachment"},{"agent",agent_id},
                     {"task",ev.value("task","")},
                     {"thread_id",tid},
                     {"attachments", std::move(atts)}};
            }
            else if (kind == "message") {
                // Phase 35: agent → chat attachments. attach_file dropped
                // files into attachments/<tid>/outgoing/ in the workspace;
                // promote whatever is LEFT to the canonical
                // attachments/<tid>/ and include records in task_result
                // (hub adds "worker"). Files attached via the immediate
                // path above were already moved — no duplicates.
                const std::string tid = ev.value("thread_id", "");
                json atts = promote_outgoing(agent_id, tid);
                f = {{"op","task_result"},{"agent",agent_id},
                     {"task",ev.value("task","")},
                     {"thread_id",tid},
                     {"body",ev.value("body","")},
                     {"error",ev.value("error","")},
                     {"attachments", std::move(atts)}};
                // Phase 64: per-turn stats (tokens/cache/iterations)
                // pass through untouched when the agent sent them.
                if(ev.contains("error_code"))f["error_code"]=ev.at("error_code");
                if (ev.contains("stats") && ev["stats"].is_object())
                    f["stats"] = ev["stats"];
                if (ev.contains("background_active"))
                    f["background_active"] = ev["background_active"];
            }
            else if (kind == "send_agent_message")
                f = {{"op","agent_msg"},{"agent",agent_id},
                     {"target",ev.value("target","")},
                     {"text",ev.value("text","")}};
            // Background activity gates agent_idle event triggers. Natural
            // exit additionally nudges the thread that started the process.
            else if (kind == "background_state" || kind == "background_done") {
                f = ev;
                f["op"] = kind;
                f["agent"] = agent_id;
                f.erase("ev");
            }
            // Phase 53: routine tools -> hub RoutineStore (request/response;
            // the hub replies with routine_resp which rides the forward
            // list below back to this agent's stdin).
            else if (kind == "routine_req") {
                f = ev;
                f["op"] = "routine_req";
                f["agent"] = agent_id;
                f.erase("ev");
            }
            else if (kind == "trigger_req") {
                f = ev;
                f["op"] = "trigger_req";
                f["agent"] = agent_id;
                f.erase("ev");
            }
            // Crash-respawn spec refresh (Phase 65): the fleet respawned
            // the brain from its cached spec — ask the hub to push a
            // fresh spawn frame so grant/model/prompt changes propagate.
            else if (kind == "spec_refresh_req")
                f = {{"op","spawn_req"},{"agent",agent_id}};
            // secrets_create tool -> hub SecretStore (request/response,
            // secret_resp back). The frame carries secret material — it
            // must never be logged here.
            else if (kind == "secret_req") {
                f = ev;
                f["op"] = "secret_req";
                f["agent"] = agent_id;
                f.erase("ev");
            }
            // Phase 66d: confirmed message_agent (msg_send_resp back) and
            // the message_status query (msg_status_resp back) — same
            // request/response bridge pattern as routine_req.
            else if (kind == "msg_send_req") {
                f = ev;
                f["op"] = "msg_send_req";
                f["agent"] = agent_id;
                f.erase("ev");
            }
            else if (kind == "msg_status_req") {
                f = ev;
                f["op"] = "msg_status_req";
                f["agent"] = agent_id;
                f.erase("ev");
            }
            // §MsgStatus (2026-10-22): message_mark tool — same
            // request/response bridge pattern (msg_mark_resp back).
            else if (kind == "msg_mark_req") {
                f = ev;
                f["op"] = "msg_mark_req";
                f["agent"] = agent_id;
                f.erase("ev");
            }
            // 2026-10-11 (Plan.md "Agent File Sharing"): share_file tool.
            // Path confinement + the 50 MB cap + staging happen HERE, on
            // the worker, before the hub sees anything; the op forwarded
            // onward carries the staged rel_path + measured size, not the
            // agent's raw path. Worker-side validation failures answer the
            // agent bridge directly (no hub round-trip).
            else if (kind == "share_create_req") {
                const std::string req_id = ev.value("id", "");
                auto fail = [&](const std::string& err) {
                    if (g_fleet)
                        g_fleet->send_to(agent_id,
                            {{"op","share_create_resp"},{"id",req_id},
                             {"ok",false},{"error",err}});
                    f = json();            // swallow: nothing to forward
                    return true;
                };
                // Normalise to workspace-relative: the agent may pass an
                // absolute path under ITS OWN root (host agents: a real
                // host path), the container-style /workspace/... spelling,
                // or a relative path.
                const fs::path src_ws = agent_workspace(agent_id);
                std::string rel = ev.value("path", "");
                if (rel.rfind(src_ws.string() + "/", 0) == 0)
                    rel.erase(0, src_ws.string().size() + 1);
                while (!rel.empty() && rel.front() == '/')
                    rel.erase(rel.begin());
                if (rel.rfind("workspace/", 0) == 0)
                    rel.erase(0, 10);      // strip agent-visible prefix
                if (rel.empty() || rel.find("..") != std::string::npos) {
                    if (fail("bad path")) return;
                }
                if (rel.rfind("shared/", 0) == 0) {
                    if (fail("cannot re-share the staging area")) return;
                }
                // Source resolves against the AGENT's workspace (host
                // agents write outside staging); the staging area itself
                // stays shared — every later fetch finds the blob at
                // shared/<share_id>/ on THIS worker regardless of runtime.
                const fs::path ws = worker_workspace();
                const fs::path src = src_ws / rel;
                std::error_code ec;
                if (!fs::is_regular_file(src, ec)) {
                    if (fail("not found: /workspace/" + rel)) return;
                }
                const auto size = fs::file_size(src, ec);
                if (ec) { if (fail("stat failed")) return; }
                if (size == 0) { if (fail("empty file")) return; }
                if (size > 256ll * 1024 * 1024) {
                    if (fail("file too large (256 MB max)")) return;
                }
                const std::string share_id = share_uuid();
                const std::string fname =
                    share_safe_name(src.filename().string());
                const std::string staged =
                    "shared/" + share_id + "/" + fname;
                const fs::path dst = ws / staged;
                fs::create_directories(dst.parent_path(), ec);
                if (ec) { if (fail("staging failed")) return; }
                fs::copy_file(src, dst, ec);
                if (ec) {
                    if (fail("staging copy failed: " + ec.message())) return;
                }
                f = {{"op","share_create_req"},{"agent",agent_id},
                     {"id",req_id},
                     {"share_id",share_id},
                     {"filename",fname},
                     {"size",(int64_t)size},
                     {"note",ev.value("note","")},
                     {"target",ev.value("target","")},
                     {"rel_path",staged}};
            }
            else if (kind == "share_list_req" ||
                     kind == "share_fetch_req" ||
                     kind == "share_revoke_req") {
                f = ev;
                f["op"] = kind;
                f["agent"] = agent_id;
                f.erase("ev");
            }
            else if (kind == "status")
                f = {{"op","agent_status"},{"agent",agent_id},
                     {"state",ev.value("state","")},
                     {"detail",ev.value("error","")}};
            else
                f = {{"op","agent_log"},{"agent",agent_id},
                     {"event",ev}};
            if (f.is_null()) return;   // share_create_req worker-side fail
            if(f.value("op","").starts_with("task_") && f.value("task","").starts_with("cli-") &&
               !g_tasks->record(f))return;
            try { g_send_frame(f); } catch (...) {}
        });

    // Phase 36: screen idle watcher — independent of the channel. Every
    // 60s: find hive-* containers with a live x11vnc, count established
    // VNC clients (TCP :5900), and after HIVEMIND_SCREEN_IDLE_MIN idle
    // minutes (default 15) tear the screen down via screen_ctl stop.
    std::thread([] {
        const char* env = std::getenv("HIVEMIND_SCREEN_IDLE_MIN");
        int idle_limit = (env && *env) ? std::atoi(env) : 15;
        if (idle_limit < 1) idle_limit = 15;
        std::unordered_map<std::string, int> idle_min;   // cname -> streak
        std::unordered_map<std::string, int> dns_fail;   // cname -> streak
        std::cerr << "worker: screen idle watcher up (limit "
                  << idle_limit << "min)\n";
        while (!g_stop) {
            std::this_thread::sleep_for(std::chrono::seconds(60));
            if (g_stop) break;
            std::string names;
            if (hwrunner::podman_simple({"ps", "--format", "{{.Names}}"},
                                        &names) != 0) {
                std::cerr << "worker: idle watcher podman ps failed\n";
                continue;
            }
            std::istringstream in(names);
            std::string cname;
            while (std::getline(in, cname)) {
                if (cname.rfind("hive-", 0) != 0) continue;

                // Phase 38: DNS wedge health check. Container DNS dies
                // when the pasta/aardvark plumbing wedges (observed on
                // Forge 2026-09-02: LLM calls then silently retry with
                // backoff). Probe getent (timeout-wrapped — a wedged
                // lookup can hang). After 3 consecutive failures,
                // `podman restart` re-creates the netns — but ONLY when
                // the agent is idle (state "ready" / not in the fleet):
                // a busy agent may be doing legit offline work (renders,
                // compiles). Busy agents get a loud warning; their
                // retrying LLM call eventually fails, the turn ends, and
                // the next tick recycles once idle.
                if (hwrunner::podman_simple(
                        {"exec", cname, "timeout", "8", "getent", "hosts",
                         "github.com"}, nullptr) == 0) {
                    dns_fail.erase(cname);
                } else {
                    const int streak = ++dns_fail[cname];
                    if (streak >= 3) {
                        const std::string aid = cname.substr(5);
                        std::string st;
                        if (g_fleet) {
                            auto sts = g_fleet->statuses();
                            st = sts.value(aid, "");
                        }
                        if (st.empty() || st == "ready") {
                            std::cerr << "worker: DNS wedged in " << cname
                                      << " (agent idle) — restarting"
                                         " container\n";
                            hwrunner::podman_simple({"restart", cname},
                                                    nullptr);
                            dns_fail.erase(cname);
                        } else if (streak == 3) {
                            std::cerr << "worker: DNS wedged in " << cname
                                      << " but agent is " << st
                                      << " — will recycle when idle\n";
                        }
                    }
                }

                // Screen state from /proc/net/tcp{,6} on :5900 (170C hex).
                // One exec, and zombie-proof: PID 1 (sleep) never reaps,
                // so pgrep matches defunct x11vnc forever — but zombies
                // hold NO sockets. No LISTEN ⇒ stack down; ESTABLISHED
                // conns = live viewers. (iproute2 isn't in the image.)
                std::string tcp;
                hwrunner::podman_simple({"exec", cname, "bash", "-c",
                                         "cat /proc/net/tcp /proc/net/tcp6"},
                                        &tcp);
                bool listening = false;
                int viewers = 0;
                std::istringstream ts(tcp);
                std::string line;
                while (std::getline(ts, line)) {
                    std::istringstream ls(line);
                    std::string sl, local, remote, st;
                    if (!(ls >> sl >> local >> remote >> st)) continue;
                    if (local.size() < 5 ||
                        local.substr(local.size() - 4) != "170C")
                        continue;
                    if (st == "0A") listening = true;         // LISTEN
                    else if (st == "01") viewers++;           // ESTABLISHED
                }
                if (!listening) { idle_min.erase(cname); continue; }
                if (viewers > 0) { idle_min[cname] = 0; continue; }
                // 2026-09-16: don't yank the display while the AGENT is
                // working — computer use drives Chrome via CDP :9222 and
                // never opens a VNC viewer, so a long browsing turn read
                // as "idle" and stop killed Xvfb under a live Chrome
                // (orphaned on a dead display = frozen browser + spinning
                // gpu-process). Same busy check as the DNS probe above.
                {
                    const std::string aid = cname.substr(5);
                    std::string st;
                    if (g_fleet) {
                        auto sts = g_fleet->statuses();
                        st = sts.value(aid, "");
                    }
                    if (!st.empty() && st != "ready") {
                        idle_min[cname] = 0;
                        continue;
                    }
                }
                const int streak = ++idle_min[cname];
                if (streak >= idle_limit) {
                    std::cerr << "worker: screen idle " << streak
                              << "min — stopping " << cname << "\n";
                    hwrunner::screen_ctl(cname.substr(5), "stop", "", "");
                    idle_min.erase(cname);
                }
            }
        }
    }).detach();

    int backoff = 1;
    hivemind::HostStatsSampler host_stats;
    (void)host_stats.sample();  // warm the CPU delta before the first heartbeat
    while (!g_stop) {
        try {
            Connection ws{url};
            ws.sendText(json{{"op","hello"},{"worker",name},{"key",key},
                             {"caps",json::parse(caps)},{"proto",hivemind::cli::kProtocol},{"versions",{hivemind::cli::kProtocol}}}.dump());

            // Handshake + protocol frames share ONE onText/readLoop path.
            // receiveText() for the welcome was a silent frame-eater: its
            // per-call buffer drops coalesced frames, and the hub's
            // reconcile agent_spawn rides in the SAME TLS record as the
            // welcome over the old wss/nginx edge — the spawn was eaten on every
            // reconnect (hit 2026-09-03: Forge never spawned until a
            // manual re-restart; the loopback droplet worker was immune
            // because its frames arrive in separate segments).
            std::mutex hs_m;
            std::condition_variable hs_cv;
            std::atomic<bool> welcomed{false};
            json welcome_j;

            // All sends (heartbeat thread + exec threads) share one mutex.
            std::mutex send_m;
            auto send_frame = [&](const json& f) {
                std::lock_guard lk(send_m);
                ws.sendText(f.dump());
            };
            WorkerLink link_guard;
            std::atomic<bool> dead{false};
            std::atomic<uint64_t> heartbeat_acks{0};
            auto connected_at = std::chrono::steady_clock::now();

            // ── 30.4: TCP streams over the channel ─────────────────────
            // stream_open → connect 127.0.0.1:port here, pump bytes both
            // ways as base64 stream_data frames; stream_close either side.
            // NOTE: no port allowlist — the channel is key-authenticated
            // and `exec` already grants the server a full shell here.
            struct Stream {
                std::unique_ptr<OmniNet::Socket> sock;
                std::atomic<bool> closed{false};
            };
            std::mutex streams_m;
            std::map<std::string, std::shared_ptr<Stream>> streams;
            auto close_stream = [&](const std::string& sid, bool tell_peer) {
                std::shared_ptr<Stream> st;
                {
                    std::lock_guard lk(streams_m);
                    auto it = streams.find(sid);
                    if (it == streams.end()) return;
                    st = it->second;
                    streams.erase(it);
                }
                if (st->closed.exchange(true)) return;   // already closed
                try { st->sock->close(); } catch (...) {}
                if (tell_peer) {
                    try { send_frame({{"op","stream_close"},{"sid",sid}}); }
                    catch (...) {}
                }
            };

            // Callback style + readLoop(): Connection::receiveText() uses a
            // per-call buffer and silently drops coalesced frames (exec
            // frames CAN arrive coalesced). readLoop() keeps its leftover.
            ws.onText([&](std::string msg) {
                if (g_stop) return;
                json frame;
                try { frame = json::parse(msg); } catch (...) { return; }
                if (!welcomed.load()) {
                    // Handshake phase: welcome (or error) completes it; a
                    // reconcile frame coalesced behind welcome falls through
                    // to normal handling on the NEXT onText call.
                    const std::string op0 = frame.value("op", "");
                    if (op0 == "welcome" || op0 == "error") {
                        { std::lock_guard lk(hs_m); welcome_j = frame; }
                        if(op0=="welcome"){
                            std::lock_guard lk(link_mutex);
                            link_send=send_frame;
                        }
                        welcomed = true;
                        hs_cv.notify_all();
                    }
                    return;
                }
                const std::string op = frame.value("op", "");
                if (op == "heartbeat_ack") {
                    heartbeat_acks.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                // Frame bodies include grants, task text and MCP configuration.
                if (op == "agent_spawn" || op == "agent_stop" || op == "task" || op == "cancel")
                    std::cout << "worker: " << op << "\n";

                // -- v2 fleet ops (Plan.md Phase B) --------------------
                if (op == "agent_spawn") {
                    // ensure_container may BUILD the image on first use:
                    // detached thread keeps the receive loop responsive.
                    const json specj = frame;
                    std::thread([specj] {
                        const std::string aid = specj.value("agent_id","");
                        try {
                            hwfleet::AgentSpec spec;
                            spec.id            = aid;
                            spec.name          = specj.value("name","");
                            spec.cli = hivemind::cli::profile(specj.value("cli", json::object()));
                            spec.system_prompt = specj.value("system_prompt","");
                            spec.mcp_servers   = specj.value("mcp_servers",
                                                             json::array());
                            spec.image         = specj.value("image","");
                            spec.type          = specj.value("type","");   // Phase 35
                            spec.memory        = specj.value("memory",""); // Phase 69
                            spec.cpus          = specj.value("cpus",0.0);   // Phase 69
                            // Phase 72: bare-metal host agent (verified
                            // against the worker's own opt-in at spawn).
                            spec.host_agent    = specj.value("host_agent",false);
                            {
                                std::string error;
                                auto ports = hivemind::parse_host_tcp_ports(
                                    specj.value("host_tcp_ports", json::array()),
                                    error);
                                if (!ports) throw std::invalid_argument(error);
                                spec.host_tcp_ports = std::move(*ports);
                            }
                            // Phase 60: granted secrets (rendered env text)
                            spec.secret_env    = specj.value("secret_env","");
                            g_fleet->spawn(spec);
                            // Phase 66f: a container recreate leaves the
                            // screen stack DOWN even though the pin
                            // marker persists — restore the session the
                            // marker stands for (PA's "forgot the
                            // browser again" report, 2026-09-27). Only
                            // when the stack isn't already up: spec-
                            // refresh re-spawns must not double-start
                            // websockify. Best-effort — a screen
                            // failure must never fail the spawn.
                            if (!spec.host_agent &&
                                !hwrunner::screen_pinned_image(aid).empty()) {
                                // This handler body runs on a detached
                                // thread — a grace sleep here is safe.
                                // First attempt races the fresh
                                // container's desktop boot (Xvfb not
                                // ready yet): retry once after 30s
                                // before declaring failure. (Acid test
                                // 2026-09-27: Forge's first restore
                                // errored, the in-container watchdog
                                // saved it — don't rely on that.)
                                for (int attempt = 0; attempt < 2;
                                     ++attempt) {
                                    if (attempt > 0) {
                                        std::this_thread::sleep_for(
                                            std::chrono::seconds(30));
                                    }
                                    try {
                                        auto cur = hwrunner::screen_ctl(
                                            aid, "status", spec.type, "");
                                        if (cur.running) {
                                            if (attempt > 0)
                                                std::cerr << "worker: "
                                                    "screen auto-restored "
                                                    "for " << aid
                                                          << " (attempt "
                                                          << attempt + 1
                                                          << ")\n";
                                            break;
                                        }
                                        auto sr = hwrunner::screen_ctl(
                                            aid, "start", spec.type, "");
                                        if (sr.running) {
                                            std::cerr << "worker: screen "
                                                "auto-restored for "
                                                      << aid << " port="
                                                      << sr.port << "\n";
                                            break;
                                        }
                                        std::cerr << "worker: screen "
                                            "auto-restore attempt "
                                                  << attempt + 1 << " for "
                                                  << aid << ": "
                                                  << sr.error << "\n";
                                    } catch (const std::exception& se) {
                                        std::cerr << "worker: screen "
                                            "auto-restore " << aid
                                                  << " FAILED: "
                                                  << se.what() << "\n";
                                        break;
                                    }
                                }
                            }
                        } catch (const std::exception& e) {
                            std::cerr << "worker: agent_spawn " << aid
                                      << " FAILED: " << e.what() << "\n";
                            try {
                                g_send_frame({{"op","agent_status"},
                                              {"agent",aid},
                                              {"state","down"},
                                              {"detail",e.what()}});
                            } catch (...) {}
                        }
                    }).detach();
                    return;
                }
                if (op == "agent_stop") {
                    const std::string aid = frame.value("agent_id","");
                    std::thread([aid] {
                        if (g_fleet) g_fleet->stop(aid);
                        try {
                            g_send_frame({{"op","agent_status"},
                                          {"agent",aid},{"state","down"}});
                        } catch (...) {}
                    }).detach();
                    return;
                }
                if(op=="approval_reply"){
                    if(g_tasks->resume(frame).value("stage","")=="started")
                        g_fleet->send_to(frame.value("agent_id",""),frame);
                    return;
                }
                if(op=="steer"){
                    auto receipt=g_tasks->resume(frame);
                    auto aid=frame.value("agent_id","");
                    if(receipt.value("stage","")!="started" || !g_fleet->send_to(aid,frame))
                        g_send_frame({{"op","steer_result"},{"agent",aid},{"task",frame.value("task","")},
                                      {"id",frame.value("id","")},{"accepted",false}});
                    return;
                }
                if(op=="result_ack"){
                    g_tasks->acknowledge(frame);
                    return;
                }
                if(op=="task_resume"){
                    auto reply=g_tasks->resume(frame);
                    if(frame.value("cancel",false)&&reply.value("op","")=="task_snapshot")
                        g_fleet->send_to(frame.value("agent_id",""),{{"op","cancel"},{"task",frame.value("task","")}});
                    g_send_frame(reply);
                    return;
                }
                if (op == "task" || op == "cancel" ||
                    op == "routine_resp" || op == "trigger_resp" ||
                    op == "secret_resp" ||
                    op == "msg_send_resp" || op == "msg_status_resp" ||
                    op == "msg_mark_resp" ||
                    op == "share_create_resp" || op == "share_list_resp" ||
                    op == "share_fetch_resp" || op == "share_revoke_resp") {
                    const std::string aid = frame.value("agent_id","");
                    if(op=="task"){
                        if(!frame.value("id","").starts_with("cli-") || frame.contains("llm")) return;
                        auto reply=g_tasks->begin(frame);
                        if(!reply.is_null()){g_send_frame(reply);return;}
                    }
                    std::string failure;
                    if (!g_fleet->send_to(aid, frame, &failure) && op=="task") {
                        json reply={{"op","task_result"},{"agent",aid},{"task",frame.value("id","")},
                            {"thread_id",frame.value("thread_id","")},{"body",""},
                            {"error","Worker could not deliver the task."},{"error_code",failure}};
                        if(g_tasks->record(reply))g_send_frame(reply);
                    }
                    return;
                }

                // -- Phase 73: agent migration ops (Plan.md) ----------
                // Source role: agent_export / agent_data_begin /
                // agent_cleanup. Target role: agent_data_chunk /
                // agent_import. Either: agent_migrate_abort. All staging
                // lives under the worker-owned shared workspace.
                if (op == "agent_export" || op == "agent_data_begin" ||
                    op == "agent_data_chunk" || op == "agent_import" ||
                    op == "agent_cleanup" || op == "agent_migrate_abort" ||
                    op == "agent_migrate_teardown") {
                    const json mj = frame;   // copy: detached thread
                    auto migrate = [mj] {
                        hwmigration::Ctx ctx;
                        ctx.ws = worker_workspace();
                        ctx.staging_root = fs::path(hwrunner::worker_dir()) / "migrations";
                        ctx.send = [](const json& f) {
                            try { g_send_frame(f); } catch (...) {}
                        };
                        ctx.hooks.is_running = [](const std::string& id) {
                            if (!g_fleet) return false;
                            const auto st = g_fleet->statuses();
                            const std::string s = st.value(id, "");
                            return !s.empty() && s != "down";
                        };
                        ctx.hooks.stop_agent = [](const std::string& id) {
                            if (g_fleet) g_fleet->stop(id);
                        };
                        ctx.hooks.workspace_root_of = [](const std::string& id) {
                            return g_fleet ? g_fleet->workspace_root(id) : "";
                        };
                        hwmigration::run_op(mj, ctx);
                    };
                    // Reassemble chunks in receive order before the final acknowledgement.
                    if(op=="agent_data_chunk")migrate();
                    else std::thread(std::move(migrate)).detach();
                    return;
                }

                if (op == "exec") {
                    std::cerr << "worker: exec " << frame.value("id","") << " received\n";
                    // 30.3: run in a detached thread — the receive loop
                    // stays responsive while chunks stream back.
                    const std::string id = frame.value("id", "");
                    const std::string agent = frame.value("agent", "");
                    std::vector<std::string> argv;
                    for (auto& a : frame.value("argv", json::array()))
                        argv.push_back(a.get<std::string>());
                    const std::string env = frame.value("env", "");
                    const int timeout = frame.value("timeout_s", 120);
                    std::thread([&, id, agent, argv, env, timeout] {
                        // Phase 72: host agents have no container — run
                        // on the host as hivex-<name> via the scoped sudo
                        // grant, NEVER ensure_container. No chunk
                        // streaming (one chunk at exit); timeout(1)
                        // bounds the run. env_content (KEY=VAL lines) is
                        // applied via env(1).
                        const std::string huser =
                            g_fleet ? g_fleet->host_user_of(agent) : "";
                        if (!huser.empty()) {
                            const auto t0 = std::chrono::steady_clock::now();
                            // Phase 72.1: go through /usr/local/sbin/hivex-exec
                            // — the ONE command the worker's sudoers grant
                            // whitelists for hivex users. Phase 72 wrapped in
                            // bare timeout(1)/env(1), which matched NO grant,
                            // so every host-agent exec failed with sudo's
                            // "interactive authentication is required".
                            std::vector<std::string> full{
                                "/usr/local/sbin/hivex-exec",
                                std::to_string(timeout)};
                            if (!env.empty()) {
                                full.push_back("env");
                                std::istringstream is(env);
                                std::string line;
                                while (std::getline(is, line))
                                    if (!line.empty()) full.push_back(line);
                            }
                            full.insert(full.end(), argv.begin(), argv.end());
                            std::string out;
                            const int rc = hwrunner::run_as_user(
                                huser, full, "", &out);
                            const auto dur = std::chrono::duration_cast<
                                std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0).count();
                            if (!out.empty()) {
                                try {
                                    send_frame({{"op","exec_chunk"},
                                        {"id",id},{"stream","stdout"},
                                        {"data",out}});
                                } catch (...) {}
                            }
                            json hdone{{"op","exec_done"},{"id",id},
                                       {"exit_code",rc},
                                       {"duration_ms",(int64_t)dur}};
                            if (rc == 124) hdone["timed_out"] = true;
                            try { send_frame(hdone); } catch (...) {}
                            std::cerr << "worker: exec " << id
                                      << " done (host), exit=" << rc << "\n";
                            return;
                        }
                        auto outcome = hwrunner::run_container_exec(
                            agent, argv, env, timeout,
                            [&](std::string_view chunk) {
                                try {
                                    send_frame({{"op","exec_chunk"},{"id",id},
                                        {"stream","stdout"},
                                        {"data",std::string{chunk}}});
                                    std::cerr << "worker: exec " << id << " chunk "
                                              << chunk.size() << "B: ["
                                              << std::string{chunk}.substr(0,60) << "]\n";
                                } catch (const std::exception& e) {
                                    std::cerr << "worker: exec " << id
                                              << " chunk SEND FAILED: " << e.what() << "\n";
                                }
                            });
                        json done{{"op","exec_done"},{"id",id},
                                  {"exit_code",outcome.exit_code},
                                  {"duration_ms",outcome.duration_ms}};
                        if (outcome.timed_out) done["timed_out"] = true;
                        if (!outcome.error.empty()) {
                            done["exit_code"] = -1;
                            try {
                                send_frame({{"op","exec_chunk"},{"id",id},
                                    {"stream","stderr"},
                                    {"data","[worker] " + outcome.error + "\n"}});
                            } catch (...) {}
                        }
                        try { send_frame(done); } catch (...) {}
                        std::cerr << "worker: exec " << id << " done, exit="
                                  << done["exit_code"].get<int>() << "\n";
                    }).detach();
                } else if (op == "agent_remove") {
                    // roster deleted: brain + container + local state gone.
                    const std::string aid = frame.value("agent_id", "");
                    try {
                        g_fleet->remove(aid);
                        std::cerr << "fleet: removed " << aid << "\n";
                    } catch (const std::exception& e) {
                        std::cerr << "fleet: remove " << aid
                                  << " failed: " << e.what() << "\n";
                    }
                    // Phase 72: roster delete of a HOST agent also cleans
                    // up the unix side — user, home, sudoers — via the
                    // root helper. No home archive is made.
                    // Shared company files are preserved; the agent's
                    // private state in that workspace is deleted. Failures
                    // are logged loudly, never fatal to the worker.
                    if (frame.value("host_agent", false) &&
                        hwrunner::g_allow_host_agents) {
                        const std::string user =
                            hwrunner::host_user(frame.value("name", ""));
                        std::string out;
                        const int rc = hwrunner::run_as_user(
                            "root", {"/usr/local/sbin/hivex-deprovision",
                                     user,
                                     hwrunner::host_workspace(
                                         frame.value("name", "")),
                                     frame.value("name", ""), aid},
                            "", &out);
                        if (rc == 0)
                            std::cerr << "HOST AGENT deprovisioned on "
                                      << "roster delete: " << user << " — "
                                      << out;
                        else
                            std::cerr << "HOST AGENT auto-deprovision of "
                                      << user << " FAILED (rc=" << rc
                                      << "): " << out << " — run 'sudo "
                                      << "hive-worker deprovision-host-agent' "
                                      << "manually\n";
                    }
                } else if (op == "video_range") {
                    // One bounded read per request. Never fall back to file_fetch.
                    auto reply = hivemind::video::read_block(worker_workspace(), frame);
                    reply["op"] = "video_result";
                    reply["id"] = frame.at("id");
                    send_frame(reply);
                } else if (op == "file_fetch") {
                    // Phase 31: read a file from THIS rig's shared
                    // workspace and stream it back as base64 chunks.
                    const std::string id = frame.value("id", "");
                    const std::string path = frame.value("path", "");
                    const std::string agent = frame.value("agent", "");
                    std::thread([&, id, path, agent] {
                        auto fail = [&](const std::string& err) {
                            try { send_frame({{"op","file_error"},
                                              {"id",id},{"error",err}}); }
                            catch (...) {}
                        };
                        // Confine: path must be relative, no "..".
                        std::string rel = path;
                        while (!rel.empty() && rel.front() == '/')
                            rel.erase(rel.begin());
                        if (rel.rfind("workspace/", 0) == 0)
                            rel.erase(0, 10);   // strip agent-visible prefix
                        if (rel.empty() ||
                            rel.find("..") != std::string::npos) {
                            fail("bad path");
                            return;
                        }
                        // Host agents (2026-10-12): try the agent's own
                        // workspace first, then the shared staging
                        // workspace (canon attachments + share blobs live
                        // in staging only).
                        std::error_code ec;
                        fs::path fpath = agent_workspace(agent) / rel;
                        if (!fs::is_regular_file(fpath, ec)) {
                            ec.clear();
                            fpath = worker_workspace() / rel;
                        }
                        if (!fs::is_regular_file(fpath, ec)) {
                            fail("not found: /workspace/" + rel);
                            return;
                        }
                        const auto size = fs::file_size(fpath, ec);
                        // 2026-10-23: 50MB cap blocked real agent output
                        // (57.9MB video in Forge's DM refused → no
                        // thumbnail/playback on every client). 256MB
                        // matches what a 4GB hub can buffer transiently
                        // for a single user-triggered download.
                        if (ec || size > 256u * 1024 * 1024) {
                            fail(ec ? "stat failed" : "file too large (256MB cap)");
                            return;
                        }
                        std::ifstream in(fpath, std::ios::binary);
                        if (!in) { fail("read failed"); return; }
                        std::string buf(192 * 1024, '\0');
                        while (in) {
                            in.read(buf.data(), (std::streamsize)buf.size());
                            const auto got = (size_t)in.gcount();
                            if (got == 0) break;
                            try {
                                send_frame({{"op","file_chunk"},{"id",id},
                                    {"data", OmniNet::Crypto::base64Encode(
                                        std::span<const uint8_t>{
                                            (const uint8_t*)buf.data(), got})}});
                            } catch (...) { return; }
                        }
                        try {
                            send_frame({{"op","file_done"},{"id",id},
                                        {"size",(int64_t)size}});
                        } catch (...) {}
                    }).detach();
                } else if (op == "share_local_copy") {
                    // 2026-10-11: same-rig share fetch fast path — copy
                    // the staged blob into incoming/ in place (a 50 MB
                    // file must not round-trip the hub over the WAN);
                    // the ack completes the hub's pending fetch.
                    const std::string id  = frame.value("id", "");
                    const std::string src = frame.value("src", "");
                    const std::string dst = frame.value("dst", "");
                    // [&] for send_frame like file_fetch: it is a
                    // connection-lifetime local, safe to capture by ref.
                    std::thread([&, id, src, dst] {
                        auto ack = [&](bool ok, const std::string& err) {
                            try { send_frame({{"op","share_copy_ack"},
                                {"id",id},{"ok",ok},{"error",err}}); }
                            catch (...) {}
                        };
                        auto clean = [](std::string r) {
                            while (!r.empty() && r.front() == '/')
                                r.erase(r.begin());
                            return r;
                        };
                        const std::string s = clean(src), d = clean(dst);
                        if (s.empty() || d.empty() ||
                            s.find("..") != std::string::npos ||
                            d.find("..") != std::string::npos ||
                            s.rfind("shared/", 0) != 0 ||
                            d.rfind("incoming/", 0) != 0) {
                            ack(false, "bad path"); return;
                        }
                        const fs::path ws = worker_workspace();
                        std::error_code ec;
                        if (!fs::is_regular_file(ws / s, ec)) {
                            ack(false, "staged file gone"); return;
                        }
                        fs::create_directories((ws / d).parent_path(), ec);
                        if (ec) { ack(false, "mkdir failed"); return; }
                        fs::copy_file(ws / s, ws / d,
                                      fs::copy_options::overwrite_existing,
                                      ec);
                        if (ec) {
                            ack(false, "copy failed: " + ec.message());
                            return;
                        }
                        ack(true, "");
                    }).detach();
                } else if (op == "share_delete") {
                    // 2026-10-11: revoke cleanup — drop the whole
                    // per-share staging dir (shared/<id>). Best effort;
                    // a failure only wastes disk.
                    std::string rel = frame.value("path", "");
                    while (!rel.empty() && rel.front() == '/')
                        rel.erase(rel.begin());
                    if (rel.rfind("shared/", 0) == 0 &&
                        rel.find("..") == std::string::npos) {
                        const fs::path ws = worker_workspace();
                        const fs::path dir = (ws / rel).parent_path();
                        std::error_code ec;
                        if (dir.parent_path() == ws / "shared")
                            fs::remove_all(dir, ec);
                    }
                } else if (op == "file_list") {
                    // Phase H: list a dir in THIS rig's shared workspace.
                    const std::string id = frame.value("id", "");
                    const std::string path = frame.value("path", "");
                    const std::string agent = frame.value("agent", "");
                    auto fail = [&](const std::string& err) {
                        try { send_frame({{"op","file_error"},
                                          {"id",id},{"error",err}}); }
                        catch (...) {}
                    };
                    // Same confinement as file_fetch: relative, no "..".
                    std::string rel = path;
                    while (!rel.empty() && rel.front() == '/')
                        rel.erase(rel.begin());
                    if (rel.rfind("workspace/", 0) == 0)
                        rel.erase(0, 10);
                    if (rel.find("..") != std::string::npos) {
                        fail("bad path");
                        return;
                    }
                    // Host agents: their workspace first, staging
                    // fallback (same rule as file_fetch).
                    std::error_code ec;
                    fs::path dpath = agent_workspace(agent) / rel;
                    if (!fs::is_directory(dpath, ec)) {
                        ec.clear();
                        dpath = worker_workspace() / rel;
                    }
                    if (!rel.empty() && !fs::is_directory(dpath, ec)) {
                        fail("not a dir: /workspace/" + rel);
                        return;
                    }
                    json entries = json::array();
                    for (auto& e : fs::directory_iterator(dpath, ec)) {
                        if (ec) break;
                        const std::string nm = e.path().filename().string();
                        if (!nm.empty() && nm.front() == '.') continue;
                        json j = {{"name", nm},
                                  {"path", rel.empty() ? nm
                                       : rel + "/" + nm},
                                  {"kind", e.is_directory(ec) ? "dir"
                                                              : "file"}};
                        if (!e.is_directory(ec)) {
                            std::error_code ec2;
                            j["size"] = (int64_t)e.file_size(ec2);
                        }
                        std::error_code ec3;
                        const auto mt = e.last_write_time(ec3);
                        if (!ec3) {
                            const auto sys = std::chrono::time_point_cast<
                                std::chrono::system_clock::duration>(
                                mt - fs::file_time_type::clock::now() +
                                std::chrono::system_clock::now());
                            j["mtime"] = (int64_t)
                                std::chrono::system_clock::to_time_t(sys);
                        }
                        entries.push_back(std::move(j));
                    }
                    try { send_frame({{"op","file_list_result"},
                                      {"id",id},{"entries",entries}}); }
                    catch (...) {}
                } else if (op == "file_push") {
                    // Phase H: push a file into THIS rig's shared
                    // workspace (server->worker). Chunked frames
                    // {id, path, first, eof, data:base64}; acked with
                    // file_push_ack on the eof frame (or on error).
                    const std::string id = frame.value("id", "");
                    auto fail = [&](const std::string& err) {
                        try { send_frame({{"op","file_push_ack"},{"id",id},
                                          {"ok",false},{"error",err}}); }
                        catch (...) {}
                        std::lock_guard lk(sync_m);
                        pushes.erase(id);
                    };
                    std::string rel = frame.value("path", "");
                    while (!rel.empty() && rel.front() == '/')
                        rel.erase(rel.begin());
                    if (rel.rfind("workspace/", 0) == 0)
                        rel.erase(0, 10);   // strip agent-visible prefix
                    if (rel.empty() ||
                        rel.find("..") != std::string::npos) {
                        fail("bad path");
                        return;
                    }
                    auto dec = OmniNet::Crypto::base64Decode(
                        frame.value("data", ""));
                    if (!dec) { fail("bad base64"); return; }
                    {
                        std::lock_guard lk(sync_m);
                        if (frame.value("first", false)) pushes[id] = {};
                        auto it = pushes.find(id);
                        if (it == pushes.end()) {   // mid-stream, unknown id
                            fail("unknown push id");
                            return;
                        }
                        it->second.append((const char*)dec->data(),
                                          dec->size());
                        if (it->second.size() > 50u * 1024 * 1024) {
                            fail("file too large (50MB cap)");
                            return;
                        }
                    }
                    if (frame.value("eof", false)) {
                        std::string data;
                        {
                            std::lock_guard lk(sync_m);
                            auto it = pushes.find(id);
                            if (it == pushes.end()) { fail("lost push"); return; }
                            data = std::move(it->second);
                            pushes.erase(it);
                        }
                        fs::path fpath =
                            fs::path{std::getenv("HOME")} /
                            ".local/share/hive-worker/workspace" / rel;
                        // 2026-10-20 (user attachments invisible to host
                        // agents): containers bind-mount the staging
                        // workspace as /workspace, so staging IS the
                        // agent's view there. Host agents run in the
                        // REAL shared workspace root and read
                        // attachments at <root>/attachments/<tid>/ —
                        // the same canon dir promote_outgoing writes —
                        // while the provision's intended staging
                        // symlink never existed (real dir pre-existed).
                        // On a host-workspace rig, land attachment
                        // pushes in the real root alongside canon.
                        if (!hwrunner::g_host_workspace_root.empty() &&
                            rel.rfind("attachments/", 0) == 0)
                            fpath = fs::path{
                                hwrunner::g_host_workspace_root} / rel;
                        std::error_code ec;
                        fs::create_directories(fpath.parent_path(), ec);
                        // World-writable: agent containers (rootless
                        // subuid mapping) must read/write alongside.
                        fs::permissions(fpath.parent_path(),
                                        fs::perms::all,
                                        fs::perm_options::replace, ec);
                        std::ofstream out(fpath, std::ios::binary |
                                                 std::ios::trunc);
                        out.write(data.data(), (std::streamsize)data.size());
                        out.close();
                        if (!out) { fail("write failed"); return; }
                        try {
                            send_frame({{"op","file_push_ack"},{"id",id},
                                        {"ok",true},
                                        {"bytes",(int64_t)data.size()}});
                        } catch (...) {}
                    }
                } else if (op == "skill_begin" || op == "skill_file" ||
                           op == "skill_end" || op == "skill_abort" ||
                           op == "skill_remove") {
                    const std::string id = frame.value("id", "");
                    auto fail = [&](const std::string& err) {
                        try { send_frame({{"op","skill_ack"},{"id",id},
                                          {"ok",false},{"error",err}}); }
                        catch (...) {}
                    };
                    const fs::path wbase = fs::path{std::getenv("HOME")} /
                                           ".local/share/hive-worker";
                    if (op == "skill_remove") {
                        const std::string skill = frame.value("skill", "");
                        if (!hwskills::valid_name(skill)) {
                            fail("bad skill name");
                        } else {
                            const auto roots = hwskills::workspace_roots(
                                wbase, hwrunner::g_host_workspace_root);
                            const std::string error =
                                hwskills::remove_starter(roots, skill);
                            try { send_frame({{"op","skill_ack"},{"id",id},
                                              {"ok",error.empty()},
                                              {"error",error}}); }
                            catch (...) {}
                        }
                    } else if (op == "skill_begin") {
                        const std::string skill = frame.value("skill", "");
                        if (!hwskills::valid_name(skill)) {
                            fail("bad skill name");
                        } else {
                            const auto roots = hwskills::workspace_roots(
                                wbase, hwrunner::g_host_workspace_root);
                            auto plan = hwskills::prepare_install(roots, skill);
                            if (!plan.error.empty()) {
                                fail(plan.error);
                            } else {
                                SkillSync sync{skill, std::move(plan.dirs), 0, 0};
                                std::lock_guard lk(sync_m);
                                syncs[id] = std::move(sync);
                            }
                        }
                    } else if (op == "skill_file") {
                        std::lock_guard lk(sync_m);
                        auto it = syncs.find(id);
                        if (it == syncs.end()) {
                            fail("unknown sync id");
                        } else {
                            SkillSync& sync = it->second;
                            std::string rel = frame.value("path", "");
                            while (!rel.empty() && rel.front() == '/')
                                rel.erase(rel.begin());
                            auto dec = OmniNet::Crypto::base64Decode(
                                frame.value("data", ""));
                            if (rel.empty() || rel.find("..") != std::string::npos ||
                                !dec) {
                                for (const auto& dir : sync.dirs) {
                                    std::error_code cleanup;
                                    fs::remove_all(dir, cleanup);
                                }
                                syncs.erase(it);
                                fail("invalid skill file frame");
                            } else {
                                std::error_code ec;
                                for (const auto& dir : sync.dirs) {
                                    const fs::path file = dir / rel;
                                    fs::create_directories(file.parent_path(), ec);
                                    std::ofstream out(file, std::ios::binary |
                                                             std::ios::app);
                                    out.write(reinterpret_cast<const char*>(dec->data()),
                                              static_cast<std::streamsize>(dec->size()));
                                    if (!out && !ec)
                                        ec = std::make_error_code(std::errc::io_error);
                                    if (ec) break;
                                }
                                if (ec) {
                                    for (const auto& dir : sync.dirs) {
                                        std::error_code cleanup;
                                        fs::remove_all(dir, cleanup);
                                    }
                                    syncs.erase(it);
                                    fail("workspace skill write failed: " + ec.message());
                                } else {
                                    sync.bytes += static_cast<int64_t>(dec->size());
                                    if (frame.value("eof", false)) sync.files++;
                                    if (sync.bytes > 50ll * 1024 * 1024) {
                                        for (const auto& dir : sync.dirs) {
                                            std::error_code cleanup;
                                            fs::remove_all(dir, cleanup);
                                        }
                                        syncs.erase(it);
                                        fail("skill too large");
                                    }
                                }
                            }
                        }
                    } else if (op == "skill_abort") {
                        std::lock_guard lk(sync_m);
                        auto it = syncs.find(id);
                        if (it != syncs.end()) {
                            for (const auto& dir : it->second.dirs) {
                                std::error_code cleanup;
                                fs::remove_all(dir, cleanup);
                            }
                            syncs.erase(it);
                        }
                    } else {  // skill_end
                        SkillSync sync;
                        {
                            std::lock_guard lk(sync_m);
                            auto it = syncs.find(id);
                            if (it == syncs.end()) {
                                fail("unknown sync id");
                            } else {
                                sync = std::move(it->second);
                                syncs.erase(it);
                            }
                        }
                        if (!sync.skill.empty()) {
                            for (const auto& dir : sync.dirs)
                                hwskills::make_agent_writable(dir);
                            try { send_frame({{"op","skill_ack"},{"id",id},
                                              {"ok",true},{"files",sync.files},
                                              {"bytes",sync.bytes},
                                              {"already_present",sync.dirs.empty()}}); }
                            catch (...) {}
                            std::cerr << "[skills] workspace starter " << sync.skill
                                      << " ready (" << sync.dirs.size()
                                      << " new copy/copies)\n";
                        }
                    }
                } else if (op == "screen_ctl") {
                    // 30.4: synchronous reply — the server blocks on it.
                    const std::string id = frame.value("id", "");
                    const std::string aid = frame.value("agent", "");
                    // Phase 72.2: HOST agents have no container — the
                    // screen stack runs on the host as the hivex user.
                    const std::string huser =
                        g_fleet ? g_fleet->host_user_of(aid) : "";
                    // HiveScreen P0: host agents get the CDP cast
                    // bridge (replaces the never-reachable RFB stack).
                    auto r = huser.empty()
                        ? hwrunner::screen_ctl(
                              aid, frame.value("action", ""),
                              frame.value("type", ""),
                              frame.value("resolution", "1280x800"))
                        : hwrunner::cast_ctl(
                              aid, huser, frame.value("action", ""));
                    json resp{{"op","screen_result"},{"id",id},
                              {"running",r.running},{"port",r.port},
                              {"password",r.password},
                              {"kind", r.kind.empty() ? "rfb" : r.kind}};
                    if (!r.error.empty()) resp["error"] = r.error;
                    try { send_frame(resp); } catch (...) {}
                } else if (op == "stream_open") {
                    const std::string sid = frame.value("sid", "");
                    const int port = frame.value("port", 0);
                    auto st = std::make_shared<Stream>();
                    try {
                        st->sock = OmniNet::createConnectedSocket(
                            "127.0.0.1", static_cast<uint16_t>(port),
                            std::chrono::milliseconds(3000));
                        if (!st->sock) throw std::runtime_error("connect failed");
                    } catch (const std::exception& e) {
                        try { send_frame({{"op","stream_error"},{"sid",sid},
                                          {"error",e.what()}}); } catch (...) {}
                        return;
                    }
                    {
                        std::lock_guard lk(streams_m);
                        streams[sid] = st;
                    }
                    try { send_frame({{"op","stream_opened"},{"sid",sid}}); }
                    catch (...) {}
                    // reader: socket → stream_data frames (detached; the
                    // shared_ptr keeps Stream alive until the pump exits)
                    std::thread([&, sid, st] {
                        for (;;) {
                            std::vector<uint8_t> chunk;
                            try { chunk = st->sock->recvAll(16384); }
                            catch (...) { break; }
                            if (chunk.empty()) break;   // EOF
                            try {
                                send_frame({{"op","stream_data"},{"sid",sid},
                                    {"b64", OmniNet::Crypto::base64Encode(
                                        std::span<const uint8_t>(chunk))}});
                            } catch (...) { break; }
                        }
                        close_stream(sid, /*tell_peer=*/true);
                    }).detach();
                } else if (op == "stream_data") {
                    const std::string sid = frame.value("sid", "");
                    std::shared_ptr<Stream> st;
                    {
                        std::lock_guard lk(streams_m);
                        auto it = streams.find(sid);
                        if (it != streams.end()) st = it->second;
                    }
                    if (st && !st->closed) {
                        auto bytes = OmniNet::Crypto::base64Decode(
                            frame.value("b64", ""));
                        if (bytes && !bytes->empty()) {
                            try {
                                st->sock->sendAll(std::span<const uint8_t>(
                                    *bytes));
                            } catch (...) { close_stream(sid, true); }
                        }
                    }
                } else if (op == "stream_close") {
                    close_stream(frame.value("sid", ""), /*tell_peer=*/false);
                }
            });

            // Pump reads on a thread so the main flow can await welcome;
            // on close it wakes the handshake waiter and ends hb below.
            std::atomic<bool> pump_done{false};
            std::thread pump([&] {
                try { ws.readLoop(); } catch (...) {}
                dead = true;
                pump_done = true;
                hs_cv.notify_all();
            });

            json r;
            {
                std::unique_lock lk(hs_m);
                const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                while (!welcomed && !dead && !g_stop && std::chrono::steady_clock::now() < until)
                    hs_cv.wait_for(lk, std::chrono::milliseconds(200));
                r = welcome_j;
            }
            if (g_stop) finish_shutdown();
            if (!welcomed.load() || r.value("op","") != "welcome" || r.value("proto",0)!=hivemind::cli::kProtocol) {
                std::cerr << "worker: rejected: "
                          << r.value("error", "no welcome") << "\n";
                try { ws.close(); } catch (...) {}
                pump.join();
                return 1;   // bad key / proto — reconnecting won't help
            }
            std::cout << "worker: connected as '" << name << "' (proto "
                      << r.value("proto", 0) << ")\n";
            backoff = 1;
            connected_at = std::chrono::steady_clock::now();

            // heartbeat sender; the pump thread drives reconnect via dead
            std::thread hb([&] {
                while (!g_stop && !dead) {
                    {
                        std::unique_lock lk(hs_m);
                        hs_cv.wait_for(lk, std::chrono::seconds(15),
                                       [&]{ return g_stop || dead.load(); });
                    }
                    if (g_stop || dead) break;
                    try {
                        auto up = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - connected_at).count();
                        send_frame({{"op","heartbeat"},{"uptime_s",up},
                                    {"agents", g_fleet
                                        ? g_fleet->statuses()
                                        : json::object()},
                                    {"host", hivemind::host_facts_json()},
                                    {"now", hivemind::host_now_json(
                                        host_stats.sample())}});
                    } catch (...) {
                        // 2026-10-24 wedge: actively close so a blocked
                        // readLoop gets a chance to unwind; the watchdog
                        // below reconnects regardless.
                        try { ws.close(); } catch (...) {}
                        dead = true;
                    }
                }
            });

            // 2026-10-24/28 ubuntu-pc fleet outages: do NOT block
            // unconditionally on the pump, and do NOT mistake successful
            // heartbeat sends for a live connection. A black-holed TCP
            // path can accept local writes for hours while readLoop()
            // never wakes. The hub answers every heartbeat; require fresh
            // acknowledgements at least once per four heartbeat intervals.
            hwliveness::HeartbeatWatchdog watchdog{
                connected_at, std::chrono::seconds{60}};
            while (!dead.load() && !g_stop) {
                const auto now = std::chrono::steady_clock::now();
                watchdog.acknowledge(
                    heartbeat_acks.load(std::memory_order_relaxed), now);
                if (watchdog.expired(now)) {
                    std::cerr << "worker: no hub heartbeat acknowledgement "
                                 "for 60s — closing and reconnecting\n";
                    dead = true;
                    try { ws.close(); } catch (...) {}
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            if (g_stop) finish_shutdown();
            hs_cv.notify_all();
            if (!pump_done.load()) {
                std::unique_lock lk(hs_m);
                hs_cv.wait_for(lk, std::chrono::seconds(5), [&]{ return pump_done.load(); });
            }
            if (!pump_done.load()) {
                std::cerr << "worker: pump wedged after dead flag — "
                             "detaching and reconnecting\n";
                pump.detach();
            } else if (pump.joinable()) {
                pump.join();
            }
            std::cerr << "worker: connection closed\n";
            if (hb.joinable()) hb.join();
        } catch (const std::exception& e) {
            std::cerr << "worker: exception: " << e.what() << "\n";
        }
        if (g_stop) break;
        std::cerr << "worker: reconnecting in " << backoff << "s\n";
        for (int i = 0; i < 10 * backoff && !g_stop; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        backoff = std::min(backoff * 2, 30);
    }
    finish_shutdown();
}
