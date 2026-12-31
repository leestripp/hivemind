#pragma once

#include <chrono>

// HubRouter (HiveMind 2.0 Phase C): the server is a PURE HUB. It owns no
// brains; it routes between roster/threads, workers, and the client.
//
//   thread message -> task op -> owning worker (hive-agent in container)
//   worker task_delta   -> ChatService live-turn partial (client polls)
//   worker task_result  -> ChatService complete_turn -> thread message
//   worker agent_msg    -> ChatService::post_agent_message (agent->agent)
//   heartbeat agents{}  -> presence map (roster online/state)
//   worker online       -> reconcile: agent_spawn for roster agents homed
//                          there (idempotent - worker dedups by agent id)
//

#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

class AgentStore;
class RoutineStore;
class TriggerStore;
class ThreadStore;
namespace hivemind { class SecretStore; class ShareStore; }
class WorkerChannel;
class ChatService;
struct RosterAgent;

/// secrets_create op core (unit-testable): validate + store + auto-grant
/// to the creating agent. Returns {"ok":true,"created":name} or
/// {"ok":false,"error":...}. The VALUE never appears in the result or
/// any log line. `type` payload shapes mirror SecretRoutes:
///   api_key {"value"} | login {"username","password","url"} | note {"text"}
nlohmann::json secret_create_apply(hivemind::SecretStore& secrets,
                                   const std::string& name,
                                   const std::string& type,
                                   const nlohmann::json& payload,
                                   const std::string& agent_id);

/// secrets_delete op core (unit-testable), 2026-10-20 lee-approved
/// semantics: a secret may be granted to MANY agents, so an agent's
/// delete removes THEIR grant only — the entry is destroyed solely when
/// the LAST holder calls it. Returns:
///   {"ok":true,"result":{"deleted":name}}   last holder — destroyed
///   {"ok":true,"result":{"revoked":name}}   shared — caller's grant gone
///   {"ok":false,"error":...}                not found / not granted
/// BLIND by design: the result never names other holders.
nlohmann::json secret_delete_apply(hivemind::SecretStore& secrets,
                                   const std::string& name,
                                   const std::string& agent_id);

/// Agent trigger bridge core, factored out for integration tests. Actions:
/// add {event,target,prompt?}, list, delete {trigger_id}. Ownership and
/// roster identity are enforced here; responses mirror the routine bridge.
nlohmann::json trigger_request_apply(TriggerStore& triggers,
                                     AgentStore& agents,
                                     ThreadStore& threads,
                                     ChatService* chat,
                                     const std::string& agent_id,
                                     const nlohmann::json& frame);

class HubRouter {
public:
    HubRouter(AgentStore& agents, ThreadStore& threads,
              WorkerChannel& channel, RoutineStore& routines,
              hivemind::SecretStore& secrets);
    virtual ~HubRouter() { drain_vault(); }
    void drain_vault();

    void set_chat_service(ChatService* cs) { chat_ = cs; }
    void set_trigger_store(TriggerStore* store) { triggers_ = store; }


    /// 2026-10-11 (Plan.md "Agent File Sharing"): share metadata store
    /// for the share_file tool bridge. Setter-injected like chat_/llm_
    /// so existing constructions (tests) keep compiling.
    void set_share_store(hivemind::ShareStore* s) { shares_ = s; }


    /// Send a cancel for every in-flight task of (thread_id) / agent.
    void cancel_agent(const RosterAgent& agent, const std::string& thread_id, const std::string& task = "");
    virtual bool dispatch_cli(const RosterAgent& agent, const std::string& thread,
                              const std::string& text, const std::string& task);
    void recover_worker(const std::string& worker);
    /// A steer is transient. Never enqueue or automatically retry it.
    virtual std::string steer(const std::string& worker,const std::string& agent,
                              const std::string& thread,const std::string& task,const std::string& text);
    bool answer_approval(const std::string& agent, const std::string& task,
                         const std::string& id, bool approved);
    nlohmann::json cli_status(const std::string& agent_id) const;

    /// Worker channel frame handler - wire to WorkerChannel::on_frame.
    void on_worker_frame(const std::string& worker,
                         const nlohmann::json& frame);

    /// Phase 53: agent routine tools — apply a routine_req against
    /// RoutineStore (mirroring RoutineRoutes semantics, ownership-checked
    /// to the requesting agent) and reply routine_resp to the worker.
    void handle_trigger_req(const std::string& worker,
                            const std::string& agent_id,
                            const nlohmann::json& frame);
    void handle_routine_req(const std::string& worker,
                            const std::string& agent_id,
                            const nlohmann::json& frame);
    /// Phase 66d: confirmed message_agent (msg_send_req -> msg_send_resp
    /// with the durable delivery id) and the message_status query
    /// surface (msg_status_req -> msg_status_resp).
    void handle_msg_send_req(const std::string& worker,
                             const std::string& agent_id,
                             const nlohmann::json& frame);
    // §MsgStatus (2026-10-22): message_mark tool — claim/done/verify/
    // clear a thread message. `by` is derived from the authenticated
    // agent_id (worker-stamped), never caller-asserted.
    void handle_msg_mark_req(const std::string& worker,
                             const std::string& agent_id,
                             const nlohmann::json& frame);
    void handle_msg_status_req(const std::string& worker,
                               const std::string& agent_id,
                               const nlohmann::json& frame);
    void handle_secret_req(const std::string& worker,
                           const std::string& agent_id,
                           const nlohmann::json& frame);
    /// 2026-10-11: share_file tool bridge (Plan.md "Agent File Sharing").
    /// create/list/fetch/revoke mirror the msg_send_req reply style;
    /// share_copy_ack completes a same-worker fetch (share_local_copy op).
    void handle_share_create_req(const std::string& worker,
                                 const std::string& agent_id,
                                 const nlohmann::json& frame);
    void handle_share_list_req(const std::string& worker,
                               const std::string& agent_id,
                               const nlohmann::json& frame);
    void handle_share_fetch_req(const std::string& worker,
                                const std::string& agent_id,
                                const nlohmann::json& frame);
    void handle_share_revoke_req(const std::string& worker,
                                 const std::string& agent_id,
                                 const nlohmann::json& frame);
    void handle_share_copy_ack(const std::string& worker,
                               const nlohmann::json& frame);

    /// WorkerChannel::on_heartbeat hook: per-agent states map.
    void on_heartbeat(const std::string& worker,
                      const nlohmann::json& agents);

    /// WorkerChannel::on_worker_online hook: spawn roster agents homed
    /// on this worker (idempotent server-side too: tracks spawned ids).
    void reconcile_worker(const std::string& worker);

    /// Roster delete/reset: stop the agent on its owning worker (the
    /// container + brain volume persist; a later spawn resumes it).
    void stop_agent(const RosterAgent& agent);
    /// Spawn one agent on its worker; throws if the worker is offline.
    bool supports_cli(const std::string& worker, const nlohmann::json& profile) const;
    void spawn_agent(const RosterAgent& agent);
    /// Grant/model-change respawn push (Phase 67.2): spawn frames restart
    /// the brain on spec change, so pushing one while the agent is
    /// MID-TURN kills the turn and wedges the hub-side LiveTurn (no
    /// task_result ever arrives — the 2026-09-29 "agents stuck until you
    /// tap stop" regression). When the agent is busy the push is deferred
    /// and flushed on turn completion / heartbeat; idle agents spawn
    /// immediately. Never throws (logs instead) — safe for route
    /// callbacks.
    void push_spawn(const std::string& agent_id);
    /// Roster delete: worker destroys the container + local state too.
    void remove_agent(const RosterAgent& agent);
    /// Bare-metal deletion requires a live worker: otherwise its Unix
    /// account would silently outlive the roster record.
    bool worker_online(const std::string& name) const;

    /// Build the agent_spawn op for a roster agent.
    nlohmann::json spawn_frame(const RosterAgent& agent) const;

    /// Roster presence: last known state ("ready"/"acting"/"restarting"/
    /// "down") from heartbeats + agent_status frames. "" = unknown.
    std::string agent_state(const std::string& agent_id) const;

private:
    struct VaultFile {
        std::string data;
        bool download = false;
        std::string secret;
        nlohmann::json policy;
        std::chrono::steady_clock::time_point time = std::chrono::steady_clock::now();
    };
    std::mutex vault_mutex_;
    bool vault_closed_ = false;
    std::unordered_map<std::string,VaultFile> vault_files_;
    std::vector<std::future<void>> vault_jobs_;
    AgentStore& agents_;
    ThreadStore& threads_;
    WorkerChannel& channel_;
    RoutineStore& routines_;
    hivemind::SecretStore& secrets_;
    ChatService* chat_ = nullptr;
    TriggerStore* triggers_ = nullptr;
    hivemind::ShareStore* shares_ = nullptr;

    struct Guidance {
        std::string worker,agent,task;
        std::promise<bool> acknowledgement;
    };
    std::unordered_map<std::string,Guidance> guidance_;
    mutable std::mutex m_;
    std::unordered_map<std::string, std::string> states_;  // agent -> state
    // 2026-10-22 (improvements sweep): worker -> last heartbeat. A
    // crashed/partitioned rig sends nothing, so its agents would show
    // last-known state (often "ready") forever; any live heartbeat
    // sweeps stale entries to "offline".
    std::unordered_map<std::string, std::chrono::steady_clock::time_point>
        last_seen_;
    // Agents whose grant-push spawn frame is waiting for their current
    // turn to finish (flush_pending_spawns: task_result + heartbeat).
    std::unordered_set<std::string> pending_spawn_;
    // Same-worker share fetches waiting on the worker's share_copy_ack:
    // share_id -> who asked (response relay target).
    struct PendFetch { std::string worker; std::string agent_id;
                       std::string req_id; };
    std::unordered_map<std::string, PendFetch> pend_fetch_;
    void flush_pending_spawns();
    std::unordered_map<std::string,nlohmann::json> cli_status_;
    uint64_t next_task_ = 1;
};
