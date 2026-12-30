// CLI delivery contract with real stores and a controlled worker link.
#include "hivemind/ChatService.h"
#include "hivemind/HubRouter.h"
#include "hivemind/AgentStore.h"
#include "hivemind/ThreadStore.h"
#include "hivemind/DeliveryStore.h"
#include "hivemind/WorkerChannel.h"
#include "hivemind/WorkerStore.h"
#include "hivemind/RoutineStore.h"
#include "hivemind/SecretStore.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <vector>

namespace fs = std::filesystem;

#include "hivemind/CliProfile.h"
using nlohmann::json;
class MockHub : public HubRouter {
  public:
    using HubRouter::HubRouter;
    bool accept = false;
    std::string last;
    bool dispatch_cli(const RosterAgent&, const std::string&, const std::string&,
                      const std::string& task) override {
        last = task;
        return accept;
    }
};

int main() {
    setenv("HIVEMIND_RELAY_TTL_S", "900", 1);

    fs::path tmp = fs::temp_directory_path() / "hivemind_test_cli_delivery";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    AgentStore agents{tmp / "agents.db"};
    ThreadStore threads{tmp / "threads.db"};
    RoutineStore routines{tmp / "routines.db"};
    WorkerStore wstore{tmp / "workers.db"};
    WorkerChannel wchannel{wstore, 0, "127.0.0.1"};
    hivemind::SecretStore secrets{tmp / "secrets.db", tmp / "secrets.key"};
    MockHub hub{agents, threads, wchannel, routines, secrets};
    hivemind::DeliveryStore deliveries{tmp / "deliveries.db"};

    auto profile = hivemind::cli::profile({{"engine", "codex"}});
    auto a = agents.create_agent("Ada", "", "shared", "", "rig", "", "", 0, false, {},
                                 profile);
    assert(agents.get_agent(a.id)->cli == profile);
    auto dm = threads.create_thread("Ada", "dm", {a.id});
    std::string id;
    {
        ChatService chat{agents, threads, hub, deliveries};
        hub.set_chat_service(&chat);
        chat.post_user_message(dm.id, "one");
        chat.post_user_message(dm.id, "two");
        assert(deliveries.pending_cli().empty());
        hub.accept = true;
        chat.on_agent_ready(a.id);
        id = hub.last;
        assert(id.starts_with("cli-") && id.size() == 40);
        assert(deliveries.pending_cli().size() == 2);
        chat.acknowledge(id, "started", "");
        chat.acknowledge(id, "received", "");
        for (auto& row : deliveries.pending_cli())
            assert(row.stage == "started");
        assert(chat.append_delta(id, "one", 1));
        assert(chat.append_delta(id, "one", 1));
        assert(!chat.append_delta(id, "three", 3));
        assert(chat.agent_activity().at(a.id).partial == "one");
        assert(chat.append_delta(id, "all", 3, true));
        assert(chat.agent_activity().at(a.id).partial == "all");
    }
    assert(deliveries.retire_untracked_dispatches() == 0);
    ChatService chat{agents, threads, hub, deliveries};
    hub.set_chat_service(&chat);
    assert(chat.owns_turn(id, a.id, "rig", dm.id));
    hub.on_worker_frame("rig", {{"op","agent_status"},{"state","ready"},{"agent",a.id},
                                {"capabilities",{{"profile",profile}}}});
    json telemetry = {{"op","task_usage"},{"task",id},{"agent",a.id},{"thread_id",dm.id},
                      {"usage",{{"response_tokens",123}}}};
    hub.on_worker_frame("other", telemetry);
    assert(!hub.cli_status(a.id).contains("usage"));
    hub.on_worker_frame("rig", telemetry);
    assert(hub.cli_status(a.id).at("usage").at("response_tokens") == 123);
    json prompt = {{"op","task_approval"},{"task",id},{"agent",a.id},{"thread_id",dm.id},
                   {"id","1"},{"detail","pwd"}};
    hub.on_worker_frame("other",prompt);
    assert(!hub.cli_status(a.id).contains("approval"));
    hub.on_worker_frame("rig",prompt);
    assert(hub.cli_status(a.id).at("approval").at("detail")=="pwd");
    assert(!hub.answer_approval(a.id,id,"wrong",true));
    assert(!hub.answer_approval(a.id,"stale","1",true));
    assert(hub.cli_status(a.id).contains("approval"));
    hub.answer_approval(a.id,id,"1",false);
    assert(!hub.cli_status(a.id).contains("approval"));
    prompt["id"]="2";
    hub.on_worker_frame("rig",prompt);
    json result = {
        {"op", "task_result"}, {"agent", a.id}, {"thread_id", dm.id}, {"task", id}, {"body", "answer"}};
    hub.on_worker_frame("other", result);
    assert(chat.agent_activity().contains(a.id));
    hub.on_worker_frame("rig", result);
    hub.on_worker_frame("rig", result);
    assert(!hub.cli_status(a.id).contains("approval"));
    telemetry["usage"]["response_tokens"] = 987;
    hub.on_worker_frame("rig", telemetry);
    assert(hub.cli_status(a.id).at("usage").at("response_tokens") == 123);
    assert(deliveries.pending_cli().empty());
    for (auto& row : deliveries.find_all_by_task(id))
        assert(row.stage == "completed" && row.state == "done");
    int replies = 0;
    for (auto& msg : threads.list_messages(dm.id))
        if (msg.body == "answer")
            ++replies;
    assert(replies == 1);
    chat.post_user_message(dm.id, "stop me");
    assert(hub.last != id);
    chat.cancel_thread(dm.id);
    result["task"] = hub.last;
    result["body"] = "late";
    hub.on_worker_frame("rig", result);
    for (auto& msg : threads.list_messages(dm.id))
        assert(msg.body != "late");
    assert(deliveries.pending_cli().empty());
    fs::remove_all(tmp);
}
