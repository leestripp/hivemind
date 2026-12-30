// =============================================================================
// migration_ops — see migration_ops.h. Implementation notes:
// =============================================================================

#include "migration_ops.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "runner.h"
#include "hivemind/CliProfile.h"

namespace hwmigration {
namespace {

// ─── base64 (standard alphabet, with padding) ───────────────────────────────

constexpr char kB64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string b64_enc_impl(const std::string& in) {
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        const uint32_t b0 = static_cast<unsigned char>(in[i]);
        const uint32_t b1 = i + 1 < in.size()
                                ? static_cast<unsigned char>(in[i + 1]) : 0;
        const uint32_t b2 = i + 2 < in.size()
                                ? static_cast<unsigned char>(in[i + 2]) : 0;
        const uint32_t n = (b0 << 16) | (b1 << 8) | b2;
        out += kB64[(n >> 18) & 63];
        out += kB64[(n >> 12) & 63];
        out += i + 1 < in.size() ? kB64[(n >> 6) & 63] : '=';
        out += i + 2 < in.size() ? kB64[n & 63] : '=';
    }
    return out;
}

int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

std::string b64_dec_impl(const std::string& in) {
    std::string out;
    if (in.size() % 4 != 0)
        throw std::runtime_error("b64: bad length");
    out.reserve((in.size() / 4) * 3);
    for (size_t i = 0; i < in.size(); i += 4) {
        int v[4];
        int pad = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = in[i + k];
            if (c == '=') { v[k] = 0; ++pad; }
            else {
                if (pad) throw std::runtime_error("b64: pad mid-quad");
                v[k] = b64_val(c);
                if (v[k] < 0) throw std::runtime_error("b64: bad char");
            }
        }
        const uint32_t n = (uint32_t(v[0]) << 18) | (uint32_t(v[1]) << 12) |
                           (uint32_t(v[2]) << 6) | uint32_t(v[3]);
        out += char((n >> 16) & 0xff);
        if (pad < 2) out += char((n >> 8) & 0xff);
        if (pad < 1) out += char(n & 0xff);
    }
    return out;
}

// ─── staging helpers ────────────────────────────────────────────────────────

std::mutex g_file_m;  // staging file ops (chunks arrive on the WS thread)

fs::path staging_dir(const Ctx& ctx, const std::string& job) {
    if(job.empty() || job.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=std::string::npos)
        throw std::invalid_argument("invalid migration ID");
    return ctx.staging_root / job;
}

// ─── ops ────────────────────────────────────────────────────────────────────

void do_export(const Ctx& ctx, const json& f) {
    const std::string job = f.value("job_id", "");
    const std::string agent = f.value("agent_id", "");
    const std::string name = f.value("name", "");
    const bool force = f.value("force", false);
    auto err = [&](const std::string& e) {
        ctx.send({{"op", "agent_export_error"},
                  {"job_id", job}, {"error", e}});
    };
    if (job.empty() || agent.empty() || name.empty())
        return err("missing job_id/agent_id/name");

    if (ctx.hooks.is_running && ctx.hooks.is_running(agent)) {
        if (!force)
            return err("agent is running on this worker; re-run with force");
        ctx.hooks.stop_agent(agent);
        for (int i = 0; i < 150 && ctx.hooks.is_running(agent); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (ctx.hooks.is_running(agent))
            return err("agent did not stop within 30s");
    }

    // HOST agents keep state in their own workspace (hivex-owned),
    // container agents in the shared staging workspace.
    fs::path root = ctx.ws;
    if (ctx.hooks.workspace_root_of) {
        const std::string wr = ctx.hooks.workspace_root_of(agent);
        if (!wr.empty()) root = wr;
    }
    if(f.value("source_host",false))root=hwrunner::host_workspace(name);
    if(name=="."||name==".."||name.find('/')!=std::string::npos)return err("invalid name");
    const fs::path home = root / ".hive-agent" / name;
    if (!fs::is_directory(home))
        return err("no state dir for '" + name + "' on this worker");

    const fs::path dir = staging_dir(ctx, job);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path arc = dir / "export.json";
    {
        // Never tar a CLI profile, settings DB or conversation log. Transfer
        // only the explicit notes file in a typed, path-free envelope.
        json payload={{"format","hive-notes-v1"},{"agent",agent}};
        auto notes=home/"memory/memory.json";
        if(fs::is_symlink(root/".hive-agent")||fs::is_symlink(home)||fs::is_symlink(home/"memory")||fs::is_symlink(notes))
            return err("unsafe notes path");
        if(fs::exists(notes)){
            if(!fs::is_regular_file(notes)||fs::file_size(notes)>8*1024*1024)return err("invalid notes file");
            auto data=json::parse(std::ifstream(notes),nullptr,false);
            if(!data.is_object())return err("cannot read agent notes");
            payload["notes"]=data;
        }
        std::ofstream out(arc);
        out<<payload.dump();
        out.close();
        if(!out)return err("cannot stage agent notes");
    }
    ctx.send({{"op", "agent_export_ready"},
              {"job_id", job},
              {"path", arc.string()},
              {"size", fs::file_size(arc, ec)}});
}

void do_data_begin(const Ctx& ctx, const json& f) {
    const std::string job = f.value("job_id", "");
    const fs::path arc = staging_dir(ctx, job) / "export.json";
    std::error_code ec;
    if (!fs::exists(arc, ec)) {
        // Sweep re-drive without a fresh export: ask the hub to re-export.
        ctx.send({{"op", "agent_export_error"}, {"job_id", job},
                  {"error", "export archive missing; re-drive export"}});
        return;
    }
    std::ifstream in(arc, std::ios::binary);
    if (!in) {
        ctx.send({{"op", "agent_export_error"}, {"job_id", job},
                  {"error", "cannot read export archive"}});
        return;
    }
    // OmniNet frames cap at 64KB (maxFrameSize) — 32KiB binary
    // b64-encodes to ~43.7KB, envelope included, safely under.
    constexpr std::streamsize kChunk = 32 * 1024;
    std::vector<char> buf(size_t{192} * 1024);
    uint64_t seq = 0;
    while (in) {
        in.read(buf.data(), kChunk);
        const auto n = in.gcount();
        const bool last = n < kChunk;  // short read = EOF
        std::string chunk(buf.data(), size_t(n));
        ctx.send({{"op", "agent_data_chunk"},
                  {"job_id", job},
                  {"seq", seq},
                  {"data_b64", b64_enc_impl(chunk)},
                  {"last", last}});
        ++seq;
        if (last) break;
    }
}

void do_data_chunk(const Ctx& ctx, const json& f) {
    const std::string job = f.value("job_id", "");
    const uint64_t seq = f.value("seq", uint64_t{0});
    const bool last = f.value("last", false);
    auto fail = [&](const std::string& e) {
        ctx.send({{"op", "agent_data_error"}, {"job_id", job}, {"error", e}});
    };
    std::string bytes;
    try {
        bytes = b64_dec_impl(f.value("data_b64", ""));
    } catch (const std::exception& e) {
        return fail(std::string("bad chunk: ") + e.what());
    }
    std::lock_guard<std::mutex> lk(g_file_m);
    const fs::path dir = staging_dir(ctx, job);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path imp = dir / "import.json";
    std::ofstream out(imp,
                      std::ios::binary | (seq == 0 ? std::ios::trunc
                                                   : std::ios::app));
    if (!out) return fail("cannot write staging file");
    out.write(bytes.data(), std::streamsize(bytes.size()));
    if (last)
        ctx.send({{"op", "agent_data_done"},
                  {"job_id", job}, {"path", imp.string()}});
}

hwfleet::AgentSpec spec_from_import(const json& f) {
    hwfleet::AgentSpec spec;
    spec.id = f.value("agent_id", "");
    spec.name = f.value("name", "");
    spec.cli = hivemind::cli::profile(f.value("cli", json::object()));
    spec.memory = f.value("memory", "");
    spec.cpus = f.value("cpus", 0.0);
    spec.type = f.value("type", "");
    spec.host_agent = f.value("target_type", "") == "host";
    std::string port_error;
    auto ports = hivemind::parse_host_tcp_ports(
        f.value("host_tcp_ports", json::array()), port_error);
    if (!ports) throw std::invalid_argument(port_error);
    spec.host_tcp_ports = std::move(*ports);
    return spec;
}

void do_import(const Ctx& ctx, const json& f) {
    const std::string job = f.value("job_id", "");
    auto fail = [&](const std::string& e) {
        ctx.send({{"op", "agent_import_error"}, {"job_id", job}, {"error", e}});
    };
    const fs::path dir = staging_dir(ctx, job);
    const fs::path imp = dir / "import.json";
    std::error_code ec;
    if (!fs::exists(imp, ec))
        return fail("import archive missing (transfer incomplete?)");

    hwfleet::AgentSpec spec = spec_from_import(f);
    const bool host = spec.host_agent;
    fs::path root = ctx.ws;
    if(host && !hwrunner::g_allow_host_agents)return fail("host agents disabled");
    {
        if(host && !hwrunner::host_agent_provisioned(spec.name))return fail("provision target host account first");
        if(host)root=hwrunner::host_workspace(spec.name);
        if(spec.name.empty()||spec.name=="."||spec.name==".."||spec.name.find('/')!=std::string::npos)
            return fail("invalid agent name");
        auto payload=json::parse(std::ifstream(imp),nullptr,false);
        if(!payload.is_object() || payload.value("format","")!="hive-notes-v1" ||
           payload.value("agent","")!=spec.id)return fail("invalid portable notes");
        if(payload.contains("notes")){
            const auto home=root/".hive-agent"/spec.name;
            const auto notes=home/"memory/memory.json";
            if(!payload["notes"].is_object() || fs::is_symlink(root/".hive-agent")||
                fs::is_symlink(home)||fs::is_symlink(home/"memory")||fs::is_symlink(notes))return fail("unsafe notes path");
            fs::create_directories(notes.parent_path());
            if(fs::exists(notes)){
                if(json::parse(std::ifstream(notes),nullptr,false)!=payload["notes"])
                    return fail("destination has different notes; source retained");
            }else{
                std::ofstream out(notes,std::ios::noreplace);
                out<<payload["notes"].dump();
                out.close();
                if(!out)return fail("unable to restore notes");
            }
        }
        // Start only with the full hub spec after placement. Target readiness
        // gates source cleanup, with the private profile left on its rig.
        fs::remove_all(dir,ec);
        ctx.send({{"op","agent_import_done"},{"job_id",job}});
        return;
    }
}

void do_cleanup(const Ctx& ctx, const json& f) {
    const std::string job = f.value("job_id", "");
    std::error_code ec;
        fs::remove_all(staging_dir(ctx,job),ec);
        ctx.send({{"op","agent_cleanup_done"},{"job_id",job}});
}

void do_abort(const Ctx& ctx, const json& f) {
    std::error_code ec;
    fs::remove_all(staging_dir(ctx, f.value("job_id", "")), ec);
}

void do_teardown(const Ctx& ctx, const json& f) {
    const std::string agent = f.value("agent_id", "");
    if (ctx.hooks.is_running && ctx.hooks.is_running(agent)) {
        try { if (ctx.hooks.stop_agent) ctx.hooks.stop_agent(agent); }
        catch (const std::exception&) {}
        for (int i = 0; i < 150 && ctx.hooks.is_running(agent); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return do_abort(ctx,f);
}

}  // namespace

void run_op(const json& frame, const Ctx& ctx) {
    const std::string op = frame.value("op", "");
    std::cerr << "worker: [migration] <- op=" << op
              << " job=" << frame.value("job_id", "") << "\n";
    try {
        if (op == "agent_export") return do_export(ctx, frame);
        if (op == "agent_data_begin") return do_data_begin(ctx, frame);
        if (op == "agent_data_chunk") return do_data_chunk(ctx, frame);
        if (op == "agent_import") return do_import(ctx, frame);
        if (op == "agent_cleanup") return do_cleanup(ctx, frame);
        if (op == "agent_migrate_abort") return do_abort(ctx, frame);
        if (op == "agent_migrate_teardown") return do_teardown(ctx, frame);
        std::cerr << "migration_ops: unknown op '" << op << "'\n";
    } catch (const std::exception& e) {
        const std::string job = frame.value("job_id", "");
        std::cerr << "migration_ops: " << op << " (" << job
                  << ") threw: " << e.what() << "\n";
        if (op == "agent_export" || op == "agent_data_begin")
            ctx.send({{"op", "agent_export_error"},
                      {"job_id", job}, {"error", e.what()}});
        else if (op == "agent_data_chunk")
            ctx.send({{"op", "agent_data_error"},
                      {"job_id", job}, {"error", e.what()}});
        else if (op == "agent_import")
            ctx.send({{"op", "agent_import_error"},
                      {"job_id", job}, {"error", e.what()}});
        // cleanup/abort: no ack defined — the hub deadline handles it.
    }
}

std::string b64_encode(const std::string& in) { return b64_enc_impl(in); }
std::string b64_decode(const std::string& in) { return b64_dec_impl(in); }

}  // namespace hwmigration
