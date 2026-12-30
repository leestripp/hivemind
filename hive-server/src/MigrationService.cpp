// =============================================================================
// MigrationService — see include/hivemind/MigrationService.h (Phase 73,
// Plan.md). Hub-side orchestrator: drives worker-channel frames, flips the
// roster at the verification gate, rolls back on failure. The hub never
// holds blob bytes — chunks are relayed source → hub → target.
// =============================================================================

#include "hivemind/MigrationService.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>
#include <stdexcept>

#include "hivemind/AgentStore.h"
#include "hivemind/ChatService.h"
#include "hivemind/HubRouter.h"
#include "hivemind/WorkerChannel.h"

namespace hivemind {
namespace {

using json = nlohmann::json;

std::int64_t now_secs() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Defined just before drive() below; cancel/rollback use it earlier.
std::string agent_name_of(AgentStore& agents, const std::string& id);

}  // namespace

MigrationService::MigrationService(MigrationStore& store, AgentStore& agents,
                                   WorkerChannel& channel, HubRouter& hub)
    : store_(store), agents_(agents), channel_(channel), hub_(hub) {
    sweeper_ = std::thread([this] { sweep_loop(); });
}

MigrationService::~MigrationService() {
    stop_ = true;
    if (sweeper_.joinable()) sweeper_.join();
}

void MigrationService::send(const std::string& worker, const json& f) {
    // M1 live-test observability: the protocol is otherwise silent and
    // a dropped frame looks exactly like a slow worker.
    const bool ok = channel_.send(worker, f);
    std::cerr << "[migration] -> " << worker << " op=" << f.value("op", "")
              << " job=" << f.value("job_id", "")
              << (ok ? "" : " SEND-FAILED") << "\n";
}

// ─── begin: validate + create + kick ─────────────────────────────────────────

std::string MigrationService::begin(const std::string& agent_id,
                                    const std::string& target_worker,
                                    const std::string& target_type, bool force,
                                    bool no_rollback) {
    auto a = agents_.get_agent(agent_id);
    if (!a) throw std::invalid_argument("no such agent");

    // Hub-side podman ("local") has no worker channel — out of scope v1.
    if (a->worker == "local" || target_worker == "local")
        throw std::invalid_argument(
            "hub-side (local) agents are not migratable yet");

    const bool src_host = a->host_agent;
    const bool tgt_host = target_type == "host";
    if (tgt_host && !a->host_tcp_ports.empty())
        throw std::invalid_argument(
            "clear host_tcp_ports before migrating this agent to bare metal");
    if (!a->host_tcp_ports.empty() && a->worker != target_worker && !force)
        throw std::invalid_argument(
            "this agent has host TCP grants; review the target rig's services and pass force to carry them");
    if (target_type != "container" && target_type != "host")
        throw std::invalid_argument("target_type must be container|host");
    if (a->worker == target_worker && src_host == tgt_host)
        throw std::invalid_argument("agent already runs that runtime there");

    if (auto live = store_.live_job_for(agent_id))
        throw std::invalid_argument("migration already in progress (" +
                                    live->id + ")");

    if (!channel_.is_online(a->worker))
        throw std::invalid_argument("source worker '" + a->worker +
                                    "' is offline");
    if (!channel_.is_online(target_worker))
        throw std::invalid_argument("target worker '" + target_worker +
                                    "' is offline");

    if (chat_ && chat_->agent_busy(agent_id))
        throw std::invalid_argument("wait for this CLI turn to finish before moving it");
    if (!channel_.supports_cli(a->worker,a->cli) || !channel_.supports_cli(target_worker, a->cli))
        throw std::invalid_argument("target worker lacks CLI protocol or selected engine");

    Migration m;
    m.agent_id = a->id;
    m.agent_name = a->name;
    m.source_worker = a->worker;
    m.source_type = src_host ? "host" : "container";
    m.target_worker = target_worker;
    m.target_type = target_type;
    m.force = force;
    m.no_rollback = no_rollback;
    const std::string id = store_.create(m);
    drive(*store_.get(id));
    return id;
}

// ─── cancel ──────────────────────────────────────────────────────────────────

void MigrationService::cancel(const std::string& job_id) {
    auto job = store_.get(job_id);
    if (!job || !MigrationStore::is_live(job->state))
        throw std::invalid_argument("no live migration " + job_id);
    if (job->state == "verifying" || job->state == "cleanup") {
        // Roster already flipped — cancel IS a rollback.
        rollback(*job, "cancelled after placement");
        return;
    }
    if (job->state == "importing") {
        auto a=agents_.get_agent(job->agent_id);
        // The extract/spawn may have landed — remove the placement so
        // no orphan copy survives a cancel.
        send(job->target_worker, {{"op", "agent_migrate_teardown"},
                                  {"job_id", job_id},
                                  {"agent_id", job->agent_id},
                                  {"name", agent_name_of(agents_, job->agent_id)}});
    }
    send(job->source_worker, {{"op", "agent_migrate_abort"},
                              {"job_id", job_id}});
    send(job->target_worker, {{"op", "agent_migrate_abort"},
                              {"job_id", job_id}});
    store_.set_state(job_id, "cancelled", "", "cancelled");
}

// ─── worker reply pump ───────────────────────────────────────────────────────

void MigrationService::on_worker_frame(const std::string& worker,
                                       const json& f) {
    const std::string op = f.value("op", "");
    if (op.rfind("agent_", 0) != 0) return;  // not migration traffic
    static const std::vector<std::string> kOps = {
        "agent_export_ready",  "agent_export_error", "agent_data_chunk",
        "agent_data_done",     "agent_data_error",   "agent_import_done",
        "agent_import_error",  "agent_cleanup_done", "agent_cleanup_error",
    };
    if (std::find(kOps.begin(), kOps.end(), op) == kOps.end()) return;

    const std::string job_id = f.value("job_id", "");
    std::cerr << "[migration] <- " << worker << " op=" << op
              << " job=" << job_id << "\n";
    auto job = store_.get(job_id);
    if (!job || !MigrationStore::is_live(job->state)) return;

    if (op == "agent_export_ready") {
        if (worker != job->source_worker) return;  // wrong sender
        store_.set_export(job_id, f.value("path", ""),
                          f.value("size", std::int64_t{0}));
        store_.set_state(job_id, "transferring", "", "streaming state");
        // Source pushes chunks to the hub; the hub relays to the target.
        // begun_ makes the data_begin one-shot per transfer: the 2s
        // sweep would otherwise re-drive it mid-stream and the source
        // would restart at seq 0 while the target appends — a corrupted
        // archive. On hub restart begun_ is empty: the re-driven begin
        // restarts the stream at seq 0 and the target TRUNCATES on that
        // seq, so the transfer converges.
        {
            std::lock_guard<std::mutex> lk(m_);
            begun_.insert(job_id);
        }
        send(job->source_worker, {{"op", "agent_data_begin"},
                                  {"job_id", job_id},
                                  {"target_worker", job->target_worker}});
    } else if (op == "agent_export_error") {
        if (worker != job->source_worker) return;
        {
            std::lock_guard<std::mutex> lk(m_);
            begun_.erase(job_id);
        }
        fail(*job, f.value("error", "export failed"));
    } else if (op == "agent_data_chunk") {
        // Relay verbatim; the hub never parses or stores blob bytes.
        if (worker != job->source_worker) return;
        send(job->target_worker, f);
    } else if (op == "agent_data_done") {
        if (worker != job->target_worker) return;
        {
            std::lock_guard<std::mutex> lk(m_);
            begun_.erase(job_id);
        }
        store_.set_state(job_id, "importing", "", "restoring state");
        send_import(*job);
    } else if (op == "agent_data_error") {
        if (worker != job->target_worker) return;
        {
            std::lock_guard<std::mutex> lk(m_);
            begun_.erase(job_id);
        }
        fail(*job, f.value("error", "transfer failed"));
    } else if (op == "agent_import_done") {
        if (worker != job->target_worker) return;
        // flip_roster/spawn may throw (agent vanished mid-flight): a
        // throw here would unwind into the WS handler thread — catch
        // and fail the job instead.
        try {
            flip_roster(*job);
        } catch (const std::exception& e) {
            return fail(*job, std::string("roster flip: ") + e.what());
        }
        store_.set_state(job_id, "verifying", "", "agent starting on target");
        {
            std::lock_guard<std::mutex> lk(m_);
            verifying_deadline_[job_id] = now_secs() + kVerifyTimeoutS;
        }
        try {
            if (auto moved = agents_.get_agent(job->agent_id))
                hub_.spawn_agent(*moved);
        } catch (const std::exception& e) {
            return fail(*job, std::string("target spawn: ") + e.what());
        }
    } else if (op == "agent_import_error") {
        if (worker != job->target_worker) return;
        fail(*job, f.value("error", "import failed"));
    } else if (op == "agent_cleanup_done") {
        if (worker != job->source_worker) return;
        store_.set_state(job_id, "done", "", "migration complete");
    } else if (op == "agent_cleanup_error") {
        // Agent IS migrated (roster flipped); only the source archive
        // failed — record it, don't roll back a healthy placement.
        store_.set_state(job_id, "failed",
                         "cleanup: " + f.value("error", "unknown"), "");
    }
    (void)worker;
}

void MigrationService::send_import(const Migration& job) {
    // The import op needs enough spawn spec to provision the runtime
    // without a second round-trip; the roster remains the registry of
    // record — these fields mirror spawn_frame (HubRouter).
    auto a = agents_.get_agent(job.agent_id);
    if (!a) { fail(job, "agent vanished mid-migration"); return; }
    send(job.target_worker,
         {{"op", "agent_import"},
          {"job_id", job.id},
          {"agent_id", a->id},
          {"name", a->name},
          {"target_type", job.target_type},
          {"cli", a->cli},
          {"memory", a->memory},
          {"cpus", a->cpus},
          {"type", a->type},
          {"host_tcp_ports", hivemind::host_tcp_ports_json(a->host_tcp_ports)}});
}

// ─── roster flip / rollback ──────────────────────────────────────────────────

void MigrationService::flip_roster(const Migration& job) {
    auto a = agents_.get_agent(job.agent_id);
    if (!a) throw std::runtime_error("agent vanished mid-migration");
    const bool tgt_host = job.target_type == "host";
    agents_.update_agent(a->id, a->name, a->role, a->workspace_mode, a->avatar,
                         job.target_worker,   // worker = "" keeps; we set it
                         a->mcp_servers, a->type, a->memory, a->cpus, tgt_host ? 1 : 0);
}

void MigrationService::rollback(const Migration& job, const std::string& why) {
    auto a = agents_.get_agent(job.agent_id);
    if (a) {
        const bool src_host = job.source_type == "host";
        try {
            agents_.update_agent(a->id, a->name, a->role,
                                 a->workspace_mode,
                                 a->avatar, job.source_worker, a->mcp_servers,
                                 a->type, a->memory, a->cpus,
                                 src_host ? 1 : 0);
            if (auto respawned = agents_.get_agent(a->id))
                hub_.spawn_agent(*respawned);
        } catch (const std::exception& e) {
            store_.set_state(job.id, "failed",
                             "rollback incomplete: " + std::string(e.what()),
                             why);
            return;
        }
    }
    // Tear down any placement on the target BEFORE respawning the
    // source — otherwise a half-imported (or fully running) target copy
    // coexists with the respawned source: two live brains, one identity.
    send(job.target_worker, {{"op", "agent_migrate_teardown"},
                             {"job_id", job.id},
                             {"agent_id", job.agent_id},
                             {"name", agent_name_of(agents_, job.agent_id)}});
    send(job.source_worker, {{"op", "agent_migrate_abort"},
                             {"job_id", job.id}});
    send(job.target_worker, {{"op", "agent_migrate_abort"},
                             {"job_id", job.id}});
    store_.set_state(job.id, "rolled_back", "", why);
}

// ─── failure / driver / sweep ────────────────────────────────────────────────

void MigrationService::fail(const Migration& job, const std::string& error) {
    {
        std::lock_guard<std::mutex> lk(m_);
        begun_.erase(job.id);
    }
    store_.set_state(job.id, "failed", error, "");
}

namespace {
// Worker state dirs are keyed by NAME (.hive-agent/<Name>) — the
// export/cleanup frames must carry it.
std::string agent_name_of(AgentStore& agents, const std::string& id) {
    const auto a = agents.get_agent(id);
    return a ? a->name : "";
}
}  // namespace

void MigrationService::drive(const Migration& job) {
    // (Re-)send the frame belonging to the current state. Every op is
    // idempotent per job_id (worker staging keyed by job), so re-driving
    // after a restart is safe.
    const auto current=agents_.get_agent(job.agent_id);
    if (!current) return fail(job,"agent missing");
    if (current->cli.empty()) return fail(job,"select a CLI first");
    const std::string& s = job.state;
    if (s == "pending") {
        store_.set_state(job.id, "exporting", "", "stopping + exporting state");
        send(job.source_worker, {{"op", "agent_export"},
                                 {"job_id", job.id},
                                 {"agent_id", job.agent_id},
                                 {"name", agent_name_of(agents_, job.agent_id)},
                                 {"source_host",current->host_agent},{"force", true}});
    } else if (s == "transferring") {
        // NEVER re-drive data_begin here: the source is mid-stream and
        // a restart at seq 0 would corrupt the target's append. A live
        // transfer (begun_ armed in this process) simply continues; a
        // stale "transferring" (begun_ empty after a hub restart) is
        // stepped back to "exporting" by the sweep — the worker reuses
        // its archive, re-sends export_ready, and the stream restarts
        // with a seq-0 truncate on the target.
        return;
    } else if (s == "importing") {
        send_import(job);
    } else if (s == "cleanup") {
        send(job.source_worker, {{"op", "agent_cleanup"},
                                 {"job_id", job.id},
                                 {"agent_id", job.agent_id},
                                 {"name", agent_name_of(agents_, job.agent_id)}});
    } else if (s == "exporting") {
        // Re-drive the export: the op is idempotent per job_id (the
        // worker reuses the archive when it already exists and
        // re-sends export_ready). The original build only sent from
        // the "pending" branch — one lost frame (restart race, stale
        // worker) parked the job here FOREVER, with the sweep
        // "re-driving" a state that sent nothing (found live
        // 2026-10-24: job 5525a65b stuck in exporting for 8 minutes).
        send(job.source_worker, {{"op", "agent_export"},
                                 {"job_id", job.id},
                                 {"agent_id", job.agent_id},
                                 {"name", agent_name_of(agents_, job.agent_id)},
                                 {"source_host",current->host_agent},{"force", true}});
    }
    // verifying: awaiting a worker reply; the sweep handles verifying
    // deadlines below.
}

void MigrationService::sweep() {
    for (const auto& job : store_.inflight()) {
        if (job.state == "verifying") {
            std::int64_t deadline = 0;
            {
                std::lock_guard<std::mutex> lk(m_);
                auto it = verifying_deadline_.find(job.id);
                if (it == verifying_deadline_.end()) {
                    deadline = now_secs() + kVerifyTimeoutS;
                    verifying_deadline_[job.id] = deadline;
                } else {
                    deadline = it->second;
                }
            }
            const auto placement=agents_.get_agent(job.agent_id);
            auto status=hub_.cli_status(job.agent_id);
            if (placement && status.contains("error_code") && !job.no_rollback) {
                rollback(job,"target CLI unavailable: "+status.value("error_code","startup_failed"));
                continue;
            }
            if (placement && (status.value("profile",json::object())==placement->cli && status.value("worker","")==job.target_worker)) {
                {
                    std::lock_guard<std::mutex> lk(m_);
                    verifying_deadline_.erase(job.id);
                }
                store_.set_state(job.id, "cleanup", "",
                                 "verified; archiving source");
                drive(store_.get(job.id).value_or(job));
            } else if (now_secs() > deadline) {
                {
                    std::lock_guard<std::mutex> lk(m_);
                    verifying_deadline_.erase(job.id);
                }
                if (job.no_rollback) {
                    store_.set_state(job.id, "failed",
                                     "verification timed out on target", "");
                } else {
                    rollback(job, "verification timed out");
                }
            }
            continue;
        }
        // Stale transfer across a hub restart: this process never
        // armed begun_ for it, so re-export (worker archive reuse →
        // export_ready → data_begin re-armed; target truncates at seq 0).
        Migration stepback = job;
        if (stepback.state == "transferring") {
            bool begun = false;
            {
                std::lock_guard<std::mutex> lk(m_);
                begun = begun_.count(stepback.id) > 0;
            }
            if (!begun) {
                store_.set_state(stepback.id, "exporting", "",
                                 "re-export after hub restart");
                stepback.state = "exporting";
            }
        }
        // All other live states: re-drive (idempotent per job_id).
        if (channel_.is_online(job.source_worker) &&
            channel_.is_online(job.target_worker)) {
            drive(stepback);
        }
    }
}

void MigrationService::sweep_loop() {
    while (!stop_) {
        try {
            sweep();
        } catch (const std::exception& e) {
            std::cerr << "[migration] sweep: " << e.what() << "\n";
        }
        for (std::int64_t i = 0; i < kSweepIntervalS * 10 && !stop_; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

}  // namespace hivemind
