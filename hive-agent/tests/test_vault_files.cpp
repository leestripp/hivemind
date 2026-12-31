// Agent-side confinement and byte transfer for vault_request.
#include "tools/VaultRequestTool.h"
#include <crypto/Crypto.h>
#include <cassert>
#include <fstream>
#include <unistd.h>

namespace fs=std::filesystem;
using nlohmann::json;
struct Context final : hive::HostToolContext {
    std::string read_file(const fs::path&) override { return {}; }
    void write_file(const fs::path&, const std::string&) override {}
    std::vector<std::string> list_directory(const fs::path&) override { return {}; }
    const fs::path& project_root() const override { static const fs::path path; return path; }
};

int main() {
    auto root=fs::temp_directory_path()/("vault-file-"+std::to_string(getpid()));
    fs::create_directories(root);
    fs::create_directory_symlink("/tmp",root/"escape");
    std::string content(320000,'a');
    std::ofstream(root/"sample.mp3")<<content;
    std::string received;
    Context ctx;
    int calls=0;
    auto bridge=[&](const std::string& op,const json& args)->json {
        ++calls;
        if (op=="upload") {
            assert(args.at("offset")==received.size());
            auto bytes=OmniNet::Crypto::base64Decode(args.at("data").get<std::string>());
            assert(bytes);
            received.append(bytes->begin(),bytes->end());
            return {{"ok",true}};
        }
        if (op=="download") {
            auto offset=args.at("offset").get<size_t>();
            auto part=content.substr(offset,100000);
            return {{"ok",true},{"data",OmniNet::Crypto::base64Encode(
                std::span(reinterpret_cast<const uint8_t*>(part.data()),part.size()))}};
        }
        assert(op=="request");
        auto r=args.at("args");
        if (r.contains("filename")) assert(r["filename"]=="sample.mp3" && !r.contains("upload"));
        return {{"ok",true},{"result",{{"status","ok"},{"size",content.size()}}}};
    };
    hive::VaultRequestTool tool(root,bridge,true), restricted(root,bridge,false);
    json args={{"method","POST"},{"path","/media"},{"secret","example"},{"upload","sample.mp3"}};
    assert(restricted.execute(args,ctx).contains("error"));
    for (auto path:{"../escape","/etc/passwd","escape/anything",".private"}) {
        args["upload"]=path;
        assert(tool.execute(args,ctx).contains("error"));
    }
    assert(calls==0);
    args["upload"]="sample.mp3";
    assert(tool.execute(args,ctx)["status"]=="ok" && received==content);
    args.erase("upload"); args["method"]="GET"; args["download"]="result.mp3";
    assert(tool.execute(args,ctx)["saved"]=="result.mp3");
    assert(tool.execute(args,ctx).contains("error"));
    std::ifstream saved(root/"result.mp3");
    assert(std::string(std::istreambuf_iterator<char>(saved),{})==content);
    args["download"]="escape/outside";
    assert(tool.execute(args,ctx).contains("error"));
    args["download"]="narration/run/247.json";
    assert(tool.execute(args,ctx)["saved"]=="narration/run/247.json");
    assert(fs::file_size(root/"narration/run/247.json")==content.size());
    assert((fs::status(root/"narration/run").permissions() & fs::perms::group_all)==fs::perms::none);
    for (auto path : {"escape/new/private", "../outside/test", "new/../escape/test",
                      "/tmp/unsafe", ".private/note", "result.mp3/sub/file"}) {
        args["download"]=path;
        assert(tool.execute(args,ctx).contains("error"));
    }
    assert(!fs::exists(root/"new"));
    fs::remove_all(root);
}
