// ============================================================================
// Generic HTTPS broker. See docs/api.md. Only the hub sees the credential.
// ============================================================================
#include "hivemind/VaultRequest.h"
#include "hivemind/Utf8.h"
#include "hivemind/SecretStore.h"
#include "hivemind/DbUtil.h"
#include <http/HttpClient.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <algorithm>
#include <memory>
#include <ranges>
#include <string_view>

extern thread_local const char* hive_vault_address; // cmake/OmniNetVault.cmake
namespace hivemind::vault {
namespace {
using namespace std::literals;
bool is_method(std::string_view s) {
    return s=="GET" || s=="POST" || s=="PUT" || s=="PATCH" || s=="DELETE";
}
bool valid_host(std::string_view host) {
    if (host.size()>253 || !host.contains('.') || host.ends_with(".local") ||
        host.ends_with(".localhost") || host.ends_with(".internal")) return false;
    for (auto label : host | std::views::split('.')) {
        std::string_view s(label.begin(),label.end());
        if (s.empty() || s.size()>63 || s.front()=='-' || s.back()=='-' ||
            s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")!=s.npos) return false;
    }
    auto tld = host.substr(host.rfind('.')+1);
    return tld.size()>=2 && tld.front()>='a' && tld.front()<='z';
}
bool path_ok(std::string_view path) {
    if (!path.starts_with('/') || path.contains("//") || path.contains("/.") || path.size()>1024)
        return false;
    return path.find_first_not_of("/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.~")==path.npos;
}
bool safe_query(std::string_view q) {
    if (q.size()>4096) return false;
    for (size_t i=0;i<q.size();++i) {
        const unsigned char c=q[i];
        if (c<33 || c>126 || c=='#' || c=='\\') return false;
        if (c=='%') {
            if (i+2>=q.size() || !std::isxdigit(q[i+1]) || !std::isxdigit(q[i+2])) return false;
            auto byte=std::stoi(std::string(q.substr(i+1,2)),nullptr,16);
            if (byte<32 || byte==127) return false;
            i+=2;
        }
    }
    return true;
}
std::string text(const json& j,const char* k) {
    return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : "";
}
bool valid_filename(const std::string& name) {
    return !name.empty() && name.size()<=160 && !name.contains('/') && path_ok("/"+name);
}
}

bool valid_policy(const json& p) {
    if (!p.is_object() || p.size()!=3 || !valid_host(text(p,"host")) ||
        (text(p,"auth")!="bearer" && text(p,"auth")!="x-api-key") ||
        !p.contains("rules") || !p["rules"].is_array() ||
        p["rules"].empty() || p["rules"].size()>32) return false;
    for (const auto& r:p["rules"]) {
        auto path=text(r,"path");
        if (path.ends_with("/*")) path.pop_back();
        if (!path_ok(path) || !r.is_object() || r.size()!=2 ||
            !r.contains("methods") || !r["methods"].is_array() ||
            r["methods"].empty() || r["methods"].size()>5) return false;
        for (const auto& m:r["methods"])
            if (!m.is_string() || !is_method(m.get_ref<const std::string&>())) return false;
    }
    return true;
}

bool permitted(const json& p,const std::string& method,const std::string& path) {
    if (!valid_policy(p)) return false;
    auto q=path.find('?');
    auto base=path.substr(0,q);
    if (!path_ok(base) || (q!=path.npos && !safe_query(path.substr(q+1)))) return false;
    for (const auto& rule:p["rules"]) {
        auto pattern=text(rule,"path");
        if (pattern!=base && !(pattern.ends_with("/*") &&
            base.starts_with(pattern.substr(0,pattern.size()-1)))) continue;
        for (const auto& allowed:rule["methods"]) if (allowed==method) return true;
    }
    return false;
}

// Pin a public IPv4 address once. Never let the HTTP stack re-resolve it.
bool public_ipv4(uint32_t ip) {
    auto a=ip>>24, b=(ip>>16)&255, c=(ip>>8)&255;
    return !(a==0 || a==10 || a==127 || a>=224 || (a==100 && b>=64 && b<=127) ||
        (a==169 && b==254) || (a==172 && b>=16 && b<=31) ||
        (a==192 && (b==168 || (b==0 && (c==0 || c==2)) || (b==88 && c==99))) ||
        (a==198 && (b==18 || b==19 || (b==51 && c==100))) ||
        (a==203 && b==0 && c==113));
}

Response https(const Request& r) {
    addrinfo hints{}, *res=nullptr;
    hints.ai_family=AF_INET;
    hints.ai_socktype=SOCK_STREAM;
    if (getaddrinfo(r.host.c_str(),nullptr,&hints,&res)!=0 || !res) return {};
    std::unique_ptr<addrinfo,decltype(&freeaddrinfo)> guard(res,freeaddrinfo);
    char ip[INET_ADDRSTRLEN]{};
    for (auto* a=res;a;a=a->ai_next) {
        auto addr=reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr;
        if (!public_ipv4(ntohl(addr.s_addr))) return {};
        if (a==res && !inet_ntop(AF_INET,&addr,ip,sizeof(ip))) return {};
    }
    OmniNet::HTTP::ClientConfig cfg;
    cfg.follow_redirects=false;
    cfg.verify_tls=true;
    cfg.request_timeout=18s;
    cfg.maxBufferSize=kMaxFile+65536;
    OmniNet::HTTP::ClientRequest req;
    req.method(r.method).url("https://"+r.host+r.path).header(r.header,r.credential);
    if (!r.content_type.empty()) req.header("Content-Type",r.content_type);
    if (!r.body.empty()) req.body(r.body);
    struct Reset { ~Reset() { hive_vault_address=nullptr; } } reset;
    hive_vault_address=ip;
    auto resp=OmniNet::HTTP::Client::get_instance().send_blocking(req,cfg);
    if (!resp) return {};
    const auto length=resp->header("Content-Length");
    if (!length.empty() && length!=std::to_string(resp->body().size())) return {};
    return {resp->statusCode(),resp->bodyAsString()};
}

json perform(SecretStore& store, const std::string& agent, const json& args, std::string& file,
             const std::function<bool()>& live, const Transport& send) {
    auto name=text(args,"secret"), method=text(args,"method"), path=text(args,"path");
    auto upload=std::exchange(file,{});
    auto policy=SecretStore::valid_name(name)?store.policy_for(name,agent):std::nullopt;
    auto result=[&](const char* status,int code=0) {
        store.record_request(agent,policy?name:"",is_method(method)?method:"",status,code);
        return json{{"status",status},{"http_status",code}};
    };
    if (!policy || !live() || !permitted(*policy,method,path)) return result("denied");
    for (const auto& [k,_]:args.items())
        if (k!="secret" && k!="method" && k!="path" && k!="body" && k!="filename" &&
            k!="download" && k!="field" && k!="mime" && k!="rows" && k!="fields" && k!="limit") return result("invalid_argument");
    Request r{};
    r.host=text(*policy,"host");
    r.path=path;
    r.method=method;
    const bool write=method=="POST" || method=="PUT" || method=="PATCH";
    const bool download=args.value("download",false);
    const bool project=args.contains("rows") || args.contains("fields") || args.contains("limit");
    if (project && (method!="GET" || download || !args.contains("fields") ||
        !args["fields"].is_array() || args["fields"].empty() || args["fields"].size()>32 ||
        args.value("limit",20)<1 || args.value("limit",20)>500))
        return result("invalid_selection");
    if (download && method!="GET") return result("invalid_download");
    if (args.contains("filename")) {
        auto filename=text(args,"filename"), field=args.value("field","file");
        auto mime=args.value("mime","application/octet-stream");
        if (!write || upload.empty() || upload.size()>kMaxFile || args.contains("body") ||
            !valid_filename(filename) || !SecretStore::valid_name(field) || mime.size()>96 ||
            !mime.contains('/') || mime.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.+-/")!=mime.npos)
            return result("invalid_upload");
        auto boundary="hive-"+db::uuid_v4();
        r.content_type="multipart/form-data; boundary="+boundary;
        r.body="--"+boundary+"\r\nContent-Disposition: form-data; name=\""+field+
               "\"; filename=\""+filename+"\"\r\nContent-Type: "+mime+"\r\n\r\n"+
               upload+"\r\n--"+boundary+"--\r\n";
    } else if (args.contains("body")) {
        if (!write) return result("invalid_body");
        r.body=args["body"].dump();
        if (r.body.size()>512*1024) return result("too_large");
        r.content_type="application/json";
    }
    auto key=store.get(name);
    if (!key || key->empty() || std::ranges::any_of(*key,[](unsigned char c){return c<33||c>126;}))
        return result("credential_unavailable");
    r.header=(*policy)["auth"]=="bearer"?"Authorization":"X-API-Key";
    r.credential=(r.header=="Authorization"?"Bearer ":"")+*key;
    if (!live() || store.policy_for(name,agent)!=policy) return result("denied");
    Response reply{};
    try { reply=send(r); } catch (...) { return result("outcome_unknown"); }
    const int code=reply.status;
    if (!code) return result("outcome_unknown");
    if (code<200 || code>=300) return result(code>=300 && code<400?"redirect_blocked":"http_error",code);
    if (!live() || store.policy_for(name,agent)!=policy) return result("access_changed",code);
    if (reply.body.size()>kMaxFile) return result("too_large",code);
    if (reply.body.contains(*key)) return result("response_blocked",code);
    json data;
    if (!reply.body.empty()) {
        data=json::parse(reply.body,nullptr,false);
        if (!data.is_discarded() && data.dump().contains(*key)) return result("response_blocked",code);
    }
    if (download) {
        file=std::move(reply.body);
        return result("ok",code);
    }
    // Some APIs ignore query limits and return every full article.
    if (project) {
        const std::string rows=text(args,"rows");
        if (!rows.empty() && !data.contains(rows)) return result("missing_array",code);
        const auto& items=rows.empty()?data:data.at(rows);
        if (!items.is_array()) return result("missing_array",code);
        json subset=json::array();
        const size_t limit=args.value("limit",20);
        for (const auto& item:items) {
            if (subset.size()>=limit) break;
            json row=json::object();
            for (const auto& field:args.at("fields")) {
                const auto& key=field.get_ref<const std::string&>();
                if (item.contains(key)) row[key]=item.at(key);
            }
            subset.push_back(std::move(row));
        }
        auto total=items.size();
        if (subset.dump().size()>512*1024) return result("use_download",code);
        auto out=result("ok",code);
        out["available"]=total;
        out["body"]=std::move(subset);
        return out;
    }
    if (reply.body.size()>512*1024) return result("use_download",code);
    if (data.is_discarded() && sanitize_utf8(reply.body)!=reply.body)
        return result("use_download",code);
    auto out=result("ok",code);
    if (data.is_discarded()) out["body"]=reply.body;
    else out["body"]=std::move(data);
    return out;
}
} // namespace hivemind::vault
