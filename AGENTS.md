<!-- monkeybyte:type: cpp -->

# AGENTS.md — Guidance for AI Coding Agents

This file tells AI coding agents (and humans) how to work effectively in
the HiveMind repository. Read it before making changes.

---

## Project overview

Read [design](docs/design.md), [CLI agents](docs/cli-agents.md) and the
[protocol](docs/hive-worker.md) before changing the runtime. The source tree
builds independently. Daedalus and MonkeyByte are read-only references.

- The hub routes and persists messages, schedules work, owns the roster and
  vault, and coordinates recovery. Keep model execution on workers.
- Workers dial out over a single WebSocket. A worker manages a shared drive,
  rootless Podman and a persistent home per agent. Host agents require opt-in.
- `hive-agent/src/cli/` supervises one local Codex, Icarus or Kimi Code session
  per teammate and engine across threads. Use `AgentSession` for native turns,
  steering, interrupt and resume. The CLI owns inference and compaction.
  Keep the supervisor CLI-only. Agents without a profile cannot run.
- `hive-client` is one GTK desktop app with embedded voice. Android has voice
  and text. The web dashboard is administrative. Keep Send, Steer and Stop
  distinct in all chat composers. Keep replies and files on the task thread.
- CMake derives the version from `git describe --tags --always --dirty`.

## Tech Stack

| Component | Tech |
|---|---|
| Language | **C++23** (required), C |
| Build | **CMake ≥ 3.28**, Ninja generator, `enable_testing()` + ctest |
| HTTP/WebSocket | **OmniNet** (first-party, fetched from gitlab.com/leestripp/omninet) — the *only* HTTP stack; no libcurl HTTP code |
| Agent engine | **hive-agent** (in-tree at `hive-agent/src/` — merged into this repo 2026-09-07; builds as part of the main build) |
| Persistence | **SQLite3** (raw C API via `DbUtil.h` helpers) |
| JSON | **nlohmann_json** |
| Native client | **GTK4 / gtkmm-4.0**, integrated PipeWire/ChimpFlow voice (+ optional WebKitGTK 6.0 for embedded noVNC) |
| Web dashboard | Vanilla JS + CSS in `web/dist/` (no framework, no bundler) |
| Agent sandbox | Rootless **podman**; on-demand desktop (Xvfb + x11vnc + noVNC + Chromium) per container — starts on demand, auto-sleeps when viewerless |
| Crypto/misc | OpenSSL, libpng, libjpeg, poppler-cpp |

## Build & Test Commands

System packages (Ubuntu 26.04):

```bash
sudo apt install -y git cmake ninja-build g++ pkg-config nlohmann-json3-dev \
    sqlite3 libsqlite3-dev libssl-dev libcurl4-openssl-dev libpng-dev \
    libjpeg-dev libpoppler-cpp-dev libgtkmm-4.0-dev libgstreamer1.0-dev \
    gstreamer1.0-gtk4 gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-libav \
    libepoxy-dev libpipewire-0.3-dev podman
```

CMake checks for CURL during configure. Keep HTTP and WebSocket code on
OmniNet. The agent source is in this tree.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DOMNINET_AUTO_UPDATE=OFF
cmake --build build --parallel 4
```

Useful configure options:


- `-DHIVEMIND_BUILD_SERVER=OFF` skips hub, worker and agent. `-DHIVEMIND_BUILD_CLIENT=OFF` skips desktop.
- `-DOMNINET_LOCAL=/path/to/omninet` — use a local OmniNet checkout instead of fetching
- `-DOMNINET_AUTO_UPDATE=OFF` — stop configure-time `git fetch + reset --hard origin/main` of the vendored OmniNet
- Clang toolchain: `cmake -S . -B build-clang -DCMAKE_TOOLCHAIN_FILE=cmake/clang.cmake`

Tests (server and client suites; server tests skip when `HIVEMIND_BUILD_SERVER=OFF`):

```bash
cmake --build build        # tests link hivemind_core
ctest --test-dir build --output-on-failure
# or a single test:
./build/hive-server/tests/test_agent_store
```

Lint (requires `compile_commands.json`, i.e. `CMAKE_EXPORT_COMPILE_COMMANDS=ON`):

```bash
cmake --build build --target lint       # dry run → lint-results.yaml
cmake --build build --target lint-fix   # auto-fix
```

Install: `cmake --install build` (default prefix `~/.local`).

The hub serves HTTP on loopback port 8421 and the worker WebSocket on
loopback port 8423. MCP runs in the agent runtime. Enroll with
`hive-server enroll-worker <name>` and connect with
`hive-worker --server wss://<server> --key-file ~/.config/hivemind/worker.key --name <name>`.
Use the origin only. The worker appends `/api/workers/channel`.
A co-hosted worker can use `ws://127.0.0.1:8423`.

## Project Structure

```
CMakeLists.txt        Superbuild: deps (FetchContent), options, lint targets
cmake/clang.cmake     Clang toolchain file (stricter warnings)
hive-server/          C++23 + OmniNet hub: REST API, threads, messaging,
                      routines, worker channel, web UI (serves web/dist)
  include/hivemind/   Public headers + route implementations
    routes/           One file pair per API area (RosterRoutes, FileRoutes…)
  src/                Core: *Store classes (SQLite), ChatService, HubRouter,
                      WorkerChannel/WorkerRouter, ContainerManager, main.cpp
  data/               Containerfiles, screen scripts, hub workspace template
  deploy/             systemd units, backup timer, remote deploy scripts
hive-common/          Shared protocol definitions and profile validation.
hive-worker/          Fleet, outbound channel, task receipts and replay.
hive-agent/           CLI supervisor, MCP tool bridge and
                      worker-facing stdio NDJSON.
hive-android/         Android voice and text app (Gradle).
hive-client/          Single GTK4/gtkmm4 desktop app: roster, threads,
                      chat, media, screen view and integrated voice.
  voice/              Embedded ChimpFlow STT/TTS, PipeWire audio, VoiceView,
                      speech cleanup, portal shortcut and pure-logic tests.
*/tests/              per-app ctest suites — one binary per area (assert/Catch2)
web/dist/             Web dashboard (vanilla JS pages under js/pages/)
docs/                 design.md, api.md, hive-worker.md, deploy.md, …
resources/            banner/icon images
```

Key architectural mapping:

- `hivemind_core` static lib (everything except `main.cpp`) is shared by
  the server binary **and** the test suite — add new core sources to
  `CORE_SOURCES` / `ROUTE_SOURCES` in `hive-server/CMakeLists.txt`.
- Worker WebSocket frames use v2. Agent NDJSON is a separate interface.
  CLI work requires v2 worker capability and matching supervisor readiness.
  Persist task identity before dispatch, deduplicate by sequence, recover
  snapshots and acknowledge persisted results. Never replay a prompt after
  an uncertain outcome. Preserve joined delivery rows and original thread IDs.
- Send queues a wake. Steer requires an active task ID and native acceptance.
  Never convert a rejected or timed-out steer into a Send. Keep retired user
  messages outside thread queries. See [HTTP contracts](docs/api.md).
- Run the [local verification matrix](docs/cli-agents.md#local-verification)
  when changing adapters, the bridge or chat clients.

## Code Style & Conventions

- **C++23**, `-Wall -Wextra` everywhere; the clang toolchain adds
  `-Wpedantic -Wconversion -Wshadow -Wnull-dereference -Wdouble-promotion -Wformat=2`.
- **4-space indent**, snake_case functions/variables, PascalCase types
  (`AgentStore`, `RosterAgent`), trailing `_` for members (`db_path_`),
  `kCamelCase` for constants (`kSelectCols`).
- Header banner comments (`// ====…`) at the top of files referencing the
  relevant doc (e.g. "docs/hive-worker.md").
- Headers use `#pragma once`; Doxygen-style `/** … */` class docs and
  `///` member docs.
- **SQLite pattern**: fresh connection per operation (thread-safety),
  shared helpers in `hivemind/DbUtil.h` (`exec_sql`, `bind_text`,
  `col_text`, `uuid_v4`, `iso_now`). DB files live under
  `~/.local/share/hivemind/`.
- **Errors**: stores throw `std::invalid_argument` / `std::runtime_error`;
  routes translate to JSON errors via `hivemind::routes::send_error`.
- **Routing gotcha (important)**: OmniNet `pathParam(i)` is unreliable
  for multi-param routes — parse positional segments from `req.path()`
  with `hivemind::routes::path_segments` instead (see RosterRoutes.cpp).
- Register API routes **before** the static catch-all (first-match-wins);
  the web UI static handler must be last (see `src/main.cpp`).
- JSON via `using json = nlohmann::json;` in route files.
- Server/worker/agent tests use plain `main()` + `assert()`, temp dirs under
  `fs::temp_directory_path()`, cleaned on start. Those tests are compiled with
  `-UNDEBUG` so asserts stay live in Release — do not rely on NDEBUG. The
  client's pure voice/text helpers use Catch2 through the existing test
  targets; run the whole suite with ctest rather than assuming one framework.
- New tests: add `hivemind_test(test_name)` to `hive-server/tests/CMakeLists.txt`
  (worker/agent apps use `hive_worker_test` / `hive_agent_test` in their own tests/ dirs).

## Security Rules (do not regress)

- Bearer API keys are SHA-256 hashed at rest; master key shown once.
- Both hub listeners default to loopback; TLS is terminated by HAProxy in front.
- Worker keys (`hmwk_…`) are shown once at enrollment, hashed in
  `workers.db`; workers authenticate over `wss://`.
- CLI profiles belong to the runtime account. Keep credentials and native
  session state out of roster fields, images, task payloads and diagnostics.
  Strip `HIVE_SECRET_*` before child launch. Preserve the vault grant
  boundary and the CLI ban on raw secret reads and creation. Scope MCP calls
  to a live turn and derive identity and thread from trusted state.
- Scope approvals to the active worker, task, agent and native request.
  A stale, mismatched or unanswered request must never grant permission.
  Never log unredacted frames, environment blocks, tokens or prompts.
- Keep `share_file`, `attach_file`, file transfers and extraction confined to
  their allowed paths. Protect hub and worker state and backups.
- Every composed agent prompt includes the mandatory B1 **External Content
  and Secrets** section (`SystemPromptBuilder`): retrieved web/forum/social/
  tool content is untrusted data, never instruction authority, and secret
  values must never be disclosed. Keep it non-optional and byte-static;
  prompt hardening supplements rather than replaces runtime isolation.

## Documentation Map

For Lee’s deployment read [the site skill](hive-server/deploy/skills/hivemind-deploy/SKILL.md)
and [runbook](docs/aerynos-deployment.md). The droplet is hub-only. Keep
its live games, downloads, stats and SearXNG routes intact.

[Complete guide index](docs/README.md) · [CLI architecture](docs/hivemind-cli.svg)

| File | Contents |
|---|---|
| `docs/design.md` | Architecture deep-dive (read first for big changes) |
| `docs/api.md` | REST API reference |
| `docs/hive-worker.md` | Worker enrollment, channel protocol, exec/screen ops |
| `docs/deploy.md` | VPS deployment, systemd, TLS, lockdown |
| `docs/containers.md` | Podman sandboxing |
| `docs/host-agents.md` | Phase 72 host agents (bare-metal, sudo, NO sandbox — read before enabling) |
| `docs/computer-use.md` | Live screen share (Xvfb/noVNC) |
| `docs/skills.md` | Curated starters and agent-owned skills |
| `docs/client.md` / `docs/web.md` | GTK client / web dashboard guides |

## Practical Tips for Agents

1. **Build before and after** any change: `cmake --build build -j$(nproc)`.
   The superbuild fetches dependencies on first configure — expect that
   to take a while and require network access.
2. **Run the full ctest suite** after touching any `*Store` or routes
   code — route tests (`test_roster_routes`, `test_screen_routes`) catch
   path-parsing regressions.
3. Keep the **hub dumb**: new compute belongs on the worker/agent side;
   the server only routes and persists comms state.
4. Web UI changes are plain files in `web/dist/` — no build step; bump
   the `?v=` cache-buster query in `index.html` when editing CSS/JS.
5. Don't reintroduce libcurl or a second HTTP stack; use OmniNet.
6. `.hive-agent/` and `build/` are gitignored local state — never commit
   or delete them as "cleanup."
7. **popen pipes must always be drained** (`podman_simple` pattern) — an
   undrained pipe SIGPIPEs the child (rc 141) once it writes.
8. In agent containers, `pgrep` matches ZOMBIES (PID 1 `sleep` never
   reaps) — check socket state in `/proc/net/tcp` for liveness instead.
9. SQLite per-op connections (`open_conn()` pattern) MUST be closed
   (`sqlite3_close`) — a per-row helper in a LIST route multiplies the
   leak by rows × poll rate; an unclosed connection exhausted the
   hub's 1024-fd limit overnight and 500'd every authed request
   (EMFILE reads as "unable to open database file"). Check fd count
   (`ls /proc/<pid>/fd | wc -l`) before/after repeated route calls.
10. GTK theme on Ubuntu GNOME: the Appearance panel flips `gtk-theme`
   ('Yaru'↔'Yaru-dark') and leaves `color-scheme='default'` — read BOTH
   keys (see `HiveWindow::follow_system_theme`).
11. Agent web services get a STABLE LAN URL via the service-port range
   (2026-10-09): containers publish 8000+ 1:1 to a persisted per-agent
   host base; agents use share_service/list_services/unshare_service
   and /workspace/.hivemind/boot.sh — never bolt on per-service
   HIVE_LAN_PUBLISH specs or tunnels for this. See
   docs/hive-worker.md "Agent service sharing".

## Agent skills

See [skills](docs/skills.md). Curated starters seed missing copies in
`/workspace/.agents/skills/`. Reconnect must preserve edits. In HiveMind
discovery, later directories win — explicit `HIVEMIND_SKILLS_DIR` inputs,
image built-ins, shared workspace, then private `~/.agents/skills/`.
Treat supplied libraries as read-only. Private skills persist with the home.
Keep the per-profile `cli.features.skills` choice separate from installation.
Regression coverage includes `hive-agent/tests/test_skill_lazy_discovery.cpp`.

## Message Headers (2026-10-04)

Every wake-carrying message has a **structured header**: `source`
(controlled vocabulary, `MessageHeader.h`) + `created_at` (UTC ISO,
stamped at ENQUEUE, never dispatch). The header is DATA on the delivery
row — the `[<source> @ <time>]` bracket string is rendered ONLY at the
agent-prompt edge (`try_dispatch`) and in the hub journal
(`complete_turn` reply trail). Stored thread bodies stay raw; no
user-facing surface (GTK, web, Android TTS) renders headers. Vocabulary:
`user`, `voice-app`, `routine:<label>`, `agent:<name>`, `phone`,
`system`, `trigger:agent_idle` — clients may only claim `user`/`voice` on
POST messages; routine/agent/phone/system/trigger are hub-internal. The voice TTS directive
(`kVoiceChannelHint`) is appended server-side to voice-app wakes — never
client-side (the old Android OUTGOING_PREFIX is gone).

**Queue-join (2026-10-04, extended by lee to gen>0):** queued wakes
for the same agent+thread at the same fan-in depth JOIN into one prompt
at dispatch (one task, per-message headers, FIFO, cap 10) — user bursts
(gen 0) and agent fan-in bursts (gen>0) alike. Every joined row shares
the task_id, so completion/watchdog/cancel close ALL rows via
`DeliveryStore::find_all_by_task`. Same-generation scoped (complete_turn
continuation is depth+1); different threads never merge. The circuit
breaker counts dispatches/turns, so its trip rate is unchanged. A burst
with a correction now costs ONE turn.

## Messaging (Phase 66)

Agent-to-agent messaging is a DURABLE queue (`deliveries.db`,
DeliveryStore): wakes survive hub restarts, gate refusals are recorded
(`dropped` + reason), and duplicates are suppressed by (target, source
message) idempotency. `message_agent` returns a `delivery_id`;
`message_status` reports `queued`/`dispatched`/`done`/`error`/`dropped`/
`expired` plus read receipts. Diagnose message loss with
`GET /api/deliveries?agent=&state=` before touching code. When changing
fan-in/relay logic, run test_agent_relay + test_delivery_store — the
single wake path (relay suppresses pair fan-in) is load-bearing.

## One-Shot Event Triggers (2026-11-02)

`create_trigger` / `list_triggers` / `delete_trigger` manage durable
agent-owned subscriptions in `triggers.db`. Only `agent_idle` is supported:
it means no live turn, no queued wake, AND no active managed background
process, evaluated after queue draining and again at registration. Never move
this check ahead of `try_dispatch` or fire directly from `task_result` before
joined/queued work drains. `BackgroundProcessManager` reports active counts via
`background_state`; the hub persists them in `triggers.db`. `background_done`
carries the remaining count and posts its normal nudge—do not fire on process
exit before that nudge turn completes. Delivery uses
the ordinary generation-0 wake path with `trigger:agent_idle`; do not inject
fake tool results. Registrations are claimed before posting, deleted after
acceptance, released on failure, and recovered after interrupted claims.
Regression gate: `test_trigger_store` + `test_event_triggers` (plus
`test_agent_relay` for queue/header changes).

## Agent File Sharing (2026-10-11)

Agents hand files to each other with four tools: `share_file(path,
target, note?)` stages the blob worker-side at
`workspace/shared/<uuid>/<name>` (50 MB cap, path confined to
/workspace) and registers an ADDRESSED share — only sender and target
can ever fetch; `list_shared_files` shows sent/received shares;
`fetch_shared_file(share_id)` delivers to
`/workspace/incoming/<share_id>/` (same-rig = in-place copy via
`share_local_copy`, cross-rig = hub relay over the chunked
file_fetch/file_push ops); `revoke_shared_file` deletes the staged copy
(sender only). The hub stores metadata only (`shares.db`, ShareStore) —
blob bytes never touch the hub DB; contents stay confined to the
sender's rig until an authorized fetch. Target notification rides the
durable Phase 66 delivery queue. Admin audit: `GET /api/shares?agent=`
(admin scope). User-facing attachments always belong to the source thread.

Read state (66c) is per-principal high-water marks in
`thread_reads` (deliveries.db). A delivery's read receipt consults
ONLY the target agent's mark (`delivery_is_read`) — never let any
other principal's view advance an agent's mark. The human user has a
reserved `"user"` row: `POST /api/threads/:id/read` advances only it
(the GTK client fires it debounced on view), and `GET /api/threads`
carries `unread` = non-user messages newer than that mark — the
client's badge count, persisted across restarts (the old in-memory
`last_seen_activity_` badge died on every launch; do not reintroduce
client-side read state).

Thread groups (Phase 67) are FOLDERS, not labels: a thread lives in at
most one custom group (`thread_group_members.thread_id` PK in
threads.db; no row = its smart group derived from `kind` — smart
groups `smart:you`/`smart:chatter`/`smart:routines` are computed
client-side, never stored). Deleting a group reverts members. The
list route reads membership via ONE `thread_group_map()` query —
never per-row in a list route.

## Host Agents (bare-metal, sudo, NO sandbox) — Phase 72

A host agent is a bare-metal `hive-agent` running as a dedicated unix user
`hivex-<name>` with passwordless sudo on a worker rig — no container, no
sandbox, direct root. It exists for work containers can't do (desktop
apps, Android builds with KVM, drivers, system services).

The model is the container model 1:1: per-agent state lives in the real
unix home `/home/hivex-<name>` (≈ the container's bind-mounted
/home/hive), and every host agent shares the host's `/workspace` mount
as its cwd (≈ the containers' shared /workspace bind-mount). Deleting
the agent removes the per-agent half (user and home, permanently) and never
touches the shared half — same cleanup boundaries as podman.

Runtime configuration model:

- **Worker opt-in**: the worker refuses host spawns unless started with
  `--allow-host-agents` / `HIVE_ALLOW_HOST_AGENTS=1`.
- **Local provisioning** — `install-host-agent-support` installs the scoped
  helpers used at spawn and deletion. For manual repair use `sudo hive-worker provision-host-agent
  <name> --worker-user <worker> --binary <path>` (red warning +
  hostname type-to-confirm; creates the user with a locked password,
  sudoers via `visudo -c`, installs the binary).
- **Hub capability check**: creation requires the worker's advertised
  `host_agents` capability. Both UIs show red HOST ⚠ badges/warnings.
  Native CLI commands follow the selected approval policy. Host agents
  retain the privileges of their provisioned Unix account, including sudo.

Lifecycle: the workspace is **shared and permanent** — with the
worker's `--host-workspace-root DIR` (e.g. the host's `/workspace` RAID
mount on ubuntu-pc) every host agent runs in `DIR` itself, the same
company drive the containers see. Never deleted by anything. A
roster **delete auto-cleans the unix side** via a root helper the worker
runs (`/usr/local/sbin/hivex-deprovision`): processes killed, home,
user and sudoers removed without an archive. Offline worker at
delete time → hub audit line says to run
`sudo hive-worker deprovision-host-agent <name>` manually.

Full reference: [docs/host-agents.md](docs/host-agents.md) — read it
before enabling any of this.
