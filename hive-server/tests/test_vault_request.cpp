// ============================================================================
// Broker policy and disposable editorial site. See docs/api.md.
// ============================================================================
#include "hivemind/VaultRequest.h"
#include "hivemind/SecretStore.h"
#include "hivemind/DbUtil.h"
#include <cassert>
#include <filesystem>
#include <iostream>
using namespace hivemind::vault;
namespace fs = std::filesystem;
int main() {
    const auto root = fs::temp_directory_path()/hivemind::db::uuid_v4();
    fs::create_directories(root);
    hivemind::SecretStore store(root/"secrets.db");
    const std::string key = "synthetic-vault-marker";
    assert(store.put("editor",key));
    assert(store.grant("editor","bee"));
    assert(store.env_for_agent("bee").empty());
    json policy = {{"host","news.example.org"},{"auth","x-api-key"},{"rules",json::array({
        {{"path","/api/news"},{"methods",{"GET","POST"}}},
        {{"path","/api/news/*"},{"methods",{"GET","PUT","PATCH","DELETE","POST"}}}
    })}};
    json req = {{"secret","editor"},{"path","/api/news?limit=2"},{"method","GET"}};
    std::string file;
    int hits=0;
    json posts=json::array();
    auto site=[&](const Request& r)->Response {
        ++hits;
        assert(r.host=="news.example.org");
        assert((r.header=="X-API-Key" && r.credential==key) ||
               (r.header=="Authorization" && r.credential=="Bearer "+key));
        if (r.path.ends_with("/audio")) {
            assert(r.content_type.starts_with("multipart/form-data; boundary=hive-"));
            assert(r.body.contains("name=\"file\"; filename=\"test.mp3\""));
            assert(r.body.contains("fixture track"));
            return {201,"{}"};
        }
        if (r.method=="POST") posts.push_back(json::parse(r.body));
        if (r.method=="PATCH" || r.method=="PUT") posts.at(0)=json::parse(r.body);
        if (r.method=="DELETE") posts.clear();
        return {r.method=="POST"?201:200,posts.dump()};
    };
    auto live=[] {return true;};
    auto call=[&]{return perform(store,"bee",req,file,live,site);};
    assert(call()["status"]=="denied");
    for (auto host:{"localhost","127.0.0.1","169.254.169.254","test.internal","x.foo:8080",
                    "evil.com@news.example.org","bad.com/a","a.foo\r\nHost:x","https://wrong.com"}) {
        auto bad=policy;
        bad["host"]=host;
        assert(!store.set_policy("editor",bad));
    }
    assert(!public_ipv4(0x7f000001) && !public_ipv4(0xa9fea9fe) && !public_ipv4(0xc0a80001));
    assert(public_ipv4(0x08080808));
    assert(store.set_policy("editor",policy));
    assert(!store.set_policy("missing",policy));
    assert(perform(store,"other",req,file,live,site)["status"]=="denied");
    assert(perform(store,"bee",req,file,[]{return false;},site)["status"]=="denied");
    for (auto path:{"//evil.com","/api/newspaper","/api/news/../admin","/api/news/%2e%2e/",
                   "/api/news/hi#x","/api/news?a=%0D%0Aheader","/api/news/hi\\foo","https://evil.com/"})
        assert(!permitted(policy,"GET",path));
    assert(!permitted(policy,"DELETE","/api/news"));
    req["headers"]={{"Host","other"}};
    assert(call()["status"]=="invalid_argument");
    req.erase("headers");
    assert(hits==0 && call()["body"].empty());
    req["method"]="POST"; req["path"]="/api/news"; req["body"]={{"title","private fixture"}};
    assert(call()["http_status"]==201 && posts.size()==1);
    req["path"]="/api/news/1";
    for (auto method:{"PUT","PATCH"}) {
        req["method"]=method;
        req["body"]={{"title",method}};
        assert(call()["body"][0]["title"]==method);
    }
    req.erase("body");
    req["method"]="GET"; req["fields"]={"title"}; req["limit"]=1;
    assert(call()["body"][0]["title"]=="PATCH");
    req.erase("limit"); req.erase("fields"); req["download"]=true;
    assert(call()["status"]=="ok" && file==posts.dump());
    req.erase("download"); file="fixture track";
    req["method"]="POST"; req["path"]="/api/news/1/audio"; req["mime"]="audio/mpeg";
    req["filename"]="test.mp3";
    assert(call()["http_status"]==201);
    req={{"secret","editor"},{"method","DELETE"},{"path","/api/news/1"}};
    assert(call()["status"]=="ok" && posts.empty());
    policy["auth"]="bearer";
    assert(store.set_policy("editor",policy));
    req["method"]="GET";
    assert(call()["status"]=="ok");
    for (int code:{200,302,401,500}) {
        auto reply=perform(store,"bee",req,file,live,[&](const Request&){return Response{code,key};});
        assert(!reply.dump().contains(key) && reply["status"]!="ok");
    }
    auto history=store.request_history().dump();
    assert(!history.contains(key) && !history.contains("private fixture") && !history.contains("/api"));
    assert(store.revoke("editor","bee") && call()["status"]=="denied");
    assert(store.grant("editor","bee"));
    assert(store.set_policy("editor",nullptr) && call()["status"]=="denied");
    assert(store.set_policy("editor",policy) && store.remove("editor"));
    assert(store.put("editor","replacement") && store.grant("editor","bee"));
    assert(!store.policy_for("editor","bee"));
    fs::rename(root/"secrets.key",root/"saved.key");
    hivemind::SecretStore missing(root/"secrets.db");
    try { missing.put("new_item","temporary"); assert(false); }
    catch (const std::runtime_error&) {}
    assert(!fs::exists(root/"secrets.key"));
    fs::remove_all(root);
    std::cout<<"vault_request OK\n";
}
