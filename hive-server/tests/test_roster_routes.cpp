// tests/test_roster_routes.cpp — Phase 11.6: HTTP-level tests for the
// queue-driven chat routes (fan-in, cancel, delete) + error paths.
// Spins a real OmniNet server on an ephemeral port; no LLM (turns fail
// fast in the background — queue semantics are what's under test).
#include "hivemind/routes/RosterRoutes.h"
#include "hivemind/ChatService.h"
#include "hivemind/DeliveryStore.h"
#include "hivemind/HubRouter.h"
#include "hivemind/WorkerChannel.h"
#include "hivemind/WorkerStore.h"
#include "hivemind/RoutineStore.h"
#include "hivemind/SecretStore.h"

#include <OmniNet.h>
#include <nlohmann/json.hpp>

#include <cassert>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

OmniNet::HTTP::ClientResponse request(const std::string& method,
                                      uint16_t port,
                                      const std::string& path,
                                      const json& body = json()) {
    OmniNet::HTTP::ClientRequest req;
    req.method(method)
       .url("http://127.0.0.1:" + std::to_string(port) + path)
       .header("Content-Type", "application/json");
    if (!body.is_null()) req.body(body.dump());
    auto res = OmniNet::HTTP::Client::get_instance().send_blocking(req);
    assert(res && "request failed to reach server");
    return *res;
}

json jget(uint16_t port, const std::string& path) {
    return json::parse(request("GET", port, path).bodyAsString());
}

} // namespace

int main() {
    fs::path tmp = fs::temp_directory_path() / "hivemind_test_roster_routes";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    AgentStore agents{tmp / "agents.db"};
    ThreadStore threads{tmp / "threads.db"};
    RoutineStore routines{tmp / "routines.db"};
    WorkerStore wstore{tmp / "workers.db"};
    WorkerChannel wchannel{wstore, 0, "127.0.0.1"};   // never start()ed
    hivemind::SecretStore secrets{tmp / "secrets.db",
                                  tmp / "secrets.key"};
    HubRouter hub{agents, threads, wchannel, routines,
                  secrets};
    hivemind::DeliveryStore deliveries{tmp / "deliveries.db"};
    ChatService chat{agents, threads, hub, deliveries};

    OmniNet::HTTP::Server::Config cfg;
    cfg.port = 0;                       // ephemeral
    OmniNet::HTTP::Server server{cfg};
    register_roster_routes(server, agents, threads, hub, chat, routines, wstore,
                           nullptr);
    server.startAsync();
    // wait for bind (port() is the CONFIGURED port; boundPort() is actual)
    for (int i = 0; i < 50 && server.boundPort() == 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const uint16_t port = server.boundPort();
    assert(port != 0);

    // ── setup: two roster agents ──────────────────────────────────────────
    const std::string wkey = wstore.enroll("testrig");

    // Regression (2026-08-30): unknown/absent worker must be REJECTED --
    // a "local"/ghost worker creates a zombie agent that never spawns.
    auto r = request("POST", port, "/api/agents",
                     {{"name", "Zed"}, {"role", "coder"}});
    assert(r.statusCode() == 400);
    r = request("POST", port, "/api/agents",
                {{"name", "Zed"}, {"role", "coder"}, {"worker", "local"}});
    assert(r.statusCode() == 400);

    r = request("POST", port, "/api/agents",
                {{"name", "UnknownModel"}, {"role", "coder"},
                 {"worker", "testrig"}, {"model", "not-registered"}});
    assert(r.statusCode() == 400);
    assert(jget(port, "/api/agents")["agents"].empty());

    r = request("POST", port, "/api/agents",
                {{"name", "Alpha"}, {"role", "coder"}, {"worker", "testrig"},
                 {"avatar", "engineering-female"}});
    assert(r.statusCode() == 201);
    const std::string a1 = json::parse(r.bodyAsString())["id"];
    assert(json::parse(r.bodyAsString())["avatar"] == "engineering-female");
    assert(jget(port, "/api/agents/" + a1)["avatar"] == "engineering-female");
    r = request("PATCH", port, "/api/agents/" + a1,
                {{"model", "still-not-registered"}});
    assert(r.statusCode() == 400);
    r = request("PATCH", port, "/api/agents/" + a1, {{"role", "builder"}});
    assert(r.statusCode() == 200);
    assert(jget(port, "/api/agents/" + a1)["avatar"] == "engineering-female");
    r = request("POST", port, "/api/agents",
                {{"name", "Beta"}, {"role", "reviewer"}, {"worker", "testrig"}});
    const std::string a2 = json::parse(r.bodyAsString())["id"];

    assert(jget(port, "/api/agents/" + a2)["host_tcp_ports"].empty());

    // Host-service grants are a typed, normalized array. Create may persist
    // while a worker is offline; changing an existing container may not.
    r = request("POST", port, "/api/agents",
                {{"name", "Networked"}, {"worker", "testrig"},
                 {"host_tcp_ports", json::array({8765, 8090, 8765})}});
    assert(r.statusCode() == 201);
    const std::string network_agent = json::parse(r.bodyAsString())["id"];
    assert(json::parse(r.bodyAsString())["host_tcp_ports"] ==
           json::array({8090, 8765}));
    assert(jget(port, "/api/agents/" + network_agent)["host_tcp_ports"] ==
           json::array({8090, 8765}));
    r = request("PATCH", port, "/api/agents/" + network_agent,
                {{"host_tcp_ports", json::array({8188})}});
    assert(r.statusCode() == 409);   // worker offline: no unapplied promise
    assert(jget(port, "/api/agents/" + network_agent)["host_tcp_ports"] ==
           json::array({8090, 8765}));

    const json bad_ports[] = {
        json("8090"), json(nullptr), json::object(),
        json::array({"-T,auto"}), json::array({1.5}), json::array({true}),
        json::array({0}), json::array({65536}), json::array({nullptr}),
    };
    for (const auto& value : bad_ports) {
        r = request("POST", port, "/api/agents",
                    {{"name", "BadPorts"}, {"worker", "testrig"},
                     {"host_tcp_ports", value}});
        assert(r.statusCode() == 400);
        assert(!agents.get_agent_by_name("BadPorts"));
    }
    r = request("POST", port, "/api/agents",
                {{"name", "BadHostPorts"}, {"worker", "testrig"},
                 {"host_agent", true}, {"host_tcp_ports", json::array({8090})}});
    assert(r.statusCode() == 400);
    assert(!agents.get_agent_by_name("BadHostPorts"));

    // ── Phase 35: agent type validation ───────────────────────────────────
    // type=gpu on a worker with no gpu cap -> 400
    r = request("POST", port, "/api/agents",
                {{"name", "Forge"}, {"role", "render"}, {"worker", "testrig"},
                 {"type", "gpu"}});
    assert(r.statusCode() == 400);

    // testrig advertises gpu -> accepted, and type round-trips
    wstore.validate(wkey, R"({"arch":"x86_64","gpu":"amd"})");
    r = request("POST", port, "/api/agents",
                {{"name", "Forge"}, {"role", "render"}, {"worker", "testrig"},
                 {"type", "gpu"}});
    assert(r.statusCode() == 201);
    const std::string a3 = json::parse(r.bodyAsString())["id"];
    assert(json::parse(r.bodyAsString())["type"] == "gpu");
    assert(jget(port, "/api/agents/" + a3)["type"] == "gpu");   // persisted

    // moving the gpu agent onto a gpu-less worker -> 400 (effective type)
    wstore.enroll("plainrig");
    r = request("PATCH", port, "/api/agents/" + a3,
                {{"worker", "plainrig"}});
    assert(r.statusCode() == 400);

    // PATCH type=default clears back to standard
    r = request("PATCH", port, "/api/agents/" + a3, {{"type", "default"}});
    assert(r.statusCode() == 200);
    assert(jget(port, "/api/agents/" + a3)["type"] == "");

    for (const auto& profile : std::vector<json>{
             {{"engine","codex"},{"approval","on-request"},{"sandbox","danger-full-access"}},
             {{"engine","kimi"},{"approval","manual"}},
             {{"engine","icarus"},{"approval","auto"},{"model","local"},{"effort","high"}}}) {
        r = request("PATCH", port, "/api/agents/" + a3, {{"cli",profile}});
        assert(r.statusCode() == 200);
        auto agent = jget(port, "/api/agents/" + a3);
        assert(!agent.contains("model") && !agent.contains("thinking_level"));
        for (auto& [k,v] : profile.items()) assert(agent["cli"][k] == v);
    }
    for (auto invalid : std::vector<json>{{{"engine","legacy"}}, {{"engine","kimi"},{"sandbox","read-only"}},
                                         {{"engine","codex"},{"approval","auto"}}}) {
        r = request("PATCH", port, "/api/agents/" + a3, {{"cli",invalid}});
        assert(r.statusCode() == 400);
        assert(jget(port, "/api/agents/" + a3)["cli"]["engine"] == "icarus");
    }

    // A bad level must not be stored or restart a healthy agent. A fresh
    // engine cannot use the previous engine's model catalog.
    {
        const auto prior = jget(port, "/api/agents/" + a3)["cli"];
        json models = json::array({{{"id","local"},{"levels",{"high","low"}}},
                                   {{"id","other"},{"levels",{"medium"}}}});
        hub.on_worker_frame("testrig", {{"op","agent_status"}, {"agent",a3}, {"state","ready"},
            {"capabilities",{{"profile",prior},{"models",models}}}});
        for (auto bad : std::vector<json>{
                {{"engine","icarus"},{"model","local"},{"effort","high in"}},
                {{"engine","icarus"},{"model","local"},{"effort","medium"}},
                {{"engine","icarus"},{"model","unknown"}},
                {{"engine","codex"},{"model","unknown"},{"effort","high in"}}}) {
            r = request("PATCH", port, "/api/agents/" + a3, {{"cli",bad}});
            assert(r.statusCode() == 400);
            assert(jget(port, "/api/agents/" + a3)["cli"] == prior);
            assert(hub.cli_status(a3).at("models") == models);
        }
        auto next = prior;
        next["effort"] = "low";
        assert(request("PATCH", port, "/api/agents/" + a3, {{"cli",next}}).statusCode() == 200);
        assert(jget(port, "/api/agents/" + a3)["cli"] == next);
    }

    // 2026-10-01: routine threads NEVER badge — the scheduler posts the
    // fire prompt as sender_kind 'user', so the user-posted gate alone
    // would badge every routine.
    {
        auto rt = threads.create_thread("routine: nightly", "routine",
                                        {"some-agent"});
        threads.set_kind(rt.id, "routine");   // create_thread normalizes
                                              // kind (1 agent -> dm)
        threads.add_message(rt.id, "user", "", "routine fire prompt");
        threads.add_message(rt.id, "agent", "some-agent", "agent report");
        const json tl = jget(port, "/api/threads");
        for (auto& t : tl["threads"]) {
            if (t["id"] == rt.id) {
                assert(t["unread"] == 0);   // gated, despite user-kind msg
                break;
            }
        }
        threads.delete_thread(rt.id);
    }

    // ── thread create validation ──────────────────────────────────────────
    r = request("POST", port, "/api/threads", {{"agent_ids", json::array()}});
    assert(r.statusCode() == 400);                       // empty agent_ids
    r = request("POST", port, "/api/threads",
                {{"agent_ids", json::array({"no-such-agent"})}});
    assert(r.statusCode() == 400);                       // unknown agent

    // ── group thread (fan-in target) ──────────────────────────────────────
    r = request("POST", port, "/api/threads",
                {{"title", "design review"}, {"kind", "group"},
                 {"agent_ids", json::array({a1, a2})}});
    assert(r.statusCode() == 201);
    const std::string gid = json::parse(r.bodyAsString())["id"];

    // ── DM dedup: reuse_dm returns the same thread ────────────────────────
    r = request("POST", port, "/api/threads",
                {{"agent_ids", json::array({a1})}, {"reuse_dm", true}});
    assert(r.statusCode() == 201);
    const std::string dm1 = json::parse(r.bodyAsString())["id"];
    r = request("POST", port, "/api/threads",
                {{"agent_ids", json::array({a1})}, {"reuse_dm", true}});
    assert(r.statusCode() == 200 && json::parse(r.bodyAsString())["id"] == dm1);
    // without reuse_dm a fresh thread is created
    r = request("POST", port, "/api/threads", {{"agent_ids", json::array({a1})}});
    const std::string decoy = json::parse(r.bodyAsString())["id"];
    assert(decoy != dm1);

    // ── DM hijack resistance (2026-09-30 incident): the fresh thread above
    // is a NEWER dm-kind thread for the same agent — it must NOT shadow the
    // canonical DM. reuse_dm resolves the OLDEST 1:1 thread, so an added
    // thread can never hijack clients (Android voice app, roster clicks).
    r = request("POST", port, "/api/threads",
                {{"agent_ids", json::array({a1})}, {"reuse_dm", true}});
    assert(r.statusCode() == 200 && json::parse(r.bodyAsString())["id"] == dm1);

    // ── queue: post a message → 202 processing, message persisted ─────────
    r = request("POST", port, "/api/threads/" + gid + "/messages",
                {{"body", "what do you two think?"}});
    assert(r.statusCode() == 202);
    auto posted = json::parse(r.bodyAsString());
    assert(posted["status"] == "processing");
    assert(posted.contains("message_id"));

    auto msgs = jget(port, "/api/threads/" + gid + "/messages");
    // ba6c27a: a failed dispatch (workers are offline in this test) posts a
    // visible system message per participant, synchronously, right after the
    // user message — so the thread holds 1 user + N system messages. Assert
    // on the USER message, not the total count.
    int user_msgs = 0;
    for (const auto& m : msgs["messages"])
        if (m.value("sender_kind", "") == "user") {
            ++user_msgs;
            assert(m["body"] == "what do you two think?");
        }
    assert(user_msgs == 1);

    // empty body rejected
    r = request("POST", port, "/api/threads/" + gid + "/messages", {{"body", ""}});
    assert(r.statusCode() == 400);

    // ── activity endpoint shape (turns may already have failed — no LLM) ──
    auto act = jget(port, "/api/threads/" + gid + "/activity");
    assert(act.contains("busy") && act.contains("turns"));

    // ── cancel: 202, idempotent-ish (no live turns is fine) ───────────────
    r = request("POST", port, "/api/threads/" + gid + "/cancel", json::object());
    assert(r.statusCode() == 202);
    r = request("POST", port, "/api/threads/no-such/cancel", json::object());
    assert(r.statusCode() == 404);

    // ── fan-in: both agents were participants of the group thread ─────────
    auto tj = jget(port, "/api/threads/" + gid);
    assert(tj["agent_ids"].size() == 2);

    // ── delete: thread gone afterwards ────────────────────────────────────
    r = request("DELETE", port, "/api/threads/" + gid);
    assert(r.statusCode() == 200);
    r = request("GET", port, "/api/threads/" + gid);
    assert(r.statusCode() == 404);
    r = request("DELETE", port, "/api/threads/" + gid);
    assert(r.statusCode() == 404);                       // double delete

    // messages endpoint on deleted thread 404s too
    r = request("GET", port, "/api/threads/" + gid + "/messages");
    assert(r.statusCode() == 404);

    // No singleton on fresh boot or fallback routing from old workers.
    hub.set_chat_service(&chat);
    hub.on_worker_frame("testrig", {{"op", "user_msg"}, {"agent", a1},{"text", "old client"}});
    hub.on_worker_frame("testrig", {{"op", "agent_msg"}, {"agent", a1},
                                    {"target", "user"}, {"text", "not a teammate"}});
    hub.on_worker_frame("testrig", {{"op","msg_send_req"},{"agent",a1},{"id","unknown"},
                                    {"target","missing"},{"text","do not redirect"}});
    assert(request("GET",port,"/api/threads/user").statusCode()==404);
    assert(request("GET",port,"/api/threads/user/messages").statusCode()==404);
    assert(!threads.get_thread("user"));

    // ── Phase 72: host agents use capability checks, not acknowledgments ──
    r = request("POST", port, "/api/agents",
                {{"name", "Rooty"}, {"worker", "testrig"},
                 {"host_agent", true}});
    assert(r.statusCode() == 409);   // worker has not opted in

    wstore.validate(wkey,
                    R"({"arch":"x86_64","gpu":"amd","host_agents":true})");
    r = request("POST", port, "/api/agents",
                {{"name", "Rooty"}, {"worker", "testrig"},
                 {"host_agent", true}, {"require_approval", true},
                 {"host_agent_ack", "legacy-value-is-ignored"}});
    assert(r.statusCode() == 201);
    assert(!json::parse(r.bodyAsString()).contains("require_approval"));
    const std::string a4 = json::parse(r.bodyAsString())["id"];
    assert(jget(port, "/api/agents/" + a4)["host_agent"] == true);

    // A bare-metal delete while its worker is offline must be atomic: no
    // roster deletion and no thread/routine cascade, because the hub cannot
    // remove the remote Unix account. This used to strand hivex-* users.
    r = request("DELETE", port, "/api/agents/" + a4);
    assert(r.statusCode() == 409);
    assert(jget(port, "/api/agents/" + a4)["host_agent"] == true);

    r = request("PATCH", port, "/api/agents/" + a2,
                {{"host_agent", true}});
    assert(r.statusCode() == 200);
    auto updated = jget(port, "/api/agents/" + a2);
    assert(updated["host_agent"] == true);
    assert(!updated.contains("require_approval"));

    r = request("PATCH", port, "/api/agents/" + a2, {{"worker", "plainrig"}});
    assert(r.statusCode() == 409);
    r = request("PATCH", port, "/api/agents/" + a2, {{"host_agent", false}});
    assert(r.statusCode() == 200);
    r = request("PATCH", port, "/api/agents/" + a2, {{"host_agent", "yes"}});
    assert(r.statusCode() == 400);

    // ── Notification route: malformed JSON types are client errors, not
    // uncaught json::value() exceptions. Exercise the real HTTP boundary.
    r = request("POST", port, "/api/notifications", json::array({1, 2, 3}));
    assert(r.statusCode() == 400);
    r = request("POST", port, "/api/notifications",
                {{"agent_id", 7}, {"text", "wrong id type"}});
    assert(r.statusCode() == 400);
    r = request("POST", port, "/api/notifications",
                {{"agent_id", a1}, {"app", json::object()}, {"text", "x"}});
    assert(r.statusCode() == 400);
    r = request("POST", port, "/api/notifications",
                {{"agent_id", a1}, {"title", false}, {"text", "x"}});
    assert(r.statusCode() == 400);
    r = request("POST", port, "/api/notifications",
                {{"agent_id", a1}, {"text", json::array({"x"})}});
    assert(r.statusCode() == 400);

    // The valid path persists one system message and the 500-byte cap
    // remains on a UTF-8 character boundary (the old poison-wake vector).
    r = request("POST", port, "/api/notifications",
                {{"agent_id", a1}, {"app", "sms"},
                 {"text", std::string(499, 'a') + "😀"}});
    assert(r.statusCode() == 201);
    const std::string notice_dm = json::parse(r.bodyAsString())["thread_id"];
    const auto notice_messages =
        jget(port, "/api/threads/" + notice_dm + "/messages")["messages"];
    assert(notice_messages.size() == 1);
    const std::string notice_body = notice_messages[0]["body"];
    assert(notice_messages[0].value("sender_kind", "") == "system");
    assert(notice_body == "[phone · sms] " + std::string(499, 'a'));

    // ── Agent deletion: remove EVERY message the agent authored ────────
    const auto cleanup_group = threads.create_thread(
        "deletion cleanup", "group", {a1, a2});
    threads.add_message(cleanup_group.id, "agent", a1, "delete this");
    threads.add_message(cleanup_group.id, "agent", a2, "keep this");
    threads.add_message(cleanup_group.id, "user", "", "keep the question");

    r = request("DELETE", port, "/api/agents/" + a1);
    assert(r.statusCode() == 200);
    const auto deletion = json::parse(r.bodyAsString());
    assert(deletion["messages_deleted"] == 1);   // group message
    const auto remaining =
        jget(port, "/api/threads/" + cleanup_group.id + "/messages");
    bool kept_other_agent = false, kept_user = false, saw_removal_note = false;
    for (const auto& m : remaining["messages"]) {
        assert(m.value("sender_id", "") != a1);
        if (m.value("body", "") == "keep this" &&
            m.value("sender_id", "") == a2)
            kept_other_agent = true;
        if (m.value("body", "") == "keep the question" &&
            m.value("sender_kind", "") == "user")
            kept_user = true;
        if (m.value("sender_kind", "") == "system" &&
            m.value("body", "") == "Alpha was removed from the hive.")
            saw_removal_note = true;
    }
    assert(kept_other_agent);
    assert(kept_user);
    assert(saw_removal_note);
    assert(jget(port, "/api/threads/" + cleanup_group.id)
               ["agent_ids"] == json::array({a2}));

    // ── drain background turns before exit (they fail fast: no LLM) ───────
    chat.quiesce();


    fs::remove_all(tmp);
    std::cout << "test_roster_routes OK\n";
    return 0;
}
