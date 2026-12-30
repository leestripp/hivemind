// ============================================================================
// Local CLI process management. See docs/hive-worker.md.
// ============================================================================
#include "Transport.h"
#include "hivemind/CliProfile.h"
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace hive::cli {
std::string field(const Json& j, const char* key) {
    auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}
bool valid_id(const std::string& id) {
    return !id.empty() && id.size() <= 200 &&
           id.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") ==
               id.npos;
}
[[noreturn]] void failure(const std::string& detail) {
    auto s = detail;
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return std::tolower(c); });
    if (s.contains("401") || s.contains("login") || s.contains("auth") || s.contains("sign in"))
        throw Error("auth_required", "Check the agent's CLI login");
    if (s.contains("429") || s.contains("rate limit") || s.contains("quota"))
        throw Error("rate_limit", "CLI rate limit reached");
    if (s.contains("model"))
        throw Error("model_unavailable", "Check the selected CLI model");
    if (s.contains("thread") || s.contains("session"))
        throw Error("session_unavailable", "Saved CLI session unavailable");
    throw Error("cli_error", "CLI reported an error");
}

void send_line(int fd, const Json& frame) {
    auto line = frame.dump() + "\n";
    if (line.size() > kLimit)
        throw Error("protocol_error", "CLI frame too large");
    size_t offset = 0;
    auto end = Clock::now() + 5s;
    while (offset < line.size()) {
        auto n = send(fd, line.data() + offset, line.size() - offset, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) {
            offset += n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && errno == EAGAIN && Clock::now() < end) {
            pollfd p{fd, POLLOUT, 0};
            if (poll(&p, 1, 100) >= 0)
                continue;
        }
        throw Error("connection_lost", "Cannot write to local server");
    }
}
Json read_line(int fd, std::string& buffer, Clock::time_point deadline,
               const std::function<void()>& tick) {
    for (;;) {
        if (tick)
            tick();
        if (Clock::now() > deadline)
            throw Error("timeout", "Local server timed out");
        auto end = buffer.find('\n');
        if (end != buffer.npos) {
            auto frame = Json::parse(buffer.begin(), buffer.begin() + end, nullptr, false);
            buffer.erase(0, end + 1);
            if (!frame.is_object())
                throw Error("protocol_error", "Invalid CLI JSON");
            return frame;
        }
        pollfd p{fd, POLLIN, 0};
        int status = poll(&p, 1, 100);
        if (status == 0 || (status < 0 && errno == EINTR))
            continue;
        char bytes[16384];
        auto n = recv(fd, bytes, sizeof bytes, MSG_DONTWAIT);
        if (n < 0 && (errno == EINTR || errno == EAGAIN))
            continue;
        if (n <= 0)
            throw Error("connection_lost", "Local server disconnected");
        buffer.append(bytes, n);
        if (buffer.size() > kLimit)
            throw Error("protocol_error", "CLI frame too large");
    }
}

void Child::start(const Options& o, std::vector<std::string> args, const std::string& kimi_home) {
    if (!o.executable.is_absolute() || access(o.executable.c_str(), X_OK))
        throw Error("missing_binary", "Install this CLI in the agent runtime");
    if (pid_ > 0)
        throw Error("protocol_error", "CLI already started");
    args.insert(args.begin(), o.executable.string());
    std::vector<char*> argv, env;
    for (auto& arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    // Only the agent profile is inherited. In particular, never copy the
    // supervisor's HIVE_SECRET_*, task configuration or hub credentials.
    std::vector<std::string> vars{"HOME=" + o.home.string(),
                                  "LANG=C.UTF-8",
                                  "PATH=" + (o.home / ".local/bin").string() +
                                      ":/usr/local/bin:/usr/bin:/bin",
                                  "PWD=" + o.workspace.string(),
                                  "CODEX_HOME=" + (o.home / ".codex").string(),
                                  "XDG_DATA_HOME=" + (o.home / ".local/share").string()};
    if (!kimi_home.empty())
        vars.emplace_back("KIMI_CODE_HOME=" + kimi_home);
    for (const char* key : {"DISPLAY", "XAUTHORITY", "USER", "LOGNAME", "TERM",
                            "XDG_RUNTIME_DIR", "WAYLAND_DISPLAY", "PIPEWIRE_RUNTIME_DIR",
                            "PIPEWIRE_REMOTE", "PULSE_SERVER"})
        if (auto v = getenv(key))
            vars.emplace_back(std::string(key) + "=" + v);
    for (auto& v : vars)
        env.push_back(v.data());
    env.push_back(nullptr);
    int pipe[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pipe))
        throw Error("launch_failed", "Cannot create CLI socket");
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attr);
    int error = posix_spawn_file_actions_addchdir_np(&actions, o.workspace.c_str()) ||
                posix_spawn_file_actions_adddup2(&actions, pipe[1], 0) ||
                posix_spawn_file_actions_adddup2(&actions, pipe[1], 1) ||
                posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0) ||
                posix_spawn_file_actions_addclosefrom_np(&actions, 3) ||
                posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP) ||
                posix_spawnattr_setpgroup(&attr, 0) ||
                posix_spawn(&pid_, argv.front(), &actions, &attr, argv.data(), env.data());
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    close(pipe[1]);
    if (error) {
        close(pipe[0]);
        pid_ = -1;
        throw Error("launch_failed", "Cannot start CLI");
    }
    fd_ = pipe[0];
}
void Child::drain() {
    drain_ = std::jthread([this] {
        char bytes[8192];
        while (recv(fd_, bytes, sizeof bytes, 0) > 0) {
        }
    });
}
void Child::stop() noexcept {
    if (fd_ >= 0) {
        ::shutdown(fd_, SHUT_RDWR);
        if (drain_.joinable())
            drain_.join();
        close(fd_);
        fd_ = -1;
    }
    if (pid_ <= 0)
        return;
    // Keep the group leader waitable until cleanup, avoiding PID reuse.
    for (int n = 0; n < 50; ++n) {
        siginfo_t info{};
        if (waitid(P_PID, pid_, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid)
            break;
        if (n == 15)
            kill(-pid_, SIGTERM);
        std::this_thread::sleep_for(20ms);
    }
    kill(-pid_, SIGKILL);
    while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {
    }
    pid_ = -1;
}
Driver::Driver(Options o) : options_(std::move(o)) {
    const auto& p = options_.profile;
    engine_ = p.at("engine");
    model_ = p.at("model");
    effort_ = p.at("effort");
    features_ = hivemind::cli::resolved(p);
    capabilities_ = {{"engine", engine_}, {"features", features_}, {"protocol", 2}, {"steer", true}};
}
void Driver::validate(const std::string& cwd, const std::string& actual, const std::string& requested) {
    std::error_code ec;
    if (!valid_id(actual) || (!requested.empty() && actual != requested) ||
        !fs::equivalent(options_.workspace, cwd, ec))
        throw Error("session_mismatch", "CLI session or workspace mismatch");
    session_ = actual;
}
} // namespace hive::cli
