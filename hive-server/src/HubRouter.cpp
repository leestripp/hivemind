// HubRouter (HiveMind 2.0 Phase C): pure-hub routing between
// roster/threads, workers, and the client. See HubRouter.h.

#include "hivemind/HubRouter.h"
#include "hivemind/VaultRequest.h"
#include <crypto/Crypto.h>
#include "hivemind/CliProfile.h"
#include "hivemind/DbUtil.h"
#include "hivemind/RoutineStore.h"
#include "hivemind/TriggerStore.h"
#include "hivemind/Schedule.h"

#include "hivemind/AgentStore.h"
#include "hivemind/ContainerManager.h"
#include "hivemind/SecretStore.h"
#include "hivemind/ChatService.h"
#include "hivemind/DeliveryStore.h"
#include "hivemind/ThreadStore.h"
#include "hivemind/WorkerChannel.h"
#include "hivemind/ShareStore.h"
#include "hivemind/Utf8.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>
#include <thread>

using nlohmann::json;

HubRouter::HubRouter(AgentStore& agents, ThreadStore& threads,
                     WorkerChannel& channel, RoutineStore& routines,
                     hivemind::SecretStore& secrets)
    : agents_(agents), threads_(threads), channel_(channel),
      routines_(routines), secrets_(secrets) {}

namespace {

std::string background_field(const json& frame, const char* key,
                             size_t max_bytes) {
    std::string out = hivemind::sanitize_utf8(frame.value(key, ""));
    if (out.size() > max_bytes) {
        size_t cut = max_bytes;
        while (cut > 0 &&
               (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80)
            --cut;
        out.resize(cut);
        out += "\n...[truncated]";
    }
    return out;
}

std::string background_nudge_text(const json& frame) {
    std::ostringstream out;
    out << "[Background process " << background_field(frame, "process_id", 80);
    if (frame.value("signaled", false)) {
        out << " terminated by signal " << frame.value("signal", 0);
    } else {
        out << " finished with exit code " << frame.value("exit_code", 0);
    }
    out << "]\nCommand: " << background_field(frame, "command", 1000)
        << "\nThis is an automatic completion notice. Review the result "
           "and report completion or any failure to the user; continue "
           "any work that was waiting on this process.";
    const std::string stdout_text = background_field(frame, "stdout", 4000);
    const std::string stderr_text = background_field(frame, "stderr", 4000);
    if (!stdout_text.empty()) out << "\n\nstdout:\n" << stdout_text;
    if (!stderr_text.empty()) out << "\n\nstderr:\n" << stderr_text;
    return out.str();
}

}  // namespace

nlohmann::json secret_create_apply(hivemind::SecretStore& secrets,
                                   const std::string& name,
                                   const std::string& type,
                                   const nlohmann::json& payload,
                                   const std::string& agent_id) {
    if (!hivemind::SecretStore::valid_name(name))
        return {{"ok", false},
                {"error", "name must be [A-Za-z0-9_], start with a "
                          "letter/underscore, <=64 chars"}};
    if (!hivemind::SecretStore::valid_type(type))
        return {{"ok", false},
                {"error", "type must be api_key | login | note"}};
    // Required material per type (mirrors SecretRoutes validation).
    if (type == "login" &&
        payload.value("password", "").empty())
        return {{"ok", false}, {"error", "login requires a password"}};
    if (type == "note" && payload.value("text", "").empty())
        return {{"ok", false}, {"error", "note requires text"}};
    if (type == "api_key" && payload.value("value", "").empty())
        return {{"ok", false}, {"error", "api_key requires a value"}};
    if (secrets.exists(name))
        return {{"ok", false},
                {"error", "name taken — choose another (delete/recreate "
                          "is an admin action via the web UI)"}};
    if (!secrets.put_payload(name, type, payload))
        return {{"ok", false}, {"error", "store rejected the secret"}};
    // Auto-grant to the creator ONLY — sharing is a deliberate admin act.
    secrets.grant(name, agent_id);
    return {{"ok", true}, {"created", name}, {"type", type}};
}

bool HubRouter::dispatch_cli(const RosterAgent& agent, const std::string& thread,
                             const std::string& text, const std::string& task) {
    {
        std::lock_guard lk(m_);
        if(pending_spawn_.contains(agent.id))return false;
    }
    if (agent.cli.empty() || !supports_cli(agent.worker,agent.cli) ||
        cli_status(agent.id).value("profile",json::object())!=agent.cli) return false;
    bool more=false;
    std::string history;
    auto recent=threads_.list_messages_window(thread,"",12,more);
    int remaining=2;
    for(auto it=recent.rbegin();it!=recent.rend()&&remaining>0;++it){
        if(it->sender_kind!="agent"||it->sender_id!=agent.id)continue;
        history=background_field({{"text",it->body}},"text",1000)+"\n"+history;
        --remaining;
    }
    return channel_.send(agent.worker, {{"op","task"},{"agent_id",agent.id},{"id",task},{"handoff",history},
        {"thread_id",thread},{"text",text},{"cli",agent.cli},
        {"roster",agent_directory_json(agents_.list_agents())}});
}

std::string HubRouter::steer(const std::string& worker,const std::string& agent,
                             const std::string& thread,const std::string& task,const std::string& text){
    if (!chat_ || !chat_->can_control_turn(task,agent,worker,thread)) return "rejected";
    const auto id=hivemind::db::uuid_v4();
    std::future<bool> result;
    {
        std::lock_guard lk(m_);
        if(guidance_.size()>=64)return "busy";
        auto& pending=guidance_[id];
        pending.worker=worker;
        pending.agent=agent;
        pending.task=task;
        result=pending.acknowledgement.get_future();
    }
    std::string status="unknown";
    try{
        if(!channel_.send(worker,{{"op","steer"},{"id",id},{"task",task},{"thread_id",thread},
                                 {"agent_id",agent},{"text",text}}))status="offline";
        else if(result.wait_for(std::chrono::seconds(6))==std::future_status::ready)
            status=result.get()?"accepted":"rejected";
    }catch(...){}
    std::lock_guard lk(m_);
    guidance_.erase(id);
    return status;
}

bool HubRouter::answer_approval(const std::string& agent, const std::string& task,
                                const std::string& id, bool approved) {
    auto status = cli_status(agent);
    const auto worker = status.value("worker","");
    const auto pending = status.value("approval", json::object());
    auto thread = pending.value("thread_id","");
    if (!chat_ || id.empty() || pending.value("id","") != id || pending.value("task","") != task ||
        !chat_->can_control_turn(task, agent, worker, thread)) return false;
    {
        std::lock_guard lock(m_);
        auto it = cli_status_.find(agent);
        if (it == cli_status_.end() || it->second.value("approval",json::object()) != pending)
            return false;
        it->second.erase("approval"); // Only one client can claim this request.
    }
    return channel_.send(worker,{{"op","approval_reply"},{"agent_id",agent},{"thread_id",thread},
                                 {"task",task},{"id",id},{"approved",approved}});
}

void HubRouter::recover_worker(const std::string& worker) {
    if (!chat_) return;
    for (const auto& [aid,turn] : chat_->agent_activity()) {
        if (turn.worker == worker && turn.task_id.starts_with("cli-"))
            channel_.send(worker,{{"op","task_resume"},{"agent_id",aid},
                {"thread_id",turn.thread_id},{"task",turn.task_id},{"cancel",turn.cancelling}});
    }
}

json HubRouter::cli_status(const std::string& agent_id) const {
    std::lock_guard lk(m_);
    const auto it=cli_status_.find(agent_id);
    return it==cli_status_.end()?json::object():it->second;
}

nlohmann::json trigger_request_apply(TriggerStore& triggers,
                                     AgentStore& agents,
                                     ThreadStore& threads,
                                     ChatService* chat,
                                     const std::string& agent_id,
                                     const json& frame) {
    const std::string action = frame.value("action", "");
    if (action == "list") {
        json rows = json::array();
        for (const auto& trigger : triggers.list(agent_id)) {
            auto row = trigger_json(trigger);
            row.erase("prompt"); // keep list results below the tool-result cap
            row["prompt_chars"] = trigger.prompt.size();
            if (auto target = agents.get_agent(trigger.target_agent_id))
                row["target_agent_name"] = target->name;
            rows.push_back(std::move(row));
        }
        return {{"ok", true}, {"result", {{"triggers", rows}}}};
    }
    if (action == "add") {
        if (!chat) return {{"ok", false}, {"error", "chat service unavailable"}};
        if (!agents.get_agent(agent_id))
            return {{"ok", false}, {"error", "unknown requesting agent"}};
        const std::string event = frame.value("event", "");
        if (event != "agent_idle")
            return {{"ok", false},
                    {"error", "unsupported event; currently only agent_idle"}};
        std::string target_id = frame.value("target", "");
        auto target = agents.get_agent(target_id);
        if (!target) {
            if (auto by_name = agents.get_agent_by_name(target_id)) {
                target = by_name;
                target_id = by_name->id;
            }
        }
        if (!target) return {{"ok", false}, {"error", "target agent not found"}};
        if (target_id == agent_id)
            return {{"ok", false}, {"error", "an agent cannot watch itself"}};
        const std::string prompt =
            hivemind::sanitize_utf8(frame.value("prompt", ""));
        if (prompt.size() > 4000)
            return {{"ok", false}, {"error", "prompt too long (4000 bytes max)"}};

        auto thread = threads.create_thread(
            "trigger: agent_idle on " + target->name, "trigger", {agent_id});
        EventTrigger created;
        try {
            created = triggers.create(agent_id, thread.id, event, target_id,
                                      prompt);
        } catch (...) {
            threads.delete_thread(thread.id);
            throw;
        }
        // The target may have finished immediately before registration.
        chat->evaluate_agent_idle(target_id);
        auto result = trigger_json(created);
        result["target_agent_name"] = target->name;
        const bool fired = !triggers.get(created.id).has_value();
        result["fired_immediately"] = fired;
        if (fired) result["state"] = "fired";
        return {{"ok", true}, {"result", std::move(result)}};
    }
    if (action == "delete") {
        const std::string id = frame.value("trigger_id", "");
        auto trigger = triggers.get(id);
        if (!trigger) return {{"ok", false}, {"error", "trigger not found"}};
        if (trigger->agent_id != agent_id)
            return {{"ok", false}, {"error", "trigger belongs to another agent"}};
        if (!triggers.remove(id))
            return {{"ok", false}, {"error", "trigger already fired or removed"}};
        threads.delete_thread(trigger->thread_id);
        return {{"ok", true},
                {"result", {{"deleted", id}, {"thread_id", trigger->thread_id}}}};
    }
    return {{"ok", false}, {"error", "unknown trigger action"}};
}

void HubRouter::handle_trigger_req(const std::string& worker,
                                   const std::string& agent_id,
                                   const json& frame) {
    json resp = {{"op", "trigger_resp"}, {"agent_id", agent_id},
                 {"id", frame.value("id", "")}};
    if (!triggers_) {
        resp["ok"] = false;
        resp["error"] = "trigger store unavailable";
    } else {
        try {
            resp.update(trigger_request_apply(*triggers_, agents_, threads_,
                                              chat_, agent_id, frame));
        } catch (const std::exception& e) {
            resp["ok"] = false;
            resp["error"] = e.what();
        }
    }
    channel_.send(worker, resp);
}

void HubRouter::handle_routine_req(const std::string& worker,
                                   const std::string& agent_id,
                                   const json& frame) {
    const std::string id     = frame.value("id", "");
    const std::string action = frame.value("action", "");
    json resp = {{"op", "routine_resp"}, {"agent_id", agent_id}, {"id", id}};
    auto fail = [&](const std::string& err) {
        resp["ok"] = false;
        resp["error"] = err;
        channel_.send(worker, resp);
    };
    try {
        if (action == "list") {
            // 2026-10-18 (Plan.md): COMPACT shape — full prompts blew
            // past the agent's 10KB tool-result cap and the middle-cut
            // swallowed routine ids (Buzz could never see his daily
            // routine's id, so he could never edit it). Use "get" for
            // the full prompt body.
            json arr = json::array();
            for (auto& r : routines_.list())
                if (r.agent_id == agent_id)
                    arr.push_back(routine_compact_json(r));
            resp["ok"] = true;
            resp["result"] = {{"routines", arr}};
        } else if (action == "get") {
            auto lk = resolve_routine_ref(routines_, agent_id,
                                          frame.value("routine_id", ""));
            if (!lk.routine) return fail(lk.error);
            resp["ok"] = true;
            resp["result"] = routine_full_json(*lk.routine);
        } else if (action == "add") {
            const std::string name   = frame.value("name", "");
            const std::string prompt = frame.value("prompt", "");
            const json schedule = frame.value("schedule", json::object());
            if (name.empty() || prompt.empty())
                return fail("name and prompt required");
            if (auto err = hm::validate_schedule(schedule); !err.empty())
                return fail(err);
            // Same as the HTTP route: each routine gets its own thread so
            // fires don't spam DMs.
            auto t = threads_.create_thread("routine: " + name, "routine",
                                            {agent_id});
            auto next = hm::compute_next_fire(schedule, hm::now_iso_local(),
                                              hm::now_iso_local());
            auto r = routines_.create(agent_id, t.id, name, prompt,
                                      schedule.dump(), next.value_or(""));
            resp["ok"] = true;
            resp["result"] = routine_full_json(r);
        } else if (action == "update") {
            // id OR exact name (2026-10-18): names keep working even
            // when the agent can't see the id.
            auto lk = resolve_routine_ref(routines_, agent_id,
                                          frame.value("routine_id", ""));
            if (!lk.routine) return fail(lk.error);
            const std::string rid = lk.routine->id;
            const auto& r = lk.routine;  // optional<Routine>& — r-> works
            if (frame.contains("enabled"))
                routines_.set_enabled(rid, frame.value("enabled", true));
            if (frame.contains("name") || frame.contains("prompt") ||
                frame.contains("schedule")) {
                std::string name   = frame.value("name", r->name);
                std::string prompt = frame.value("prompt", r->prompt);
                std::string sched  = r->schedule_json;
                std::string next   = r->next_fire_at;
                if (frame.contains("schedule")) {
                    if (auto err = hm::validate_schedule(frame["schedule"]);
                        !err.empty())
                        return fail(err);
                    sched = frame["schedule"].dump();
                    next = hm::compute_next_fire(frame["schedule"],
                                                 hm::now_iso_local(),
                                                 r->created_at).value_or("");
                }
                routines_.update(rid, name, prompt, sched, next);
            }
            auto updated = routines_.get(rid);
            resp["ok"] = true;
            resp["result"] = updated ? routine_full_json(*updated)
                                     : json::object();
        } else if (action == "delete") {
            auto lk = resolve_routine_ref(routines_, agent_id,
                                          frame.value("routine_id", ""));
            if (!lk.routine) return fail(lk.error);
            const std::string rid = lk.routine->id;
            const std::string tid = lk.routine->thread_id;
            routines_.remove(rid);
            if (!tid.empty()) {
                try { threads_.delete_thread(tid); } catch (...) {}
            }
            resp["ok"] = true;
            resp["result"] = {{"deleted", rid}};
        } else {
            return fail("unknown routine action: " + action);
        }
    } catch (const std::exception& e) {
        return fail(e.what());
    }
    channel_.send(worker, resp);
}

// secrets_create bridge: an agent minting its own credential into the
// broker. The VALUE only ever lives inside `frame` here — it is never
// logged, never echoed in the response, and lands encrypted at rest
// (SecretStore, AES-256-GCM). Auto-granted to the creator only.
nlohmann::json secret_delete_apply(hivemind::SecretStore& secrets,
                                   const std::string& name,
                                   const std::string& agent_id) {
    // 2026-10-20 (lee-approved; Bob report: the agent surface was
    // list/get/create only — stale entries needed lee's manual webUI
    // cleanup). "Remove MY access"; only the LAST holder destroys.
    // Blind: other holders never appear in the result.
    const hivemind::SecretEntry* entry = nullptr;
    bool granted = false;
    std::size_t holders = 0;
    for (const auto& e : secrets.list()) {
        if (e.name != name) continue;
        entry = &e;
        holders = e.agent_ids.size();
        for (const auto& id : e.agent_ids)
            if (id == agent_id) granted = true;
        break;
    }
    if (!entry || !granted)
        return {{"ok", false},
                {"error", "no secret named '" + name + "' granted to you"}};
    if (holders <= 1) {
        if (!secrets.remove(name))
            return {{"ok", false}, {"error", "delete failed"}};
        return {{"ok", true}, {"result", {{"deleted", name}}}};
    }
    if (!secrets.revoke(name, agent_id))
        return {{"ok", false}, {"error", "revoke failed"}};
    return {{"ok", true}, {"result", {{"revoked", name}}}};
}

void HubRouter::drain_vault() {
    std::vector<std::future<void>> jobs;
    {
        std::lock_guard lock(vault_mutex_);
        vault_closed_ = true;
        jobs.swap(vault_jobs_);
    }
    for (auto& job : jobs) job.wait();
}

void HubRouter::handle_secret_req(const std::string& worker,
                                  const std::string& agent_id,
                                  const json& frame) {
    using namespace hivemind::vault;
    const auto task = frame.value("task","");
    const auto thread = frame.value("thread_id","");
    const auto id = frame.value("id","");
    json response = {{"op","secret_resp"},{"agent_id",agent_id},{"id",id},
                     {"ok",false},{"error","Vault request denied"}};
    auto live = [this,worker,agent_id,task,thread] {
        auto a = agents_.get_agent(agent_id);
        return chat_ && a && a->worker==worker && task.starts_with("cli-") && !thread.empty()
            && hivemind::cli::resolved(a->cli)["secrets"]=="hive"
            && chat_->can_control_turn(task,agent_id,worker,thread);
    };
    if (id.empty() || id.size()>128 || !live()) {
        channel_.send(worker,response);
        return;
    }
    const auto action = frame.value("action","");
    std::lock_guard lock(vault_mutex_);
    if (vault_closed_) return;
    const auto now=std::chrono::steady_clock::now();
    std::erase_if(vault_files_,[&](const auto& kv) {
        return now-kv.second.time>std::chrono::seconds(90);
    });
    // Chunks are bound to the authenticated live turn. Never accept a host path.
    if (action=="upload") {
        const auto offset=frame.value("offset",size_t{0});
        auto bytes=OmniNet::Crypto::base64Decode(frame.value("data",""));
        if (!offset && (vault_files_.size()<8 || vault_files_.contains(task)))
            vault_files_[task]={};
        auto it=vault_files_.find(task);
        if (bytes && !bytes->empty() && bytes->size()<=kChunk && it!=vault_files_.end()
            && !it->second.download && it->second.data.size()==offset && offset+bytes->size()<=kMaxFile) {
            it->second.data.append(reinterpret_cast<const char*>(bytes->data()),bytes->size());
            it->second.time=now;
            response["ok"]=true;
        }
    } else if (action=="download") {
        auto it=vault_files_.find(task);
        const auto offset=frame.value("offset",size_t{0});
        if (it!=vault_files_.end() && it->second.download && offset<it->second.data.size()
            && secrets_.policy_for(it->second.secret,agent_id)==it->second.policy) {
            const auto chunk=std::string_view(it->second.data).substr(offset,kChunk);
            response["data"]=OmniNet::Crypto::base64Encode(
                std::span(reinterpret_cast<const uint8_t*>(chunk.data()),chunk.size()));
            response["ok"]=true;
            it->second.time=now;
            if (offset+chunk.size()==it->second.data.size()) vault_files_.erase(it);
        }
    } else if (action=="request" && frame.contains("args") && frame["args"].is_object()) {
        std::erase_if(vault_jobs_,[](auto& f) {
            return f.wait_for(std::chrono::seconds(0))==std::future_status::ready;
        });
        if (vault_jobs_.size()>=6) {
            response["error"]="Vault busy";
        } else {
            std::string file;
            auto args=frame.at("args");
            if (auto it=vault_files_.find(task);it!=vault_files_.end()) {
                if (!it->second.download && args.contains("filename")) file=std::move(it->second.data);
                vault_files_.erase(it);
            }
            // Do not stall the WebSocket reader (heartbeats, approvals and cancellation).
            vault_jobs_.push_back(std::async(std::launch::async,
                [this,worker,agent_id,task,live,response,args=std::move(args),file=std::move(file)]() mutable {
                try {
                    auto name=args.value("secret","");
                    auto policy=secrets_.policy_for(name,agent_id);
                    auto r=perform(secrets_,agent_id,args,file,live);
                    if (!file.empty() && r["status"]=="ok") {
                        std::lock_guard lock(vault_mutex_);
                        if (vault_files_.size()>=8 || !policy) r["status"]="transfer_busy";
                        else {
                            r["size"]=file.size();
                            vault_files_[task]={std::move(file),true,name,*policy};
                        }
                    }
                    response["result"]=std::move(r);
                    response["ok"]=true;
                    response.erase("error");
                    channel_.send(worker,response);
                } catch (...) {
                    channel_.send(worker,{{"op","secret_resp"},{"id",response["id"]},
                        {"agent_id",agent_id},{"ok",false},{"error","Vault request failed. Verify before retrying."}});
                }
            }));
            return;
        }
    }
    channel_.send(worker,response);
}

void HubRouter::cancel_agent(const RosterAgent& agent,
                             const std::string&, const std::string& task) {
    if (task.empty()) return;
    channel_.send(agent.worker, {{"op","cancel"},{"agent_id",agent.id},{"task",task}});
}

bool HubRouter::supports_cli(const std::string& worker, const json& profile) const {
    return channel_.supports_cli(worker, profile);
}

void HubRouter::spawn_agent(const RosterAgent& agent) {
    if (!supports_cli(agent.worker, agent.cli))
        throw std::runtime_error("CLI engine unavailable on worker");
    {
        std::lock_guard lk(m_);
        states_[agent.id]="starting";
        cli_status_.erase(agent.id);
    }
    if (!channel_.send(agent.worker, spawn_frame(agent)))
        throw std::runtime_error("worker '" + agent.worker +
                                 "' is offline");
}

void HubRouter::push_spawn(const std::string& agent_id) {
    if (chat_ && chat_->agent_busy(agent_id)) {
        std::lock_guard<std::mutex> lk(m_);
        if (pending_spawn_.insert(agent_id).second)
            std::cerr << "[hub] spawn push for " << agent_id
                      << " deferred — agent mid-turn\n";
        return;
    }
    if (auto a = agents_.get_agent(agent_id)) {
        try { spawn_agent(*a); }
        catch (const std::exception& e) {
            std::cerr << "[hub] spawn push for " << agent_id
                      << " failed: " << e.what() << "\n";
        }
    }
}

void HubRouter::flush_pending_spawns() {
    std::vector<std::string> todo;
    {
        std::lock_guard<std::mutex> lk(m_);
        if (pending_spawn_.empty()) return;
        todo.assign(pending_spawn_.begin(), pending_spawn_.end());
    }
    for (const auto& id : todo) {
        if (chat_ && chat_->agent_busy(id)) continue;   // still turning
        {
            std::lock_guard<std::mutex> lk(m_);
            pending_spawn_.erase(id);
        }
        std::cerr << "[hub] flushing deferred spawn push for " << id << "\n";
        if (auto a = agents_.get_agent(id)) {
            try { spawn_agent(*a); }
            catch (const std::exception& e) {
                std::cerr << "[hub] deferred spawn push for " << id
                          << " failed: " << e.what() << "\n";
            }
        }
    }
}

void HubRouter::stop_agent(const RosterAgent& agent) {
    channel_.send(agent.worker,
                  {{"op", "agent_stop"}, {"agent_id", agent.id}});
    std::lock_guard<std::mutex> lk(m_);
    states_[agent.id] = "down";
    cli_status_.erase(agent.id);
}

bool HubRouter::worker_online(const std::string& name) const {
    return channel_.is_online(name);
}

void HubRouter::remove_agent(const RosterAgent& agent) {
    // Phase 72: host_agent + name let the worker auto-deprovision the
    // unix user on roster delete (workspace never touched).
    channel_.send(agent.worker,
                  {{"op", "agent_remove"}, {"agent_id", agent.id},
                   {"host_agent", agent.host_agent}, {"name", agent.name}});
    std::lock_guard<std::mutex> lk(m_);
    states_.erase(agent.id);
    cli_status_.erase(agent.id);
}

json HubRouter::spawn_frame(const RosterAgent& agent) const {
    json mcp;
    try { mcp = json::parse(agent.mcp_servers); }
    catch (...) { mcp = json::array(); }
    // Only names of API grants cross the wire. Login and note integrations
    // remain separate from the hub-only HTTP broker.
    std::string secret_env;
    if (hivemind::cli::resolved(agent.cli)["secrets"]=="hive") {
        for (const auto& [k,v] : secrets_.env_for_agent(agent.id))
            secret_env += k + "=" + v + "\n";
        std::string names;
        for (const auto& e : secrets_.list())
            if (e.type=="api_key" && std::ranges::find(e.agent_ids,agent.id)!=e.agent_ids.end())
                names += (names.empty() ? "" : ",") + e.name;
        if (!names.empty()) secret_env += "HIVEMIND_VAULT_NAMES=" + names + "\n";
    }
    return {{"op", "agent_spawn"},
            {"agent_id", agent.id},
            {"name", agent.name},
            {"cli", agent.cli},
            {"secret_env", secret_env},
            {"system_prompt", agent.role},
            {"mcp_servers", mcp},
            {"image", ""},                  // "" = worker default (v2)
            {"type", agent.type},             // Phase 35: "" / "gpu"
            {"memory", agent.memory},         // Phase 69: "" = worker default
            {"cpus", agent.cpus},             // Phase 69: 0 = worker default
            {"host_tcp_ports", hivemind::host_tcp_ports_json(agent.host_tcp_ports)},
            // Phase 72: host agent — the worker independently verifies its
            // own allow_host_agents opt-in before honoring this (defense in
            // depth; the route-side caps gate is in RosterRoutes).
            {"host_agent", agent.host_agent}};
}

void HubRouter::reconcile_worker(const std::string& worker) {
    for (const auto& a : agents_.list_agents()) {
        if (a.worker != worker || !supports_cli(worker, a.cli)) continue;
        if(chat_&&chat_->agent_busy(a.id)){
            std::lock_guard lk(m_);
            pending_spawn_.insert(a.id);
            continue;
        }
        if (!channel_.send(worker, spawn_frame(a)))
            return;   // went away mid-reconcile
        std::cerr << "[hub] agent_spawn -> " << worker << ": "
                  << a.name << "\n";
    }
}

void HubRouter::on_heartbeat(const std::string& worker,
                             const json& agents) {
    if (!agents.is_object()) return;
    flush_pending_spawns();
    if(chat_){
        for(const auto& [aid,turn]:chat_->agent_activity())
            if(turn.worker==worker && (turn.cancelling || turn.activity_kind=="persisting"))
                channel_.send(worker,{{"op","task_resume"},{"agent_id",aid},
                    {"thread_id",turn.thread_id},{"task",turn.task_id},{"cancel",turn.cancelling}});
    }
    std::lock_guard<std::mutex> lk(m_);
    last_seen_[worker] = std::chrono::steady_clock::now();
    for (auto it = agents.begin(); it != agents.end(); ++it)
        if (it.value().is_string()) states_[it.key()] = it.value().get<std::string>();
    // Liveness sweep: 6 missed 15s heartbeats (90s) => the rig is gone.
    // Only touch workers we have actually seen before — a worker that
    // never heartbeated is unknown, not offline. "down" (administrative
    // stop) is never overwritten; a reconnect's heartbeat repaints the
    // real state from the payload.
    const auto cutoff = std::chrono::steady_clock::now() -
                        std::chrono::seconds(90);
    for (auto& [aid, state] : states_) {
        if (state == "down" || state == "offline") continue;
        auto agent = agents_.get_agent(aid);
        if (!agent) continue;
        const auto ls = last_seen_.find(agent->worker);
        if (ls != last_seen_.end() && ls->second < cutoff)
            state = "offline";
    }
}

void HubRouter::on_worker_frame(const std::string& worker,
                                const json& frame) {
    const std::string op = frame.value("op", "");
    const std::string agent_id = frame.value("agent", "");

    const auto task_id = frame.value("task","");
    if(op=="steer_result"){
        std::lock_guard lk(m_);
        auto it=guidance_.find(frame.value("id",""));
        if(it!=guidance_.end() && it->second.worker==worker && it->second.agent==agent_id &&
           it->second.task==task_id){
            it->second.acknowledgement.set_value(frame.value("accepted",false));
            guidance_.erase(it);
        }
        return;
    }
    const bool cli_task = task_id.starts_with("cli-");
    if (op.starts_with("task_") && !cli_task) return;
    if (cli_task && op.starts_with("task_")) {
        if (!chat_ || !chat_->owns_turn(task_id,agent_id,worker,frame.value("thread_id",""))) {
            // Already committed, dropped, or unrelated to this connection.
            if (op=="task_result")
                channel_.send(worker,{{"op","result_ack"},{"task",task_id},{"agent_id",agent_id}});
            return;
        }
        if (op == "task_approval" &&
            !chat_->can_control_turn(task_id, agent_id, worker, frame.value("thread_id",""))) return;
        if (op == "task_approval" || op == "task_result") {
            std::lock_guard lock(m_);
            auto it = cli_status_.find(agent_id);
            if (it != cli_status_.end() && it->second.value("worker","") == worker) {
                auto& status = it->second;
                auto detail = frame.value("detail","");
                if (op == "task_result" || detail.empty()) status.erase("approval");
                else if (detail.size() <= 2048 && !frame.value("id","").empty())
                    status["approval"] = {{"task",task_id},{"thread_id",frame.at("thread_id")},
                                          {"id",frame.at("id")},{"detail",detail}};
            }
            if (op == "task_approval") return;
        }
        if (op == "task_usage") {
            // The owning live turn was verified above. Never advance the
            // assistant text sequence or watchdog for optional telemetry.
            if (!frame.contains("usage") || !frame.at("usage").is_object()) return;
            std::lock_guard lk(m_);
            auto it = cli_status_.find(agent_id);
            if (it != cli_status_.end() && it->second.value("worker", "") == worker)
                it->second["usage"] = frame.at("usage");
            return;
        }
        if (op=="task_ack") {
            chat_->acknowledge(task_id,frame.value("stage",""),"");
            return;
        }
        if (op=="task_delta" || op=="task_snapshot") {
            if (op=="task_snapshot" && frame.contains("stage"))
                chat_->acknowledge(task_id,frame.value("stage",""),"");
            if (!chat_->append_delta(task_id,frame.value("text",""),frame.value("seq",uint64_t{0}),
                                     op=="task_snapshot"))
                channel_.send(worker,{{"op","task_resume"},{"task",task_id},{"agent_id",agent_id}});
            return;
        }
        if (op=="task_result")
            chat_->acknowledge(task_id,"completed",frame.value("error_code",""));
    }
    if (op == "task_progress") {
        if (chat_)
            chat_->note_progress(frame.value("task", ""),
                                 frame.value("kind", ""),
                                 frame.value("tool", ""),
                                 frame.value("detail", json::object()).dump());
        return;
    }
    if (op == "trigger_req") {
        handle_trigger_req(worker, agent_id, frame);
        return;
    }
    if (op == "routine_req") {   // Phase 53
        handle_routine_req(worker, agent_id, frame);
        return;
    }
    if (op == "secret_req") {    // secrets_create tool bridge
        handle_secret_req(worker, agent_id, frame);
        return;
    }
    if (op == "spawn_req") {    // Phase 65: worker crash-respawned from a
        // possibly-stale cached spec — push a fresh spawn frame (freshly
        // rendered secret_env etc.). The worker no-ops unchanged specs.
        if (auto a = agents_.get_agent(agent_id)) {
            try {
                spawn_agent(*a);
            } catch (const std::exception& e) {
                std::cerr << "[hub] spawn_req for " << agent_id
                          << " failed: " << e.what() << "\n";
            }
        }
        return;
    }
    if (op == "task_attachment") {
        // 2026-10-15 (Plan.md): attach_file shipped a file MID-TURN.
        // Post it immediately so it survives a turn interrupt; same
        // worker-injection + type-guard discipline as task_result below
        // (worker sends a JSON ARRAY; legacy peers may send a string).
        std::string atts = "[]";
        if (frame.contains("attachments")) {
            const auto& a = frame["attachments"];
            atts = a.is_string() ? a.get<std::string>() : a.dump();
        }
        {
            auto arr = json::parse(atts, nullptr, false);
            if (!arr.is_discarded() && arr.is_array() && !arr.empty()) {
                for (auto& a : arr) a["worker"] = worker;
                atts = arr.dump();
            } else {
                return;   // nothing usable — drop
            }
        }
        if (chat_) chat_->post_turn_attachment(
            frame.value("task", ""), frame.value("thread_id", ""),
            agent_id, atts);
        return;
    }
    if (op == "task_result") {
        const std::string task = frame.value("task", "");
        // Phase 35: worker ships attachment records minus the worker
        // field (it doesn't know its hub-side name) — inject it here so
        // clients can fetch via /api/files/download?worker&path.
        // NOTE: the worker sends a JSON ARRAY (legacy peers send a
        // string) — value("attachments","[]") would throw type_error on
        // an array and silently drop the whole task_result.
        std::string atts = "[]";
        if (frame.contains("attachments")) {
            const auto& a = frame["attachments"];
            atts = a.is_string() ? a.get<std::string>() : a.dump();
        }
        {
            auto arr = json::parse(atts, nullptr, false);
            if (!arr.is_discarded() && arr.is_array() && !arr.empty()) {
                for (auto& a : arr) a["worker"] = worker;
                atts = arr.dump();
            }
        }
        // Phase 64: stats object (agent → worker passthrough). Same
        // type-guard discipline as attachments above — dump if object.
        std::string stats;
        if (frame.contains("stats") && frame["stats"].is_object())
            stats = frame["stats"].dump();
        // Turn results carry an authoritative manager snapshot too, so a
        // dropped background_state during reconnect cannot open the idle gate.
        if (triggers_ && frame.contains("background_active"))
            triggers_->set_background_active(agent_id,
                std::max(0, frame.value("background_active", 0)));
        if (chat_) chat_->complete_turn(task, frame.value("body", ""),
                                        frame.value("error", ""), atts, stats);
        if (cli_task && !chat_->owns_turn(task_id,agent_id,worker,""))
            channel_.send(worker,{{"op","result_ack"},{"task",task_id},{"agent_id",agent_id}});
        // 2026-10-22 (bug sweep 3): flush AFTER complete_turn — the
        // LiveTurn is retired inside it, so agent_busy() finally reports
        // idle. Flushing before meant the agent still looked mid-turn
        // and the deferred spawn waited for the next 15s heartbeat.
        flush_pending_spawns();
        return;
    }
    if (op == "background_state") {
        if (triggers_)
            triggers_->set_background_active(
                agent_id, std::max(0, frame.value("active", 0)));
        return;
    }
    if (op == "background_done") {
        if (triggers_)
            triggers_->set_background_active(
                agent_id, std::max(0, frame.value("active", 0)));
        if (!chat_) return;
        try {
            chat_->post_agent_nudge(frame.value("thread_id", ""), agent_id,
                                    background_nudge_text(frame));
        } catch (const std::exception& e) {
            std::cerr << "[hub] background_done nudge failed for "
                      << agent_id << ": " << e.what() << "\n";
            chat_->evaluate_agent_idle(agent_id);
        }
        return;
    }
    if (op == "agent_status") {
        auto owner=agents_.get_agent(agent_id);
        if(owner && owner->worker!=worker)return;
        const std::string st = frame.value("state", "");
        {
            std::lock_guard<std::mutex> lk(m_);
            states_[agent_id] = st;
            if(st=="down" || (st=="restarting" && !cli_status_[agent_id].contains("error_code")))
                cli_status_.erase(agent_id);
            if (frame.contains("capabilities") && frame["capabilities"].is_object()){
                cli_status_[agent_id]=frame.at("capabilities");
                cli_status_[agent_id]["worker"]=worker;
            }
            if (frame.contains("error_code"))
                cli_status_[agent_id]={{"error_code",frame.at("error_code")}};
        }
        // A stopped brain cannot still be waiting for its managed children.
        // Do not clear on "ready": workers can reconcile an existing agent
        // whose background processes are still alive.
        if (triggers_ && st == "down")
            triggers_->set_background_active(agent_id, 0);
        // 2026-09-25 busy-receiver hold queue: a spawn/reconnect "ready"
        // is the recovery drain hook for wakes held across a restart.
        // Called OUTSIDE m_ — draining re-enters dispatch (lock order).
        if (chat_ && st == "ready") chat_->on_agent_ready(agent_id);
        else if (chat_ && st == "down") chat_->evaluate_agent_idle(agent_id);
        return;
    }
    if (op == "msg_send_req") {   // Phase 66d: confirmed message_agent
        handle_msg_send_req(worker, agent_id, frame);
        return;
    }
    if (op == "msg_status_req") { // Phase 66d: message_status tool
        handle_msg_status_req(worker, agent_id, frame);
        return;
    }
    if (op == "msg_mark_req") {   // §MsgStatus: message_mark tool
        handle_msg_mark_req(worker, agent_id, frame);
        return;
    }
    if (op == "share_create_req") {   // share_file tool (2026-10-11)
        handle_share_create_req(worker, agent_id, frame);
        return;
    }
    if (op == "share_list_req") {
        handle_share_list_req(worker, agent_id, frame);
        return;
    }
    if (op == "share_fetch_req") {
        handle_share_fetch_req(worker, agent_id, frame);
        return;
    }
    if (op == "share_revoke_req") {
        handle_share_revoke_req(worker, agent_id, frame);
        return;
    }
    if (op == "share_copy_ack") {   // same-worker fetch completion
        handle_share_copy_ack(worker, frame);
        return;
    }
    if (op == "agent_msg") {
        // hive-agent's message_agent tool -> pair thread (async, v1 design)
        if (chat_) {
            // target may be a roster id OR a display name (agents know
            // each other by name) - resolve here.
            std::string target = frame.value("target", "");
            if (!agents_.get_agent(target)) {
                if (auto by_name = agents_.get_agent_by_name(target))
                    target = by_name->id;
            }
            if (!agents_.get_agent(target)) return;
            try {
                chat_->post_agent_message(agent_id, target,
                                          frame.value("text", ""));
            } catch (const std::exception& e) {
                std::cerr << "[hub] agent_msg failed: " << e.what() << "\n";
            }
        }
        return;
    }
    // Unknown ops fall through silently (forward-compatible).
}

std::string HubRouter::agent_state(const std::string& agent_id) const {
    // A remembered state is only meaningful while the agent's worker is
    // connected. states_ survives restarts and disconnects (persisted
    // heartbeats), so without this check an agent on an offline rig shows
    // its last state ("ready") forever -- Bob on a powered-off dev-rig
    // looked ready (2026-08-31). Offline worker = down, period; when the
    // rig reconnects, heartbeats refresh states_ with ground truth.
    auto agent = agents_.get_agent(agent_id);
    if (agent && !channel_.is_online(agent->worker)) return "down";
    // 2026-09-29: ground truth beats self-report. The agent's own
    // set_status tool can declare "Done"/"Idle" MID-TURN (Scout did this
    // habitually) and the relay then overwrites the worker's accurate
    // "acting" — the webUI showed Idle while her turn was still running
    // ("PA shows Idle but she is still doing something"). A live turn
    // means busy, whatever the model claims; self-report is only trusted
    // when no turn is in flight.
    if (chat_ && chat_->agent_busy(agent_id)) return "acting";
    std::lock_guard<std::mutex> lk(m_);
    auto it = states_.find(agent_id);
    return it != states_.end() ? it->second : "";
}

// ── Phase 66d: confirmed message_agent + message_status ───────────────

namespace {
json delivery_to_json(const hivemind::Delivery& d, bool read) {
    return {{"id", d.id},
            {"kind", d.kind},
            {"thread_id", d.thread_id},
            {"target_agent_id", d.target_agent_id},
            {"sender_agent_id", d.sender_agent_id},
            {"state", d.state},
            {"read", read},
            {"error", d.error},
            {"created_at", d.created_at},
            {"dispatched_at", d.dispatched_at},
            {"completed_at", d.completed_at}};
}
}  // namespace

void HubRouter::handle_msg_mark_req(const std::string& worker,
                                    const std::string& agent_id,
                                    const json& frame) {
    const std::string id = frame.value("id", "");
    json resp = {{"op", "msg_mark_resp"}, {"agent_id", agent_id},
                 {"id", id}};
    auto send_fail = [&](const std::string& err) {
        resp["ok"] = false;
        resp["error"] = err;
        channel_.send(worker, resp);
    };
    auto status_of = [](const ThreadMessage& m) -> json {
        if (m.status.empty()) return json(nullptr);
        return json{{"state", m.status}, {"by", m.status_by},
                    {"at", m.status_at}, {"note", m.status_note}};
    };

    // `by` is the agent's roster NAME derived from the worker-stamped
    // agent_id — agents can never speak as someone else (same trust
    // rule as msg_send_req's agent stamp). The REST route's
    // caller-asserted `by` is the less-trusted sibling; keep the
    // transition rules below in sync with RosterRoutes' §MsgStatus.
    const std::string by = [&] {
        if (auto a = agents_.get_agent(agent_id)) return a->name;
        return agent_id;
    }();
    const std::string state = frame.value("state", "");
    const std::string tid   = frame.value("thread_id", "");
    const std::string mid   = frame.value("message_id", "");
    const std::string note  = frame.value("note", "");

    if (state == "clear") {
        try {
            threads_.set_message_status(tid, mid, "", "", "");
            resp["ok"] = true;
            resp["status"] = json(nullptr);
        } catch (const std::invalid_argument& e) {
            send_fail(e.what()); return;
        }
        channel_.send(worker, resp);
        return;
    }
    if (state != "claimed" && state != "done" && state != "verified") {
        send_fail("state must be claimed, done, verified or clear");
        return;
    }
    if (tid.empty() || mid.empty()) {
        send_fail("thread_id and message_id required"); return;
    }
    if (note.size() > 500) {
        send_fail("note too long (500 bytes max)"); return;
    }
    auto cur = threads_.get_message(mid);
    if (!cur || cur->thread_id != tid) {
        send_fail("message not found"); return;
    }
    if (state == "claimed") {
        // First-claim-wins; the 409 carries the current holder so the
        // loser can message them instead of duplicating the work.
        if (!cur->status.empty() && cur->status_by != by) {
            resp["ok"] = false;
            resp["error"] = "already claimed";
            resp["status"] = status_of(*cur);
            channel_.send(worker, resp);
            return;
        }
    } else if (state == "verified") {
        if (cur->status != "done") {
            resp["ok"] = false;
            resp["error"] = "verify requires a done message";
            resp["status"] = status_of(*cur);
            channel_.send(worker, resp);
            return;
        }
        // QueenBee's anti-false-claim rule: never verify your own done.
        if (cur->status_by == by) {
            send_fail("verifier must be independent of the doer"); return;
        }
    }
    try {
        threads_.set_message_status(tid, mid, state, by, note);
    } catch (const std::invalid_argument& e) {
        send_fail(e.what()); return;
    }
    auto updated = threads_.get_message(mid);
    resp["ok"] = true;
    resp["status"] = status_of(*updated);
    channel_.send(worker, resp);
}

void HubRouter::handle_msg_send_req(const std::string& worker,
                                    const std::string& agent_id,
                                    const json& frame) {
    const std::string id = frame.value("id", "");
    json resp = {{"op", "msg_send_resp"}, {"agent_id", agent_id},
                 {"id", id}};
    if (!chat_) {
        resp["ok"] = false;
        resp["error"] = "chat service unavailable";
        channel_.send(worker, resp);
        return;
    }
    // Same target resolution as the legacy agent_msg path: roster id OR
    // display name. An unknown teammate is a failed tool call.
    std::string target = frame.value("target", "");
    if (!agents_.get_agent(target)) {
        if (auto by_name = agents_.get_agent_by_name(target))
            target = by_name->id;
    }
    try {
        if (!agents_.get_agent(target)) {
            resp["ok"] = false;
            resp["error"] = "Unknown teammate. Reply directly in the current thread to address the user.";
        } else {
            std::string delivery_id;
            const std::string tid = chat_->post_agent_message(
                agent_id, target, frame.value("text", ""), &delivery_id);
            resp["ok"] = true;
            resp["thread_id"] = tid;
            resp["delivery_id"] = delivery_id;
            resp["state"] = "queued";
            // 2026-10-22 (bug sweep B5): report the row's REAL state.
            // A dedup hit returns the original delivery (possibly long
            // since dispatched/done) — "queued" was a guess that lied to
            // senders polling message_status.
            if (!delivery_id.empty()) {
                const auto ds =
                    chat_->delivery_status(agent_id, delivery_id);
                if (!ds.empty()) resp["state"] = ds.front().state;
            }
        }
    } catch (const std::exception& e) {
        resp["ok"] = false;
        resp["error"] = e.what();
    }
    channel_.send(worker, resp);
}

void HubRouter::handle_msg_status_req(const std::string& worker,
                                      const std::string& agent_id,
                                      const json& frame) {
    const std::string id = frame.value("id", "");
    json resp = {{"op", "msg_status_resp"}, {"agent_id", agent_id},
                 {"id", id}};
    if (!chat_) {
        resp["ok"] = false;
        resp["error"] = "chat service unavailable";
        channel_.send(worker, resp);
        return;
    }
    try {
        json arr = json::array();
        for (const auto& d : chat_->delivery_status(
                 agent_id, frame.value("delivery_id", "")))
            arr.push_back(delivery_to_json(d, chat_->delivery_is_read(d)));
        resp["ok"] = true;
        resp["deliveries"] = std::move(arr);
    } catch (const std::exception& e) {
        resp["ok"] = false;
        resp["error"] = e.what();
    }
    channel_.send(worker, resp);
}

// =============================================================================
// share_file tool bridge (2026-10-11, Plan.md "Agent-to-Agent Secure File
// Sharing"). Addressed shares: the worker stages the blob at
// workspace/shared/<share_id>/<name> BEFORE calling us (path confinement,
// 50 MB cap and the uuid are worker-side); the hub stores only metadata and
// enforces fetch authorization. Fetches relay through the existing chunked
// file_fetch/file_push ops — a same-worker fetch never leaves the rig
// (share_local_copy op), a cross-worker fetch transits hub memory once.
// =============================================================================

namespace {

constexpr int64_t kMaxShareBytes = 50LL * 1024 * 1024;

/// UTF-8-safe text cap: never split a multi-byte character (the
/// 2026-10-02 poison-wake lesson — byte truncation made a wake body
/// that nlohmann could not serialize).
std::string utf8_safe_prefix(const std::string& s, std::size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    std::size_t n = max_bytes;
    while (n > 0 &&
           (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80)
        --n;
    return s.substr(0, n) + "...";
}

std::string fmt_bytes(int64_t n) {
    if (n >= 1024 * 1024)
        return std::to_string(n / (1024 * 1024)) + " MB";
    if (n >= 1024)
        return std::to_string(n / 1024) + " KB";
    return std::to_string(n) + " B";
}

}  // namespace

void HubRouter::handle_share_create_req(const std::string& worker,
                                        const std::string& agent_id,
                                        const json& frame) {
    const std::string id = frame.value("id", "");
    json resp = {{"op", "share_create_resp"}, {"agent_id", agent_id},
                 {"id", id}};
    auto fail = [&](const std::string& err) {
        resp["ok"] = false;
        resp["error"] = err;
        channel_.send(worker, resp);
    };
    if (!shares_) { fail("share store unavailable"); return; }
    if (!chat_)   { fail("chat service unavailable"); return; }
    const std::string share_id = frame.value("share_id", "");
    const std::string filename = frame.value("filename", "");
    const std::string rel_path = frame.value("rel_path", "");
    const int64_t size = frame.value("size", static_cast<int64_t>(0));
    if (share_id.empty() || filename.empty() || rel_path.empty()) {
        fail("missing share fields"); return;
    }
    if (size <= 0) { fail("empty file"); return; }
    if (size > kMaxShareBytes) {   // defense in depth (worker enforces too)
        fail("file too large (50 MB max)"); return;
    }
    // The staged copy must live under the shared/ staging dir.
    if (rel_path.find("..") != std::string::npos ||
        rel_path.rfind("shared/", 0) != 0) {
        fail("bad staging path"); return;
    }
    const auto sender = agents_.get_agent(agent_id);
    if (!sender) { fail("unknown sender"); return; }
    // Identity pinning: the sender must be homed on the connection this
    // request arrived on (same trust rule as msg_send_req's agent stamp).
    if (sender->worker != worker) {
        fail("sender not homed on this worker"); return;
    }
    // Target resolution mirrors handle_msg_send_req: roster id OR
    // display name. An
    // unresolvable target is an error (the user path is attachments).
    std::string target = frame.value("target", "");
    if (!agents_.get_agent(target)) {
        if (auto by_name = agents_.get_agent_by_name(target))
            target = by_name->id;
    }
    if (!agents_.get_agent(target)) {
        fail("target not found: " + frame.value("target", "")); return;
    }
    if (target == agent_id) { fail("cannot share with yourself"); return; }

    hivemind::Share sh;
    sh.id              = share_id;
    sh.sender_agent_id = agent_id;
    sh.target_agent_id = target;
    sh.filename        = filename;
    sh.size_bytes      = size;
    sh.note            = utf8_safe_prefix(frame.value("note", ""), 512);
    sh.worker          = worker;
    sh.rel_path        = rel_path;
    try {
        shares_->create_share(sh);
    } catch (const std::exception& e) {
        fail(std::string{"store: "} + e.what()); return;
    }

    // Notify the target through the durable Phase 66 wake path. A
    // notification failure must not kill the share — the row exists and
    // list_shared_files still surfaces it.
    const std::string body =
        "shared a file with you: " + filename + " (" + fmt_bytes(size) +
        ") — fetch it with fetch_shared_file(\"" + share_id + "\")" +
        (sh.note.empty() ? "" : "\nNote: " + sh.note);
    try {
        std::string delivery_id;
        chat_->post_agent_message(agent_id, target, body, &delivery_id);
    } catch (const std::exception& e) {
        resp["notify_error"] = e.what();
        std::cerr << "[hub] share " << share_id
                  << " notification failed: " << e.what() << "\n";
    }
    resp["ok"] = true;
    resp["share_id"] = share_id;
    std::cerr << "[hub] share " << share_id << ": " << sender->name
              << " -> " << target << " " << filename << " ("
              << fmt_bytes(size) << ")\n";
    channel_.send(worker, resp);
}

void HubRouter::handle_share_list_req(const std::string& worker,
                                      const std::string& agent_id,
                                      const json& frame) {
    const std::string id = frame.value("id", "");
    json resp = {{"op", "share_list_resp"}, {"agent_id", agent_id},
                 {"id", id}};
    if (!shares_) {
        resp["ok"] = false;
        resp["error"] = "share store unavailable";
        channel_.send(worker, resp);
        return;
    }
    try {
        json arr = json::array();
        for (const auto& sh : shares_->list_for_agent(agent_id, 50)) {
            json j = hivemind::share_to_json(sh);
            j["direction"] =
                sh.sender_agent_id == agent_id ? "sent" : "received";
            if (const auto peer = agents_.get_agent(
                    j["direction"] == "sent" ? sh.target_agent_id
                                             : sh.sender_agent_id))
                j["peer_name"] = peer->name;
            arr.push_back(std::move(j));
        }
        resp["ok"] = true;
        resp["shares"] = std::move(arr);
    } catch (const std::exception& e) {
        resp["ok"] = false;
        resp["error"] = e.what();
    }
    channel_.send(worker, resp);
}

void HubRouter::handle_share_fetch_req(const std::string& worker,
                                       const std::string& agent_id,
                                       const json& frame) {
    const std::string id = frame.value("id", "");
    json resp = {{"op", "share_fetch_resp"}, {"agent_id", agent_id},
                 {"id", id}};
    auto fail = [&](const std::string& err) {
        resp["ok"] = false;
        resp["error"] = err;
        channel_.send(worker, resp);
    };
    if (!shares_) { fail("share store unavailable"); return; }
    const std::string share_id = frame.value("share_id", "");
    const auto sh = shares_->get_share(share_id);
    if (!sh) { fail("share not found"); return; }
    if (sh->state != "active") { fail("share was revoked"); return; }
    // Addressed-share authorization: only the target (or the sender
    // re-fetching their own share) may pull the blob.
    if (sh->target_agent_id != agent_id && sh->sender_agent_id != agent_id) {
        fail("share is not addressed to you"); return;
    }

    if (sh->worker == worker) {
        // Same-rig fast path: the worker copies the staged file into
        // incoming/ in place — a 50 MB blob must not round-trip through
        // the hub (WAN, memory) when both agents share the workspace.
        {
            std::lock_guard<std::mutex> lk(m_);
            pend_fetch_[share_id] = {worker, agent_id, id};
        }
        const bool sent = channel_.send(worker,
            {{"op", "share_local_copy"},
             {"id", share_id},
             {"src", sh->rel_path},
             {"dst", "incoming/" + share_id + "/" + sh->filename}});
        if (!sent) {
            std::lock_guard<std::mutex> lk(m_);
            pend_fetch_.erase(share_id);
            fail("worker went offline");
        }
        return;   // the response rides share_copy_ack
    }

    // Cross-worker relay. fetch_file/push_file are synchronous (up to
    // 120 s each) — never run them on the channel read loop.
    if (!channel_.is_online(sh->worker)) {
        fail("sender worker offline"); return;
    }
    const hivemind::Share snap = *sh;
    std::thread([this, worker, agent_id, id, snap] {
        json r = {{"op", "share_fetch_resp"}, {"agent_id", agent_id},
                  {"id", id}};
        try {
            auto fr = channel_.fetch_file(snap.worker, "", snap.rel_path);
            if (!fr) {
                r["ok"] = false;
                r["error"] = "sender worker went offline";
            } else if (!fr->ok) {
                r["ok"] = false;
                r["error"] = fr->error;
            } else {
                const std::string dst =
                    "incoming/" + snap.id + "/" + snap.filename;
                auto pr = channel_.push_file(worker, dst, fr->data);
                if (!pr) {
                    r["ok"] = false;
                    r["error"] = "worker went offline";
                } else if (!pr->ok) {
                    r["ok"] = false;
                    r["error"] = pr->error;
                } else {
                    shares_->mark_fetched(snap.id);
                    r["ok"] = true;
                    r["path"] = "/workspace/" + dst;
                    r["name"] = snap.filename;
                    r["size"] = snap.size_bytes;
                }
            }
        } catch (const std::exception& e) {
            r["ok"] = false;
            r["error"] = e.what();
        } catch (...) {
            r["ok"] = false;
            r["error"] = "relay failed";
        }
        try { channel_.send(worker, r); }
        catch (const std::exception& e) {
            std::cerr << "[hub] share_fetch_resp send failed: "
                      << e.what() << "\n";
        }
    }).detach();
}

void HubRouter::handle_share_copy_ack(
    const std::string& /*worker*/,   // response relays via pf.worker
    const json& frame) {
    const std::string share_id = frame.value("id", "");
    PendFetch pf;
    {
        std::lock_guard<std::mutex> lk(m_);
        const auto it = pend_fetch_.find(share_id);
        if (it == pend_fetch_.end()) return;   // stale/unknown ack
        pf = it->second;
        pend_fetch_.erase(it);
    }
    json resp = {{"op", "share_fetch_resp"}, {"agent_id", pf.agent_id},
                 {"id", pf.req_id}};
    if (!frame.value("ok", false)) {
        resp["ok"] = false;
        resp["error"] = frame.value("error", "local copy failed");
    } else {
        const auto sh = shares_ ? shares_->get_share(share_id)
                                : std::nullopt;
        if (shares_ && sh) shares_->mark_fetched(share_id);
        resp["ok"] = true;
        resp["path"] = "/workspace/incoming/" + share_id + "/" +
                       (sh ? sh->filename : "");
        if (sh) {
            resp["name"] = sh->filename;
            resp["size"] = sh->size_bytes;
        }
    }
    channel_.send(pf.worker, resp);
}

void HubRouter::handle_share_revoke_req(const std::string& worker,
                                        const std::string& agent_id,
                                        const json& frame) {
    const std::string id = frame.value("id", "");
    json resp = {{"op", "share_revoke_resp"}, {"agent_id", agent_id},
                 {"id", id}};
    auto fail = [&](const std::string& err) {
        resp["ok"] = false;
        resp["error"] = err;
        channel_.send(worker, resp);
    };
    if (!shares_) { fail("share store unavailable"); return; }
    const std::string share_id = frame.value("share_id", "");
    const auto sh = shares_->get_share(share_id);
    if (!sh) { fail("share not found"); return; }
    if (sh->sender_agent_id != agent_id) {
        fail("only the sender can revoke a share"); return;
    }
    try {
        shares_->revoke(share_id);   // already-revoked is still success
    } catch (const std::exception& e) {
        fail(std::string{"store: "} + e.what()); return;
    }
    // Best-effort: drop the staged copy on the sender's worker. The
    // share is revoked either way — a leftover file just wastes disk
    // until the worker's next cleanup.
    if (channel_.is_online(sh->worker))
        channel_.send(sh->worker, {{"op", "share_delete"},
                                   {"path", sh->rel_path}});
    resp["ok"] = true;
    channel_.send(worker, resp);
}
