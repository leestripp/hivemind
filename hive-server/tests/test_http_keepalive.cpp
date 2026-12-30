// ============================================================================
// Persistent connections alternate live polls and thread history. See docs/api.md.
// ============================================================================
#include <http/HttpRequest.h>
#include <cassert>
#include <string>

int main() {
    OmniNet::HTTP::Request req;
    auto get = [&](const std::string& path) {
        req.reset();
        req.parse("GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
        assert(req.path() == path.substr(0, path.find('?')));
    };
    get("/api/threads/one/messages?after=cursor");
    assert(req.queryParameter("after", "") == "cursor");
    get("/api/threads/one/messages?limit=300");
    assert(!req.queryParameter("after"));
    assert(req.queryParameter("limit", "") == "300");
    get("/api/files/download?path=attachments%2Ftest.png&worker=first");
    assert(!req.queryParameter("limit"));
    assert(req.queryParameter("path", "") == "attachments/test.png");
    get("/api/threads/two/messages");
    assert(!req.queryParameter("path"));
    assert(!req.queryParameter("worker"));
    assert(!req.queryParameter("after"));
}
