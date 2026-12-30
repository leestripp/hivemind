// Replay, loss and duplicate protection on the worker.
#include "TaskJournal.h"
#include <cassert>
#include <unistd.h>
using nlohmann::json;
int main() {
    namespace fs = std::filesystem;
    auto dir = fs::temp_directory_path() / ("cli-journal-" + std::to_string(getpid()));
    const std::string id = "cli-01234567-abcd-4000-8000-0123456789ab";
    json req = {{"id", id}, {"task", id}, {"agent_id", "a"}, {"thread_id", "t"}, {"text", "PRIVATE"}};
    json delta = {{"op", "task_delta"}, {"task", id}, {"agent", "a"}, {"text", "hello"}};
    json done = {{"op", "task_result"}, {"task", id}, {"agent", "a"}, {"body", "ok"}};
    {
        hwfleet::TaskJournal tasks(dir);
        assert(tasks.begin(req).is_null());
        assert(tasks.record(delta) && delta["seq"] == 1);
        assert(tasks.record(delta) && delta["seq"] == 2);
        assert(tasks.resume(req)["text"] == "hellohello");
        assert(tasks.begin(req)["seq"] == 2);
        std::ifstream in(dir / id);
        std::string contents;
        std::getline(in, contents);
        assert(contents.find("PRIVATE") == std::string::npos);
        assert(tasks.record(done));
        assert(!tasks.record(delta));
        req["agent_id"] = "b";
        assert(tasks.resume(req)["error_code"] == "outcome_unknown");
        tasks.acknowledge(req);
        req["agent_id"] = "a";
    }
    {
        hwfleet::TaskJournal tasks(dir);
        assert(tasks.resume(req) == done);
        assert(tasks.begin(req) == done);
        tasks.acknowledge(req);
        assert(tasks.begin(req)["error_code"] == "outcome_unknown");
        req["task"] = req["id"] = "cli-11234567-abcd-4000-8000-0123456789ab";
        assert(tasks.begin(req).is_null());
    }
    hwfleet::TaskJournal restarted(dir);
    assert(restarted.begin(req)["error_code"] == "outcome_unknown");
    fs::remove_all(dir);
}
