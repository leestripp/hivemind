// ChatService (HiveMind 2.0 Phase C): hub-side thread<->agent glue.
// Turns run on workers; this class posts messages, dispatches tasks via
// HubRouter, and completes live turns when task_result frames arrive.

#include "hivemind/ChatService.h"
#include "hivemind/HubRouter.h"
#include "hivemind/AgentStore.h"
#include "hivemind/ThreadStore.h"
#include "hivemind/ContainerManager.h"
#include "hivemind/ExecAuditStore.h"
#include "hivemind/FanInPolicy.h"
#include "hivemind/DeliveryStore.h"
#include "hivemind/TriggerStore.h"
#include "hivemind/MessageHeader.h"
#include "hivemind/DbUtil.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace {

// Only locally authored guidance may reach the transcript and speech clients.
// Raw CLI diagnostics can include command text, credentials or untrusted content.
std::string turn_notice(const std::string& code) {
    if (code == "runtime_busy" || code == "session_busy")
        return "The previous task is still finishing. This message did not start. Wait for Ready before sending it again.";
    if (code == "runtime_starting" || code == "runtime_unavailable")
        return "The worker could not start this message. Wait for the agent to be ready, then send it again.";
    if (code == "runtime_offline" || code == "launch_failed" || code == "missing_binary")
        return "The agent could not start on the worker. Check that the worker and its CLI are running.";
    if (code == "auth_required")
        return "The CLI needs you to sign in again on the worker.";
    if (code == "rate_limit")
        return "The model reached its usage limit. Check the reset time before continuing.";
    if (code == "profile_mismatch" || code == "invalid_profile" || code == "policy_mismatch")
        return "The worker and agent settings do not match. Check the active CLI profile before sending again.";
    if (code == "model_unavailable" || code == "effort_unavailable")
        return "The selected model or reasoning level is unavailable. Check the agent settings.";
    if (code == "outcome_unknown" || code == "connection_lost" || code == "timeout")
        return "The worker could not confirm the result. Check what was completed before sending again.";
    if (code == "cancelled")
        return "The CLI interrupted this task. Check the work before continuing.";
    if (code == "interaction_required")
        return "The CLI needs input on the worker before it can continue.";
    if (code == "storage_error")
        return "The agent could not save session data. Check disk space and access on the worker.";
    if (code == "session_mismatch" || code == "session_unavailable")
        return "The CLI could not resume its session. Check the agent home and workspace on the worker.";
    if (code == "bridge_error" || code == "protocol_error")
        return "The agent could not communicate with the CLI. Check the worker and CLI versions.";
    if (code == "prompt_rejected")
        return "The CLI rejected this request. Review the message and selected model.";
    return "The CLI stopped without confirming a result. Check the thread and any changes before continuing.";
}

// "[Attached files ...]" reference list appended to the agent prompt; the
// stored message body stays clean (client renders chips from the JSON).
std::string attachment_refs(const std::string& attachments_json) {
    if (attachments_json.empty() || attachments_json == "[]") return "";
    auto atts = nlohmann::json::parse(attachments_json, nullptr, false);
    if (!atts.is_array() || atts.empty()) return "";
    std::string out = "\n\n[Attached files in the shared workspace:";
    bool any = false;
    for (auto& a : atts) {
        const std::string p = a.value("path", "");
        if (p.empty()) continue;
        out += "\n- " + p;
        any = true;
    }
    if (!any) return "";
    return out + "]\n";
}

} // namespace

std::string ChatService::post_agent_message(const std::string& sender_id,
                                            const std::string& target_id,
                                            const std::string& body,
                                            std::string* delivery_id_out) {
    if (delivery_id_out) delivery_id_out->clear();
    if (stopping_)
        throw std::invalid_argument("server is shutting down");
    auto sender = agents_.get_agent(sender_id);
    auto target = agents_.get_agent(target_id);
    if (!sender || !target)
        throw std::invalid_argument("unknown sender or target agent");
    // 2026-10-22 (improvements sweep): self-messaging creates a
    // degenerate pair thread {A,A} whose relay can never fire (the
    // replier guard blocks requester == replier). Reject at the hub —
    // the share path already blocks self-shares; message_agent now
    // matches.
    if (sender_id == target_id)
        throw std::invalid_argument("agent cannot message itself");

    // Dedup (2026-09-25, Chief's double-delivery report): an identical
    // (sender, target, body) inside the window is the sender retrying a
    // slow tool call, not a new message — drop the repeat so retries
    // can't double-post. 2026-10-22 (bug sweep B5): the drop now returns
    // the ORIGINAL thread + delivery id — a retrying sender gets a
    // working message_status handle to the message it already sent
    // (the hub used to report an empty id, and msg_send then claimed
    // state "queued" for a message that no longer existed).
    {
        std::lock_guard<std::mutex> lk(m_);
        const auto now = std::chrono::steady_clock::now();
        const auto win = std::chrono::seconds(dedup_window_s());
        while (!recent_agent_msgs_.empty() &&
               now - recent_agent_msgs_.front().at > win)
            recent_agent_msgs_.pop_front();
        for (const auto& r : recent_agent_msgs_) {
            if (r.sender == sender_id && r.target == target_id &&
                r.body == body) {
                std::fprintf(stderr,
                    "[chat] agent_msg dedup: %.8s -> %.8s identical body "
                    "within %ds — repeat dropped\n",
                    sender_id.c_str(), target_id.c_str(),
                    dedup_window_s());
                if (delivery_id_out) *delivery_id_out = r.delivery_id;
                return r.thread_id;
            }
        }
    }

    // 2026-10-22 (bug sweep 2): atomic find-or-create via the pair_key
    // UNIQUE index. The old list_threads scan + create_thread was a
    // check-then-act race — concurrent A→B and B→A messages created TWO
    // pair threads, and relay arming is keyed by pair thread id, so
    // replies split across the duplicates and broke delivery.
    const std::string tid = threads_.find_or_create_pair_thread(
        sender_id, target_id,
        sender->name + " <-> " + target->name).id;

    const std::string msg_id =
        threads_.add_message(tid, "agent", sender_id, body);
    record_relay(sender_id, tid);   // user-behalf pair msgs relay back
    // Read receipts (Phase 66c hook): sending implies read-to-own-message.
    if (auto m = threads_.get_message(msg_id))
        deliveries_.mark_read(tid, sender_id, msg_id, m->created_at);
    const std::string did =
        fan_in(tid, *target, sender->name,
               std::string(hivemind::msg_source::kAgentPrefix) +
                   sender->name,
               body, /*generation=*/1, sender_id, msg_id, "wake");
    {
        std::lock_guard<std::mutex> lk(m_);
        recent_agent_msgs_.push_back(
            {sender_id, target_id, body, tid, did,
             std::chrono::steady_clock::now()});
    }
    if (delivery_id_out) *delivery_id_out = did;
    return tid;
}

std::vector<hivemind::Delivery>
ChatService::delivery_status(const std::string& agent_id,
                             const std::string& delivery_id) {
    if (!delivery_id.empty()) {
        auto d = deliveries_.get(delivery_id);
        // Only the sender or the target may see a delivery.
        if (!d || (d->sender_agent_id != agent_id &&
                   d->target_agent_id != agent_id))
            return {};
        return {*d};
    }
    return deliveries_.sent_by(agent_id, 10);
}

std::vector<hivemind::Delivery>
ChatService::deliveries_list(const std::string& agent_id,
                             const std::string& state, int limit) {
    return deliveries_.list(agent_id, state, limit);
}

bool ChatService::delivery_is_read(const hivemind::Delivery& d) {
    if (d.source_message_id.empty()) return false;
    const auto mark = deliveries_.read_mark(d.thread_id, d.target_agent_id);
    if (!mark) return false;
    const auto msg = threads_.get_message(d.source_message_id);
    if (!msg) return false;
    return *mark >= msg->created_at;
}

void ChatService::user_mark_read(const std::string& thread_id) {
    const auto msgs = threads_.list_messages(thread_id);
    if (msgs.empty()) return;
    const auto& last = msgs.back();
    deliveries_.mark_read(thread_id, "user", last.id, last.created_at);
}

int ChatService::unread_for_user(const std::string& thread_id) {
    return threads_.count_non_user_since(
        thread_id, deliveries_.read_mark(thread_id, "user").value_or(""));
}

std::optional<std::string> ChatService::read_mark(
    const std::string& thread_id, const std::string& agent_id) {
    return deliveries_.read_mark(thread_id, agent_id);
}

std::chrono::seconds ChatService::relay_ttl() {
    const char* e = std::getenv("HIVEMIND_RELAY_TTL_S");
    const int v = e ? std::atoi(e) : 900;
    return std::chrono::seconds(v > 0 ? v : 900);
}

int ChatService::wake_ttl_s() {
    static const int v = [] {
        const char* e = std::getenv("HIVEMIND_WAKE_TTL_S");
        if (!e || !*e) return 86400;
        const int n = std::atoi(e);
        return n > 0 ? n : 86400;
    }();
    return v;
}

int ChatService::dedup_window_s() {
    static const int v = [] {
        const char* e = std::getenv("HIVEMIND_MSG_DEDUP_S");
        if (!e || !*e) return 30;
        const int n = std::atoi(e);
        return n >= 0 ? n : 30;
    }();
    return v;
}

void ChatService::record_relay(const std::string& sender_id,
                               const std::string& pair_tid) {
    // Which thread is the sender working in RIGHT NOW? message_agent
    // arrives mid-turn, so the sender has a live turn in by_task_.
    std::string turn_thread;
    {
        std::lock_guard<std::mutex> lk(m_);
        for (const auto& [_, t] : by_task_) {
            if (t->agent_id == sender_id && !t->done && !t->cancelling) {
                turn_thread = t->thread_id;
                break;
            }
        }
    }
    if (turn_thread.empty()) return;
    if (turn_thread == pair_tid) return;   // home must differ from the
                                           // pair thread (a "relay" into
                                           // the same thread would
                                           // double-post the reply)
    // Phase 66b: ANY thread kind is a valid relay home — the old
    // dm-only gate is why Chief's 21:00 ROUTINE check-ins never armed a
    // relay (2026-09-26 blind spot). Durable: the link survives a hub
    // restart (DeliveryStore), latest arm wins per pair thread.
    deliveries_.arm_relay(pair_tid, sender_id, turn_thread);
    std::fprintf(stderr,
        "[delivery] relay armed: pair %.8s -> home %.8s (requester %.8s)\n",
        pair_tid.c_str(), turn_thread.c_str(), sender_id.c_str());
}

std::string ChatService::maybe_fire_relay(const std::string& thread_id,
                                          const std::string& replier_id,
                                          const std::string& replier_name,
                                          const std::string& body,
                                          int generation) {
    // Durable one-shot (Phase 66b). 2026-10-22 (improvements sweep):
    // PEEK + validate BEFORE claiming. The old order consumed the link
    // first, so a failed home-thread/requester check burned the relay
    // and the mirror silently downgraded to pair-thread fan-in.
    const auto hit = deliveries_.peek_relay(thread_id, replier_id);
    if (!hit) return "";
    try {
        if (!threads_.get_thread(hit->home_thread_id)) return "";
        auto requester = agents_.get_agent(hit->requester_id);
        if (!requester) return "";
        // Claim after validation — consume_relay is atomic (bug sweep 2),
        // so a concurrent replier that beats us here wins and we skip.
        if (!deliveries_.consume_relay(thread_id, replier_id))
            return "";
        // Mirror the peer's reply into the requester's home thread
        // (attributed to the peer), then wake the requester there to
        // frame it. A BUSY requester just keeps the relay wake 'queued'
        // — the durable queue drains on idle; no hold-queue needed.
        const std::string mirror_id = threads_.add_message(
            hit->home_thread_id, "agent", replier_id, body);
        std::fprintf(stderr,
            "[delivery] relay fired: %.8s's reply -> home %.8s "
            "(requester %.8s)\n",
            replier_id.c_str(), hit->home_thread_id.c_str(),
            hit->requester_id.c_str());
        fan_in(hit->home_thread_id, *requester, replier_name,
               std::string(hivemind::msg_source::kAgentPrefix) +
                   replier_name,
               body, generation + 1, replier_id, mirror_id, "relay");
        return hit->requester_id;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[delivery] relay ERROR: %s\n", e.what());
        return "";
    }
}

bool ChatService::agent_busy(const std::string& agent_id) {
    std::lock_guard<std::mutex> lk(m_);
    return agent_busy_locked(agent_id);
}

bool ChatService::agent_busy_locked(const std::string& agent_id) const {
    // Stop disables tools immediately, but the worker still owns the task
    // until its result arrives. complete_turn or the watchdog drains the queue.
    for (const auto& [_, turns] : live_)
        for (const auto& t : turns)
            if (t->agent_id == agent_id && !t->done)
                return true;
    return false;
}

void ChatService::on_agent_ready(const std::string& agent_id) {
    // Agent reported "ready" (spawn/reconnect): drain its durable queue.
    drain_agent(agent_id);
}

void ChatService::drain_agent(const std::string& agent_id) {
    try_dispatch(agent_id);
    evaluate_agent_idle(agent_id);
}

void ChatService::evaluate_agent_idle(const std::string& agent_id) {
    if (!triggers_ || stopping_) return;
    {
        std::lock_guard<std::mutex> lk(m_);
        if (agent_busy_locked(agent_id)) return;
    }
    // Idle means all work is finished, not merely the gap between two
    // queued turns. try_dispatch() runs immediately before this hook.
    if (deliveries_.oldest_queued(agent_id)) return;

    std::vector<EventTrigger> pending;
    try {
        // Background completion creates its own normal wake/turn. Waiting
        // for both the process count and that turn prevents premature idle.
        if (triggers_->background_active(agent_id) > 0) return;
        pending = triggers_->claim("agent_idle", agent_id);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[trigger] claim failed for %.8s: %s\n",
                     agent_id.c_str(), e.what());
        return;
    }
    for (const auto& trigger : pending) {
        auto watcher = agents_.get_agent(trigger.agent_id);
        auto watched = agents_.get_agent(trigger.target_agent_id);
        if (!watcher || !watched ||
            !threads_.get_thread(trigger.thread_id)) {
            // The roster/thread was deleted concurrently with the event.
            // There is no valid recipient; retire the claimed row.
            triggers_->complete(trigger.id);
            continue;
        }
        std::string body =
            "Event trigger fired.\n"
            "Trigger: " + trigger.id + "\n"
            "Event: agent_idle\n"
            "Watched agent: " + watched->name +
                " (" + watched->id + ")\n"
            "State: idle\n"
            "The watched agent has no live turn, queued wake, or active "
            "background process.";
        if (!trigger.prompt.empty())
            body += "\n\nInstructions:\n" + trigger.prompt;
        try {
            post_user_message(trigger.thread_id, body, "[]",
                std::string(hivemind::msg_source::kAgentIdleTrigger));
            triggers_->complete(trigger.id);
            std::fprintf(stderr,
                "[trigger] agent_idle %.8s -> watcher %.8s (trigger %.8s)\n",
                agent_id.c_str(), watcher->id.c_str(), trigger.id.c_str());
        } catch (const std::exception& e) {
            triggers_->release(trigger.id);
            std::fprintf(stderr,
                "[trigger] delivery failed for %.8s: %s; subscription retained\n",
                trigger.id.c_str(), e.what());
        }
    }
}

std::string ChatService::fan_in(const std::string& thread_id,
                         const RosterAgent& agent,
                         const std::string& sender_label,
                         const std::string& source,
                         const std::string& body,
                         int generation,
                         const std::string& sender_id,
                         const std::string& source_message_id,
                         const std::string& kind) {
    if (stopping_) return "";

    // Idempotency (Phase 66b): a queued/dispatched wake for the same
    // (target, source message) suppresses the duplicate — replaces the
    // content-window dedup on the wake path.
    if (deliveries_.has_live_wake(agent.id, source_message_id)) {
        std::fprintf(stderr,
            "[delivery] wake suppressed (dup): -> %.8s msg %.8s\n",
            agent.id.c_str(), source_message_id.c_str());
        return "";
    }

    hivemind::Delivery d;
    d.kind              = kind;
    d.thread_id         = thread_id;
    d.target_agent_id   = agent.id;
    d.sender_agent_id   = sender_id;
    d.sender_label      = sender_label;
    d.source            = source;
    d.body              = body;
    d.generation        = generation;
    d.source_message_id = source_message_id;
    const std::string id = deliveries_.enqueue(std::move(d));
    std::fprintf(stderr,
        "[delivery] queued %.8s (%s): -> %.8s thread %.8s gen %d\n",
        id.c_str(), kind.c_str(), agent.id.c_str(), thread_id.c_str(),
        generation);
    try_dispatch(agent.id);
    return id;
}

namespace {
/// §MsgStatus (2026-10-22): agent-facing id+marker line appended to
/// every wake segment. The ids make the segment addressable for the
/// message_mark tool (agents see wakes, not raw thread JSON, so this
/// is the ONLY place they learn message ids); the MARKED clause is
/// rendered from the LIVE message row at dispatch time — a claim/done
/// set after enqueue still shows, which is the whole point (stops
/// redelivery and parallel-session re-runs; QueenBee bug classes 1+4).
std::string wake_status_line(ThreadStore& threads,
                             const std::string& thread_id,
                             const std::string& source_message_id) {
    if (source_message_id.empty()) return {};
    const auto m = threads.get_message(source_message_id);
    if (!m) return {};
    std::string out = "(thread " + thread_id + ", msg " + m->id;
    if (m->status.empty())
        return out + ") ";
    out += ") MARKED " + m->status + " by " + m->status_by + " @ " +
           m->status_at;
    if (!m->status_note.empty()) out += " — \"" + m->status_note + "\"";
    return out + " — do NOT redo this work. ";
}
}  // namespace

void ChatService::try_dispatch(const std::string& agent_id) {
    if (stopping_) return;
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (agent_busy_locked(agent_id)) return;
        }
        // Lock released before stores (Phase 52 ordering).
        const auto d = deliveries_.oldest_queued(agent_id);
        if (!d) return;
        auto agent = agents_.get_agent(agent_id);
        if (!agent) {
            deliveries_.mark_dropped(d->id, "agent deleted");
            std::fprintf(stderr,
                "[delivery] dropped %.8s: agent %.8s gone\n",
                d->id.c_str(), agent_id.c_str());
            continue;
        }
        if (!threads_.get_thread(d->thread_id)) {
            deliveries_.mark_dropped(d->id, "thread deleted");
            std::fprintf(stderr,
                "[delivery] dropped %.8s: thread %.8s gone\n",
                d->id.c_str(), d->thread_id.c_str());
            continue;
        }

        // Phase 65a/65b gates, checked AT DISPATCH TIME (a mute set
        // while the wake was queued still applies). Generation-0
        // (user/nudge) wakes are never gated. A refusal is RECORDED on
        // the row — no more silent gates.
        if (d->generation > 0) {
            bool muted = false, allowed = true, just_tripped = false;
            {
                std::lock_guard<std::mutex> lk(m_);
                muted = is_muted_locked(d->thread_id, agent_id);
                if (!muted)
                    allowed = circuit_allow_locked(d->thread_id,
                                                   &just_tripped);
            }
            if (muted) {
                deliveries_.mark_dropped(d->id, "muted");
                std::fprintf(stderr,
                    "[delivery] dropped %.8s (muted): -> %.8s thread %.8s\n",
                    d->id.c_str(), agent_id.c_str(), d->thread_id.c_str());
                continue;
            }
            if (!allowed) {
                deliveries_.mark_dropped(d->id, "circuit breaker");
                std::fprintf(stderr,
                    "[delivery] dropped %.8s (circuit breaker): -> %.8s "
                    "thread %.8s\n",
                    d->id.c_str(), agent_id.c_str(), d->thread_id.c_str());
                if (just_tripped) {
                    try {
                        threads_.add_message(d->thread_id, "system",
                            "hivemind",
                            "*(circuit breaker tripped — too many agent "
                            "turns in this thread; agent fan-in paused. "
                            "Send a message to resume.)*");
                    } catch (...) {}
                }
                continue;
            }
        }

        // The agent's hive-brain conversation (persisted on the worker's
        // /workspace volume) IS the context - each task carries ONLY the
        // new message. DO NOT add a thread-history backlog (v1 lesson).
        //
        // 2026-10-03 stray-fire fix (Plan.md): every wake carries a
        // header rendered from the STORED source + created_at — the
        // delivery row's created_at is stamped at ENQUEUE, so a wake
        // queued at 01:00 and dispatched at 09:00 (worker offline,
        // was-queued drain) still reads as the 01:00 message. The
        // brain keeps ONE shared, untimestamped conversation across
        // all of the agent's threads (HoneyBee's ~15 phantom routine
        // re-fires); an explicit UTC source+time stamp makes old
        // context self-evidently old and says WHICH channel it came
        // on. Voice wakes additionally carry the TTS channel hint
        // (moved here server-side from the Android OUTGOING_PREFIX).
        //
        // 2026-10-04 queue-join (Plan.md): when the sender bursts several
        // messages while the agent is busy, the wakes queue and used to
        // drain as N sequential turns — N LLM calls and the agent could
        // act on message 1 before seeing the correction in message 3.
        // Queued wakes in the SAME thread at the SAME fan-in depth now
        // JOIN into one prompt — for user bursts (gen 0) and agent
        // fan-in bursts (gen>0, lee 2026-10-04) alike: one task, one
        // turn, each segment keeping its own [source @ enqueue-time]
        // header. Every joined row is stamped with the SAME task_id, so
        // completion/watchdog/cancel paths transition all of them
        // (DeliveryStore::find_all_by_task). Generation-scoped because
        // complete_turn's fan-in continuation is depth+1. The mute/
        // circuit gates above already ran on the head row and the state
        // is per (thread, agent), so every same-thread join member
        // shares the verdict. The circuit breaker counts DISPATCHES
        // (turns), not messages — a joined batch is one turn, so an
        // A→B→A ping-pong still trips at the same turn rate.
        constexpr int kMaxJoin = 10;   // same cap as the phone fold
        std::vector<std::string> joined_ids{d->id};
        std::vector<std::string> sources{d->source_message_id};
        std::string prompt =
            hivemind::render_message_header(d->source, d->created_at) +
            wake_status_line(threads_, d->thread_id, d->source_message_id) +
            d->body;
        bool any_voice = (d->source == hivemind::msg_source::kVoiceApp);
        {
            auto join_set = deliveries_.queued_for_thread(
                agent_id, d->thread_id, d->generation, kMaxJoin);
            if (join_set.size() > 1) {
                prompt.clear();
                for (const auto& j : join_set) {
                    prompt += hivemind::render_message_header(
                                  j.source, j.created_at) +
                              wake_status_line(threads_, j.thread_id,
                                               j.source_message_id) +
                              j.body + "\n\n";
                    if (j.id != d->id) {
                        joined_ids.push_back(j.id);
                        sources.push_back(j.source_message_id);
                    }
                    any_voice = any_voice ||
                                (j.source == hivemind::msg_source::kVoiceApp);
                }
                // Drop the trailing blank line between segments.
                prompt.resize(prompt.size() >= 2 ? prompt.size() - 2 : 0);
            }
        }
        if (any_voice)
            prompt += "\n" + std::string(hivemind::kVoiceChannelHint);

        auto live = std::make_shared<LiveTurn>();
        live->source_message_ids = std::move(sources);
        live->thread_id  = d->thread_id;
        live->agent_id   = agent->id;
        live->agent_name = agent->name;
        live->worker     = agent->worker;
        live->generation = d->generation;

        // 2026-10-22 (bug sweep B2): claim the idle transition BEFORE
        // dispatching. The old code checked agent_busy_locked, released
        // m_, and inserted the LiveTurn only after hub_.dispatch
        // returned — two concurrent try_dispatch callers (a burst of
        // POSTs on different HTTP threads; complete_turn on the WS
        // thread racing a POST) both saw the agent idle, both read the
        // same still-'queued' head row, and BOTH dispatched it: two
        // live turns for one wake, two replies in the thread. Inserting
        // the turn under m_ first makes the loser see busy and back
        // off; the winner's completion drains the queue.
        // dispatch_m_ (2026-10-22, improvements sweep) makes the
        // double-dispatch race structurally impossible: only one
        // claim->dispatch transition per agent can be in flight.
        std::lock_guard<std::mutex> dlk(dispatch_m_);
        {
            std::lock_guard<std::mutex> lk(m_);
            if (agent_busy_locked(agent_id))
                return;   // lost the race — the winner drains the queue
            auto& vec = live_[d->thread_id];
            vec.erase(std::remove_if(vec.begin(), vec.end(),
                                     [](const auto& t) { return t->done; }),
                      vec.end());
            if (vec.size() >= kMaxLivePerThread)
                vec.erase(vec.begin());
            vec.push_back(live);
        }

        std::string task_id;
        try {
                task_id = "cli-" + hivemind::db::uuid_v4();
                deliveries_.claim_cli(joined_ids, task_id);
                {
                    std::lock_guard lk(m_);
                    live->task_id = task_id;
                    by_task_[task_id] = live;
                }
                if (!hub_.dispatch_cli(*agent,d->thread_id,prompt,task_id)) {
                    deliveries_.release_cli(task_id);
                    std::lock_guard lk(m_);
                    by_task_.erase(task_id);
                    task_id.clear();
                } else {
                    bool cancelled;
                    { std::lock_guard lk(m_); cancelled = live->cancelling; }
                    if (cancelled) {
                        deliveries_.request_cancel(task_id);
                        hub_.cancel_agent(*agent, d->thread_id, task_id);
                    }
                }

        } catch (const std::exception& e) {
            // 2026-10-22 (bug sweep B1): dispatch must never take the
            // queue down with it. WorkerChannel::send frame.dump()
            // throws type_error.316 on invalid UTF-8 anywhere in the
            // frame; without containment the throw escaped try_dispatch
            // (the POST 500'd AFTER storing the message) and the poison
            // row stayed queued — head-of-line blocking the agent's
            // whole queue, the identical error re-thrown on every later
            // dispatch, until the wake TTL (2026-10-02 incident). The
            // ingress sanitizer (Utf8.h) makes this rare; this catch is
            // the belt to its suspenders: fail the joined rows visibly,
            // drop the claim, and move on to the next queued wake.
            std::fprintf(stderr,
                "[delivery] dispatch ERROR %.8s (-> %.8s): %s\n",
                d->id.c_str(), agent_id.c_str(), e.what());
            {
                std::lock_guard<std::mutex> lk(m_);
                by_task_.erase(task_id);
                auto& vec = live_[d->thread_id];
                vec.erase(std::remove_if(vec.begin(), vec.end(),
                        [&](const auto& t) { return t.get() == live.get(); }),
                    vec.end());
            }
            for (const auto& jid : joined_ids)
                deliveries_.mark_error(jid,
                    std::string{"dispatch: "} + e.what());
            continue;
        }
        if (task_id.empty()) {
            // Worker offline: leave the row QUEUED (durable — it drains
            // when the worker reconnects and the agent reports ready).
            // Visibility system message, same as the old inline path.
            std::fprintf(stderr,
                "[delivery] dispatch deferred %.8s: runtime not ready "
                "(-> %.8s)\n", d->id.c_str(), agent_id.c_str());
            {
                std::lock_guard<std::mutex> lk(m_);
                live->activity_kind = "queued";
                live->done = true;   // stays visible in activity()
            }
            post_dispatch_deferred_notice(d->thread_id, agent->name);
            return;   // everything for this agent will fail the same way
        }

        return;   // ONE wake per idle transition
    }
}

std::string ChatService::post_user_message(const std::string& thread_id,
                                           const std::string& body,
                                           const std::string& attachments_json,
                                           const std::string& source) {
    if (stopping_)
        throw std::invalid_argument("server is shutting down");
    auto thread = threads_.get_thread(thread_id);
    if (!thread)
        throw std::invalid_argument("thread not found: " + thread_id);

    // ── Phone-notification fold (2026-10-01) ────────────────────
    // Notifications relayed by the phone app (POST /api/notifications)
    // sit in this thread as SILENT system messages — never dispatched
    // on their own. Fold the ones posted since the previous user
    // message into THIS wake's prompt, so the agent can answer "what
    // did I get?" without a turn per notification. Selection is pure
    // thread geometry (the trailing [phone · block after the last
    // user message) — no watermark state, restart-safe.
    std::string notify_block;
    {
        bool has_more = false;
        auto recent = threads_.list_messages_window(thread_id, "", 50, has_more);
        // Each folded row gets its OWN rendered header (phone source +
        // the row's STORED created_at) so old notifications are
        // visibly old in context — the fold's blanket "since we last
        // spoke" is not a timestamp (Plan.md §3.4). The in-body
        // "[phone · app]" tag stays: it is the fold's selection marker.
        std::vector<std::pair<std::string, std::string>> pending;
        for (auto it = recent.rbegin(); it != recent.rend(); ++it) {
            if (it->sender_kind == "user") break;
            // 2026-10-22 (improvements sweep): an agent reply newer
            // than the notifications means they were already handled —
            // stop there instead of folding stale ones into the next
            // wake (double context for the user).
            if (it->sender_kind == "agent") break;
            if (it->sender_kind == "system" &&
                it->body.rfind("[phone ", 0) == 0)
                pending.emplace_back(it->created_at, it->body);
        }
        if (!pending.empty()) {
            constexpr size_t kMaxFold = 10;
            if (pending.size() > kMaxFold)
                pending.erase(pending.begin(),
                          pending.begin() + (pending.size() - kMaxFold));
            std::reverse(pending.begin(), pending.end());
            std::string joined;
            for (const auto& [at, body] : pending)
                joined += "  " +
                    hivemind::render_message_header(
                        hivemind::msg_source::kPhone, at) +
                    body + "\n";
            notify_block =
                "Phone notifications since we last spoke:\n" + joined + "\n";
            std::fprintf(stderr,
                "[notify] folded %zu phone notification(s) into wake, "
                "thread %.8s\n", pending.size(), thread_id.c_str());
        }
    }
    std::string msg_id =
        threads_.add_message(thread_id, "user", "", body, attachments_json);

    // Phase 65a/65b: a user message is the explicit "speak now" signal —
    // lift the thread mute, every participant's agent mute, and reset the
    // circuit breaker BEFORE the generation-0 fan-in below.
    {
        std::lock_guard<std::mutex> lk(m_);
        unmute_thread_locked(thread_id, thread->agent_ids);
    }

    const std::string prompt_body =
        (notify_block.empty() ? "" : notify_block) +
        body + attachment_refs(attachments_json);

    for (const auto& agent_id : thread->agent_ids) {
        auto agent = agents_.get_agent(agent_id);
        if (!agent) continue;
        fan_in(thread_id, *agent, "You", source, prompt_body,
               /*generation=*/0, "", msg_id, "wake");
    }
    return msg_id;
}

std::string ChatService::post_nudge(const std::string& thread_id,
                                    const std::string& body) {
    if (stopping_)
        throw std::invalid_argument("server is shutting down");
    auto thread = threads_.get_thread(thread_id);
    if (!thread)
        throw std::invalid_argument("thread not found: " + thread_id);

    std::string msg_id =
        threads_.add_message(thread_id, "system", "hivemind", body);

    for (const auto& agent_id : thread->agent_ids) {
        auto agent = agents_.get_agent(agent_id);
        if (!agent) continue;
        fan_in(thread_id, *agent, "HiveMind",
               std::string(hivemind::msg_source::kSystem), body,
               /*generation=*/0, "", msg_id, "wake");
    }
    return msg_id;
}

std::string ChatService::post_agent_nudge(const std::string& thread_id,
                                          const std::string& agent_id,
                                          const std::string& body) {
    if (stopping_)
        throw std::invalid_argument("server is shutting down");
    auto thread = threads_.get_thread(thread_id);
    if (!thread)
        throw std::invalid_argument("thread not found: " + thread_id);
    if (std::find(thread->agent_ids.begin(), thread->agent_ids.end(),
                  agent_id) == thread->agent_ids.end()) {
        throw std::invalid_argument("agent is not a thread participant");
    }
    auto agent = agents_.get_agent(agent_id);
    if (!agent) throw std::invalid_argument("agent not found: " + agent_id);

    std::string msg_id =
        threads_.add_message(thread_id, "system", "hivemind", body);
    fan_in(thread_id, *agent, "HiveMind",
           std::string(hivemind::msg_source::kSystem), body,
           /*generation=*/0, "", msg_id, "wake");
    return msg_id;
}

// -- HubRouter callbacks -------------------------------------------------

void ChatService::restore_cli() {
    for (const auto& row : deliveries_.pending_cli()) {
        if (auto it = by_task_.find(row.task_id); it != by_task_.end()) {
            it->second->source_message_ids.push_back(row.source_message_id);
            continue;
        }
        auto a=agents_.get_agent(row.target_agent_id);
        if (!a || a->cli.empty()) {
            deliveries_.mark_error(row.id,"CLI placement no longer available");
            continue;
        }
        auto t=std::make_shared<LiveTurn>();
        t->agent_id=a->id; t->agent_name=a->name; t->worker=a->worker;
        t->thread_id=row.thread_id; t->generation=row.generation; t->task_id=row.task_id;
        t->source_message_ids.push_back(row.source_message_id);
        t->cancelling = row.stage == "cancelling";
        if (t->cancelling) t->cancel_started = std::chrono::steady_clock::now();
        t->activity_kind = t->cancelling ? "cancelling" : "recovering";
        by_task_[row.task_id]=t;
        live_[row.thread_id].push_back(t);
    }
}

bool ChatService::can_control_turn(const std::string& task, const std::string& agent,
                                 const std::string& worker, const std::string& thread) {
    std::lock_guard lock(m_);
    auto it = by_task_.find(task);
    return it != by_task_.end() && !it->second->done && !it->second->cancelling &&
        it->second->agent_id == agent && it->second->worker == worker &&
        !thread.empty() && it->second->thread_id == thread;
}

bool ChatService::owns_turn(const std::string& task, const std::string& agent,
                             const std::string& worker, const std::string& thread) {
    std::lock_guard lk(m_);
    auto it=by_task_.find(task);
    return it!=by_task_.end() && it->second->agent_id==agent && it->second->worker==worker &&
           (thread.empty() || it->second->thread_id==thread);
}

void ChatService::acknowledge(const std::string& task, const std::string& stage, const std::string& code) {
    deliveries_.acknowledge(task, stage, code);
    std::lock_guard lk(m_);
    if (auto it=by_task_.find(task); it!=by_task_.end()) {
        if (it->second->cancelling) return;
        it->second->error_code=code;
        if(stage=="started")it->second->can_steer=true;
        if(stage=="completed")it->second->can_steer=false;
        it->second->activity_kind=stage;
        it->second->last_activity=std::chrono::steady_clock::now();
    }
}

bool ChatService::append_delta(const std::string& task_id,
                               const std::string& text, uint64_t sequence, bool snapshot) {
    std::lock_guard<std::mutex> lk(m_);
    auto it = by_task_.find(task_id);
    if (it != by_task_.end()) {
        auto& turn = it->second;
        // A matching worker snapshot proves that a slow tool still owns
        // this turn. Only unconfirmed cancellations are eligible for retirement.
        if (turn->cancelling && snapshot)
            turn->cancel_started = std::chrono::steady_clock::now();
        if (turn->cancelling || turn->done) return true;
        if (snapshot) {
            if (sequence < turn->sequence) return true;
            turn->partial.clear();
        } else if (sequence) {
            if (sequence <= turn->sequence) return true;
            if (sequence != turn->sequence + 1) return false;
        }
        turn->sequence = sequence;
        turn->last_activity = std::chrono::steady_clock::now();
        turn->activity_kind = "assistant_delta";
        turn->activity_detail.clear();
        turn->stalled = false;
        turn->stall_notified = false;
        auto& p = turn->partial;
        if (p.size() < kMaxPartial) {
            auto n=std::min(text.size(),kMaxPartial-p.size());
            while(n && n<text.size() && (text[n]&0xc0)==0x80)--n;
            p.append(text,0,n);
        }
    }
    return true;
}

void ChatService::note_progress(const std::string& task_id,
                                const std::string& kind,
                                const std::string& tool,
                                const std::string& detail) {
    if (kind.empty()) return;
    std::lock_guard<std::mutex> lk(m_);
    auto it = by_task_.find(task_id);
    if (it == by_task_.end() || it->second->done ||
        it->second->cancelling)
        return;
    auto& turn = it->second;
    turn->last_activity = std::chrono::steady_clock::now();
    turn->activity_kind = kind;
    turn->activity_detail = detail;
    // Bound worker-supplied diagnostic text without splitting UTF-8.
    if (turn->activity_detail.size() > 512) {
        size_t cut = 512;
        while (cut > 0 &&
               (static_cast<unsigned char>(turn->activity_detail[cut]) &
                0xC0) == 0x80)
            --cut;
        turn->activity_detail.resize(cut);
    }
    if (kind == "tool_call" && !tool.empty()) {
        if (turn->last_tool == tool)
            ++turn->repeated_tool_calls;
        else {
            turn->last_tool = tool;
            turn->repeated_tool_calls = 1;
        }
    }
    turn->stalled = false;
    turn->stall_notified = false;
}

void ChatService::post_turn_attachment(
        const std::string& task_id, const std::string& thread_id,
        const std::string& agent_id, const std::string& attachments_json) {
    if (attachments_json.empty() || attachments_json == "[]") return;
    if (thread_id.empty() || agent_id.empty()) return;
    note_progress(task_id, "attachment");
    try {
        if (!threads_.get_thread(thread_id)) return;   // deleted mid-turn
        const std::string msg_id = threads_.add_message(
            thread_id, "agent", agent_id, "*(attached a file)*",
            attachments_json);
        // Same correlation trail as complete_turn's reply journal; the
        // stored body stays raw and no user-facing surface renders it.
        std::fprintf(stderr, "[header] %sthread %.8s task %.12s "
            "(mid-turn attachment)\n",
            hivemind::render_message_header(
                std::string(hivemind::msg_source::kAgentPrefix) +
                    agent_id,
                hivemind::db::iso_now()).c_str(),
            thread_id.c_str(), task_id.c_str());
        // Posting implies read-to-own-message (same as complete_turn) —
        // the attachment message must never count as unread for its
        // sender.
        if (auto m = threads_.get_message(msg_id))
            deliveries_.mark_read(thread_id, agent_id, msg_id,
                                  m->created_at);
    } catch (const std::exception& e) {
        std::fprintf(stderr,
            "[chat] ERROR posting mid-turn attachment to thread %.8s: %s\n",
            thread_id.c_str(), e.what());
    }
}

void ChatService::complete_turn(const std::string& task_id,
                                const std::string& body,
                                const std::string& error,
                                const std::string& attachments_json,
                                const std::string& stats_json) {
    std::shared_ptr<LiveTurn> live;
    bool suppress = false;   // 2026-10-01: cancel raced with completion
    {
        std::lock_guard<std::mutex> lk(m_);
        auto it = by_task_.find(task_id);
        if (it != by_task_.end()) {
            live = it->second;
            by_task_.erase(it);
            if (live->cancelling) {
                // cancel_thread/cancel_agent_turns got here first: the
                // cancel path owns the user-facing record (delivery row
                // marked cancelling + flush_partial's *(interrupted)*
                // note). Appending the full body too double-posts the
                // reply (Bob 2026-10-01: both copies landed 1s apart).
                live->done = true;
                suppress = true;
            } else {
                // Claim the single reply slot BEFORE appending so a
                // cancel landing mid-append can't flush a duplicate.
                live->reply_posted = true;
            }
        }
    }
    if (suppress) {
        // Close every joined row only once the worker has retired the turn.
        for (auto& d : deliveries_.find_all_by_task(task_id))
            deliveries_.mark_dropped(d.id, "cancelled");
        // Phase 67.2 still holds: Stop releases the durable queue even
        // when the cancelled turn's own result is what freed the agent.
        drain_agent(live->agent_id);
        return;
    }
    if (!live) return;  // Only a recovered or active claim can post a reply.
    const std::string thread_id  = live->thread_id;
    const std::string agent_id   = live->agent_id;
    const std::string agent_name = live->agent_name;
    const int generation         = live->generation;

    // Exec audit: turns are the unit of agent activity in the worker
    // architecture (NDJSON stdio turns replaced per-command container
    // execs, which starved this table — System page flatlined 2026-08-29).
    // Log every completed turn so execs_24h / avg_ms / last_exec move.
    {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - live->started).count();
        const bool to = error.find("timed out") != std::string::npos ||
                        error.find("timeout")   != std::string::npos;
        try {
            ContainerManager::exec_audit().log(agent_id, "<agent turn>",
                                               error.empty() ? 0 : 1, to, ms,
                                               live->worker);
        } catch (...) {}
    }

    std::string out = body;
    const bool failed = !error.empty();
    if (failed) {
        std::lock_guard lk(m_);
        live->error = turn_notice(live->error_code);
        if (!out.empty()) out += "\n\n";
        out += agent_name + " — " + live->error;
    }

    // Post only substantive output; silent context-only turns (the common
    // agent->agent fan-in terminator) don't flood the thread. Phase 35:
    // a turn whose only output is an ATTACHMENT still posts — otherwise
    // the file the agent attached would silently vanish.
    const bool has_atts = !attachments_json.empty() &&
                          attachments_json != "[]";
    if (out.empty() && has_atts) out = "*(attached a file)*";
    std::string last_reply_id;   // for fan-in source tagging (Phase 66b)
    if ((!out.empty() && out != "(agent produced no output)") || has_atts) {
        bool posted = false;
        for (int attempt = 0; attempt < 2 && !posted; ++attempt) {
            try {
                last_reply_id = threads_.add_message(thread_id, failed ? "system" : "agent",
                                                     failed ? "hivemind" : agent_id, out,
                                                     attachments_json,
                                                     stats_json, task_id.substr(4));
                posted = true;
            } catch (const std::exception& e) {
                std::fprintf(stderr,
                    "[chat] ERROR posting reply to thread %.8s "
                    "(attempt %d): %s\n",
                    thread_id.c_str(), attempt + 1, e.what());
            }
        }
        if (!posted) {
            std::lock_guard lk(m_);
            // Request the cached result on the next heartbeat. Never resubmit.
            live->activity_kind = "persisting";
            live->reply_posted = false;
            by_task_[task_id] = live;
            return;
        } else if (!failed) {
            // 2026-10-04 (Plan.md §3.6): the response side of the
            // header trail — every posted reply is journaled with a
            // rendered [agent:<name> @ <time>] stamp so a reply can
            // always be correlated with the wake that produced it.
            // Hub journal only; the stored body stays raw and no
            // user-facing surface renders this.
            std::fprintf(stderr, "[header] %sthread %.8s task %.12s\n",
                hivemind::render_message_header(
                    std::string(hivemind::msg_source::kAgentPrefix) +
                        agent_name,
                    hivemind::db::iso_now()).c_str(),
                thread_id.c_str(), task_id.c_str());
            // Relay fires on ANY posted reply — the 2026-09-23 probe
            // proved the bug: Honey's "RELAY-PROBE-OK … acknowledged"
            // reply was ack-only, and with the hook behind the ack guard
            // the answer never reached the user's DM. An ack-looking peer
            // reply IS the answer the user is waiting for; ack-only must
            // gate ONLY the fan-in continuation below (65c).
            // Read receipts: posting implies read-to-own-message.
            if (auto m = threads_.get_message(last_reply_id))
                deliveries_.mark_read(thread_id, agent_id, last_reply_id,
                                      m->created_at);
            // Single wake path (Phase 66b): when a relay fires for
            // this reply, the requester's pair-thread fan-in below is
            // suppressed — the relay wake in the home thread is the
            // ONLY wake (kills the 2026-09-25 duplicate deliveries).
            const std::string relayed_to =
                maybe_fire_relay(thread_id, agent_id, agent_name, out,
                                 generation);
            if (generation < kMaxFanInGenerations &&
                !hivemind::fanin_is_ack_only(out)) {   // 65c: acks post
                                                       // but never fan
            try {
                auto thread = threads_.get_thread(thread_id);
                if (thread) {
                    if (thread->agent_ids.size() > 2) {
                        // 65h: >2-agent threads — fan in ONLY to peers
                        // explicitly addressed (@Name / [to:Name]).
                        // Undirected replies are visible in the thread
                        // but task nobody (storm fix 2026-09-16: N-1
                        // branching made broadcast exponential).
                        std::vector<std::pair<std::string, std::string>>
                            candidates;
                        for (const auto& peer_id : thread->agent_ids) {
                            if (peer_id == agent_id) continue;
                            auto peer = agents_.get_agent(peer_id);
                            if (peer)
                                candidates.emplace_back(peer->id,
                                                        peer->name);
                        }
                        for (const auto& pid :
                                 hivemind::fanin_mentioned_ids(out,
                                                               candidates)) {
                            if (pid == relayed_to) continue;
                            auto peer = agents_.get_agent(pid);
                            if (peer)
                                fan_in(thread_id, *peer, agent_name,
                                       std::string(
                                           hivemind::msg_source::kAgentPrefix) +
                                           agent_name,
                                       out, generation + 1, agent_id,
                                       last_reply_id, "wake");
                        }
                    } else {
                        // 2-agent threads: broadcast is self-damping
                        // (branching factor 1) — keep it.
                        for (const auto& peer_id : thread->agent_ids) {
                            if (peer_id == agent_id) continue;
                            if (peer_id == relayed_to) continue;
                            auto peer = agents_.get_agent(peer_id);
                            if (peer)
                                fan_in(thread_id, *peer, agent_name,
                                       std::string(
                                           hivemind::msg_source::kAgentPrefix) +
                                           agent_name,
                                       out, generation + 1, agent_id,
                                       last_reply_id, "wake");
                        }
                    }
                }
            } catch (...) { /* thread deleted mid-turn */ }
            }
        }
    }
    {
        // 2026-10-22 (bug sweep B3): done was written OUTSIDE m_ here —
        // a data race with every other LiveTurn state reader/writer
        // (watchdog, busy(), flush_partial all take m_).
        std::lock_guard<std::mutex> lk(m_);
        live->done = true;
    }
    // Phase 66b: close out the delivery row that drove this turn (if
    // any) and advance the agent's read mark to the wake's source
    // message — the agent demonstrably consumed it (it WAS the prompt).
    // Queue-join (Plan.md, 2026-10-04): one task may carry several
    // joined generation-0 rows — close out EVERY row, advancing the
    // read mark past each wake's source message.
    for (auto& d : deliveries_.find_all_by_task(task_id)) {
        if (failed) deliveries_.mark_error(d.id,live->error);
        else deliveries_.mark_done(d.id);
        if (!d.source_message_id.empty())
            if (auto m = threads_.get_message(d.source_message_id))
                deliveries_.mark_read(thread_id, agent_id,
                                      d.source_message_id, m->created_at);
    }
    // Drain the next queued wake before evaluating agent_idle.
    drain_agent(agent_id);
}

// -- polling / control ---------------------------------------------------

std::vector<ChatService::LiveTurn>
ChatService::activity(const std::string& thread_id) {
    std::lock_guard<std::mutex> lk(m_);
    std::vector<LiveTurn> out;
    auto it = live_.find(thread_id);
    if (it != live_.end())
        for (const auto& t : it->second) out.push_back(*t);
    return out;
}

bool ChatService::busy(const std::string& thread_id) {
    std::lock_guard<std::mutex> lk(m_);
    auto it = live_.find(thread_id);
    if (it == live_.end()) return false;
    for (const auto& t : it->second)
        if (!t->done) return true;
    return false;
}

std::unordered_map<std::string, ChatService::LiveTurn>
ChatService::agent_activity() {
    std::lock_guard<std::mutex> lk(m_);
    std::unordered_map<std::string, LiveTurn> out;
    for (const auto& kv : live_)
        for (const auto& t : kv.second)
            if (!t->done) out[t->agent_id] = *t;
    return out;
}

void ChatService::quiesce() { stopping_ = true; }

// ── Turn maintenance and stall observation ──────────────────────────

int ChatService::stall_notify_s() {
    static const int v = [] {
        const char* e = std::getenv("HIVEMIND_STALL_NOTIFY_S");
        if (!e || !*e) return 300;
        const int n = std::atoi(e);
        return n >= 0 ? n : 300;
    }();
    return v;
}

int ChatService::cancel_grace_s() {
    static const int v = [] {
        const char* e = std::getenv("HIVEMIND_CANCEL_GRACE_S");
        if (!e || !*e) return 90;
        const int n = std::atoi(e);
        return n > 0 ? n : 90;
    }();
    return v;
}

void ChatService::start_watchdog() {
    // Even with notifications disabled this thread must retain explicit-
    // cancel recovery and TTL maintenance (2026-11-11 Option 4).
    watchdog_ = std::thread([this] { watchdog_loop(); });
}

ChatService::~ChatService() {
    stopping_ = true;
    if (watchdog_.joinable()) watchdog_.join();
}

void ChatService::watchdog_loop() {
    while (!stopping_) {
        // 60s tick, but wake promptly on shutdown.
        for (int i = 0; i < 60 && !stopping_; ++i)
            std::this_thread::sleep_for(std::chrono::seconds(1));
        if (!stopping_) watchdog_sweep(std::chrono::steady_clock::now());
    }
}

void ChatService::watchdog_sweep(
        const std::chrono::steady_clock::time_point now) {
    struct Victim {
        std::string task_id, thread_id, agent_id;
        std::shared_ptr<LiveTurn> turn;
    };
    struct Stall {
        std::string thread_id, agent_id, agent_name, activity, tool;
        int quiet_s = 0;
        int repeated_tool_calls = 0;
        std::shared_ptr<LiveTurn> turn;
    };
    std::vector<Victim> victims;
    std::vector<Victim> retired;
    std::vector<Stall> stalls;
    {
        std::lock_guard<std::mutex> lk(m_);
        for (auto& [tid, vec] : live_) {
            // Terminal turns are safe to drop here. Worker-offline
            // deferred dummies must not linger until a hub restart.
            vec.erase(std::remove_if(vec.begin(), vec.end(),
                    [](const auto& t) { return t->done; }),
                vec.end());
            for (auto& t : vec) {
                if (t->done || t->task_id.empty() || t->reply_posted)
                    continue;
                if (t->cancelling) {
                    // Only an EXPLICIT cancel is force-retired. Its grace
                    // path unblocks the serial queue if the worker never
                    // confirms; ordinary age/quiet never reaches this path.
                    if (t->cancel_started ==
                        std::chrono::steady_clock::time_point{})
                        t->cancel_started = now;
                    const auto cancelling_s = std::chrono::duration_cast<
                        std::chrono::seconds>(now - t->cancel_started).count();
                    if (cancelling_s >= cancel_grace_s())
                        victims.push_back(
                            {t->task_id, t->thread_id, t->agent_id, t});
                    continue;
                }
                const int notify_s = stall_notify_s();
                const auto quiet_s = std::chrono::duration_cast<
                    std::chrono::seconds>(now - t->last_activity).count();
                if (notify_s <= 0 || t->stall_notified || quiet_s < notify_s)
                    continue;
                t->stalled = true;
                t->stall_notified = true;
                stalls.push_back({t->thread_id, t->agent_id, t->agent_name,
                                  t->activity_kind, t->last_tool,
                                  static_cast<int>(quiet_s),
                                  t->repeated_tool_calls, t});
            }
        }
    }

    for (const auto& v : victims) {
        {
            // A completion may have raced the collection sweep. Never
            // corrupt a successful turn with a late cancel-retirement.
            std::lock_guard<std::mutex> lk(m_);
            if (v.turn->done || now - v.turn->cancel_started <
                std::chrono::seconds(cancel_grace_s())) continue;
        }
        std::fprintf(stderr,
            "[chat] WATCHDOG: explicit cancel %.16s on agent %.8s "
            "unconfirmed after grace — retiring\n",
            v.task_id.c_str(), v.agent_id.c_str());
        if (auto agent = agents_.get_agent(v.agent_id)) {
            try { hub_.cancel_agent(*agent, v.thread_id, v.task_id); }
            catch (const std::exception& e) {
                std::fprintf(stderr,
                    "[chat] ERROR repeating cancel for %.16s: %s\n",
                    v.task_id.c_str(), e.what());
            }
        }
        flush_partial(*v.turn);
        try {
            threads_.add_message(v.thread_id, "system", "hivemind",
                "The worker did not confirm Stop. The task may still have made changes. "
                "Check the work before sending it again.");
        } catch (const std::exception& e) {
            std::fprintf(stderr,
                "[chat] ERROR recording cancel retirement %.16s: %s\n",
                v.task_id.c_str(), e.what());
        }
        std::lock_guard<std::mutex> lk(m_);
        auto it = live_.find(v.thread_id);
        if (it != live_.end())
            for (auto& t : it->second)
                if (t->task_id == v.task_id) t->done = true;
        by_task_.erase(v.task_id);
        retired.push_back(v);
    }
    for (const auto& v : retired) {
        for (auto& d : deliveries_.find_all_by_task(v.task_id))
            deliveries_.mark_error(d.id, "cancel unconfirmed (watchdog)");
        drain_agent(v.agent_id);
    }

    for (const auto& s : stalls) {
        {
            std::lock_guard<std::mutex> lk(m_);
            // Progress after collection clears stall_notified. Do not post
            // a stale warning for a turn that has resumed or completed.
            if (s.turn->done || !s.turn->stall_notified) continue;
        }
        std::string where = s.activity.empty() ? "unknown" : s.activity;
        if (!s.tool.empty()) where += " " + s.tool;
        if (s.repeated_tool_calls > 1)
            where += ", " + std::to_string(s.repeated_tool_calls) +
                     " consecutive calls";
        const std::string notice =
            "*(" + s.agent_name + " may be stalled: no observable progress "
            "for " + std::to_string(s.quiet_s) + "s (last: " + where +
            "). The turn is still running and will NOT be cancelled "
            "automatically. Use Stop if you want to interrupt it.)*";
        try {
            threads_.add_message(s.thread_id, "system", "hivemind", notice);
            std::fprintf(stderr,
                "[chat] STALL: agent %.8s task turn quiet for %ds; "
                "notification only\n", s.agent_id.c_str(), s.quiet_s);
        } catch (const std::exception& e) {
            std::fprintf(stderr,
                "[chat] ERROR recording stall for agent %.8s: %s\n",
                s.agent_id.c_str(), e.what());
        }
    }

    // TTL sweeps remain independent of stall-notification settings.
    const int expired = deliveries_.expire_queued(wake_ttl_s());
    if (expired > 0)
        std::fprintf(stderr,
            "[delivery] %d queued wake(s) expired (ttl %ds)\n",
            expired, wake_ttl_s());
    deliveries_.expire_relays(static_cast<int>(relay_ttl().count()));
}

void ChatService::post_dispatch_deferred_notice(
        const std::string& thread_id, const std::string& agent_name) {
    // 2026-10-22 (bug sweep B4): while a worker is offline, EVERY
    // queued wake used to append another copy of this notice — a long
    // outage buried the thread in duplicates. Post only when the
    // thread's last message is not already the same notice.
    try {
        bool has_more = false;
        auto recent =
            threads_.list_messages_window(thread_id, "", 1, has_more);
        const std::string prefix =
            "Message queued for " + agent_name + ".";
        if (!recent.empty() && recent.back().sender_kind == "system" && recent.back().body.rfind(prefix, 0) == 0)
            return;
        threads_.add_message(thread_id, "system", "hivemind",
            prefix + " It will run when the worker and agent are ready. No need to resend.");
    } catch (...) {}
}

void ChatService::flush_partial(LiveTurn& t) {
    {
        std::lock_guard<std::mutex> lk(m_);
        // complete_turn may have won the race and already posted the
        // full reply (it claims reply_posted under m_ first).
        if (t.reply_posted || t.partial_flushed || t.partial.empty())
            return;
        t.partial_flushed = true;
    }
    // The turn's own final result will NOT arrive (cancelled turns are
    // tombstoned in complete_turn), so this is the only place the
    // user-facing commentary survives. Posted as the agent with an
    // interrupted marker.
    try {
        threads_.add_message(t.thread_id, "agent", t.agent_id,
                             t.partial + "\n\n*(interrupted)*");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[chat] ERROR flushing partial for %.16s: %s\n",
                     t.task_id.c_str(), e.what());
    }
}

int ChatService::cancel_agent_turns(const std::string& agent_id) {
    std::vector<std::tuple<RosterAgent, std::string, std::string>> to_cancel;
    std::vector<std::shared_ptr<LiveTurn>> to_flush;
    std::vector<std::string> cancelled_ids;
    int count = 0;
    {
        std::lock_guard<std::mutex> lk(m_);
        for (auto& [thread_id, turns] : live_) {
            for (auto& t : turns) {
                // 2026-10-22 (bug sweep 2): reply_posted means
                // complete_turn already claimed the single reply slot —
                // the full reply WILL land in the thread. Cancelling
                // anyway dropped its rows "cancelled" and sent a
                // spurious cancel for a turn that already answered.
                if (t->agent_id != agent_id || t->done || t->cancelling ||
                    t->reply_posted)
                    continue;
                t->cancelling = true;
                t->can_steer = false;
                t->cancel_started = std::chrono::steady_clock::now();
                if (!t->task_id.empty()) {
                    cancelled_ids.push_back(t->task_id);
                }
                auto agent = agents_.get_agent(t->agent_id);
                if (agent) to_cancel.emplace_back(*agent, thread_id, t->task_id);
                to_flush.push_back(t);   // Phase 52: keep the commentary
                ++count;
            }
        }
    }
    // 65a: Stop = MUTE. Even when count == 0 (agent idle) the user's
    // intent is "do not let fan-in start new work for this agent".
    {
        std::lock_guard<std::mutex> lk(m_);
        mute_agent_locked(agent_id);
    }
    // Preserve the cancellation across restarts until the worker confirms.
    // Queue-join: one task may own several joined rows — drop them all.
    for (const auto& id : cancelled_ids) deliveries_.request_cancel(id);
    // Same ordering as cancel_thread: cancels out of the lock, then
    // flush so the interrupt note lands after any in-flight text.
    for (const auto& [a, tid, task] : to_cancel) hub_.cancel_agent(a, tid, task);
    for (auto& t : to_flush) flush_partial(*t);
    return count;
}

void ChatService::cancel_thread(const std::string& thread_id) {
    std::vector<std::pair<RosterAgent,std::string>> to_cancel;
    std::vector<std::shared_ptr<LiveTurn>> to_flush;
    std::vector<std::string> cancelled_ids;
    {
        std::lock_guard<std::mutex> lk(m_);
        auto it = live_.find(thread_id);
        if (it == live_.end()) return;
        for (auto& t : it->second) {
            // 2026-10-22 (bug sweep 2): reply_posted turns are
            // completing — the reply lands regardless; cancelling only
            // corrupts the rows' state (see cancel_agent_turns).
            if (t->done || t->cancelling || t->reply_posted) continue;
            t->cancelling = true;
            t->can_steer = false;
            t->cancel_started = std::chrono::steady_clock::now();
            if (!t->task_id.empty()) {
                cancelled_ids.push_back(t->task_id);
            }
            auto agent = agents_.get_agent(t->agent_id);
            if (agent) to_cancel.emplace_back(*agent,t->task_id);
            to_flush.push_back(t);   // Phase 52: keep the commentary
        }
    }
    // 65a: Stop = MUTE for the whole thread.
    {
        std::lock_guard<std::mutex> lk(m_);
        mute_thread_locked(thread_id);
    }
    // Preserve the cancellation across restarts until the worker confirms.
    // Queue-join: one task may own several joined rows — drop them all.
    for (const auto& id : cancelled_ids) deliveries_.request_cancel(id);
    for (const auto& [a,task] : to_cancel) hub_.cancel_agent(a, thread_id, task);
    // Phase 52: flush AFTER the lock (ThreadStore lock ordering) and
    // after cancel_agent so the interrupt note lands after any in-flight
    // text. Late results are tombstoned — this is the surviving record.
    for (auto& t : to_flush) flush_partial(*t);
}

// -- Phase 65a/65b helpers ------------------------------------------------

int ChatService::mute_s() {
    const char* e = std::getenv("HIVEMIND_MUTE_S");
    if (e && *e) { try { return std::max(0, std::stoi(e)); } catch (...) {} }
    return 600;   // 10 min default
}

int ChatService::cb_max_turns() {
    const char* e = std::getenv("HIVEMIND_CB_MAX_TURNS");
    if (e && *e) { try { return std::max(1, std::stoi(e)); } catch (...) {} }
    return 20;
}

int ChatService::cb_window_s() {
    const char* e = std::getenv("HIVEMIND_CB_WINDOW_S");
    if (e && *e) { try { return std::max(1, std::stoi(e)); } catch (...) {} }
    return 300;
}

bool ChatService::is_muted_locked(const std::string& thread_id,
                                  const std::string& agent_id) {
    const auto now = std::chrono::steady_clock::now();
    auto check = [&](auto& map, const std::string& key) {
        auto it = map.find(key);
        if (it == map.end()) return false;
        if (now >= it->second) { map.erase(it); return false; }  // expired
        return true;
    };
    return check(muted_threads_, thread_id) ||
           check(muted_agents_, agent_id);
}

void ChatService::mute_agent_locked(const std::string& agent_id) {
    muted_agents_[agent_id] =
        std::chrono::steady_clock::now() + std::chrono::seconds(mute_s());
}

void ChatService::mute_thread_locked(const std::string& thread_id) {
    muted_threads_[thread_id] =
        std::chrono::steady_clock::now() + std::chrono::seconds(mute_s());
}

void ChatService::unmute_thread_locked(
        const std::string& thread_id,
        const std::vector<std::string>& agent_ids) {
    muted_threads_.erase(thread_id);
    throttle_.erase(thread_id);   // breaker resets too
    for (const auto& id : agent_ids)
        muted_agents_.erase(id);
}

bool ChatService::circuit_allow_locked(const std::string& thread_id,
                                       bool* just_tripped) {
    *just_tripped = false;
    auto& th = throttle_[thread_id];
    if (th.tripped) return false;
    const auto now = std::chrono::steady_clock::now();
    const auto cutoff = now - std::chrono::seconds(cb_window_s());
    while (!th.fanins.empty() && th.fanins.front() < cutoff)
        th.fanins.pop_front();
    th.fanins.push_back(now);
    if (static_cast<int>(th.fanins.size()) > cb_max_turns()) {
        th.tripped = true;
        if (!th.announced) { th.announced = true; *just_tripped = true; }
        std::fprintf(stderr,
            "[chat] circuit breaker TRIPPED for thread %.8s (%d fan-ins in "
            "%ds)\n", thread_id.c_str(), cb_max_turns(), cb_window_s());
        return false;
    }
    return true;
}
