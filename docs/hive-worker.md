# hive-worker — fleet manager + comms router

A hive-worker runs on any Linux machine (including the hive-server host
itself, for always-online agents) and owns everything compute: podman
containers, the agents inside them, and the files they produce.

## Host agents (Phase 72)

With `--allow-host-agents` (or `HIVE_ALLOW_HOST_AGENTS=1`) the worker
additionally accepts **host agents**: bare-metal `hive-agent` processes
running as a dedicated unix user `hivex-<name>` with passwordless sudo —
NO container, NO sandbox. Machine-destroying power; see
[docs/host-agents.md](host-agents.md) before opting in. Provisioning is
manual and local only: `sudo hive-worker provision-host-agent <name>`
(hostname type-to-confirm; creates user, sudoers entry via `visudo -c`,
installs the binary). The hub checks the worker's advertised
`host_agents` capability. No typed acknowledgment or command approval is
required; host agents execute directly as their provisioned unix user.

Two operational flags round the story out:

- `--host-workspace-root DIR` (env `HIVE_HOST_WORKSPACE_ROOT`) — the
  SHARED workspace every host agent on the rig runs in (cwd = `DIR`
  itself), exactly like the containers' bind-mounted `/workspace`. For
  the standard `hivemind` service account, use
  `/home/hivemind/.local/share/hive-worker/workspace` so host agents and
  containers use the same physical directory. It is the agents'
  permanent company drive. Shared files survive deletion; the deleted
  agent's private `.hive-agent/<Name>/` state does not. Without the flag
  the agent runs in its home dir instead.
- **Delete Agent permanently deletes all agent-private contents.** The
  worker runs `/usr/local/sbin/hivex-deprovision` through a scoped
  NOPASSWD sudoers grant. Processes, the Unix account, home, private
  brain/history/state, generated prompt/config files, and sudoers entry
  are permanently deleted. **No archive or trash copy is made.** Shared
  company files and other agents' state are preserved. If the worker is
  offline, deletion returns 409 before roster/thread changes; bring it
  online and retry.

## Running as a service (systemd user unit)

### Standard service account

Fresh installs use a dedicated, unprivileged **`hivemind`** account on
every worker. Do not run the worker from the operator's desktop account;
that makes paths, permissions, and login-session lifetime machine-
specific.

```sh
# As root/sudo on a new worker:
sudo useradd --create-home --shell /bin/bash hivemind
sudo passwd -l hivemind
sudo loginctl enable-linger hivemind

# As hivemind (for example, sudo -iu hivemind):
git clone <repository-url> ~/hivemind
cmake -S ~/hivemind -B ~/hivemind/build -DCMAKE_BUILD_TYPE=Release
cmake --build ~/hivemind/build --target hive-worker hive-agent -j"$(nproc)"
install -d ~/.config/systemd/user
cp ~/hivemind/hive-server/deploy/hive-worker.service \
   ~/.config/systemd/user/hive-worker.service
```

Fill in `@WORKER_NAME@` / `@WORKER_KEY@` in the unit. Mint the key on
the hub with `hive-server enroll-worker <name>`, then, still as
`hivemind`, run:

```sh
systemctl --user daemon-reload
systemctl --user enable --now hive-worker
systemctl --user is-enabled hive-worker
systemctl --user is-active hive-worker
```

The standard on-disk workspace is therefore always
`/home/hivemind/.local/share/hive-worker/workspace`. Container agents
still see it as `/workspace` inside their containers. Its `second-brain/`
directory is the worker-wide Markdown knowledge store exposed through the
agent `brain` tool; see [second-brain.md](second-brain.md).

For optional **host agents**, use a unit drop-in rather than editing the
standard `ExecStart`:

```ini
# ~/.config/systemd/user/hive-worker.service.d/host-agents.conf
[Service]
Environment=HIVE_ALLOW_HOST_AGENTS=1
Environment=HIVE_HOST_WORKSPACE_ROOT=/home/hivemind/.local/share/hive-worker/workspace
```

Then install the explicitly opt-in root helpers once:

```sh
sudo /home/hivemind/hivemind/build/hive-worker/hive-worker \
  install-host-agent-support --worker-user hivemind
```

### Optional: put the workspace on a larger filesystem

A large disk or RAID may be mounted directly at the standard workspace
path; no custom worker directory or symlink layout is needed. Stop the
worker before moving an existing mount, preserve the filesystem's
contents, and leave the mounted root writable by `hivemind`. For
example, an `/etc/fstab` entry uses the filesystem UUID:

```fstab
UUID=<filesystem-uuid> /home/hivemind/.local/share/hive-worker/workspace btrfs nosuid,nodev,nofail 0 0
```

When the workspace is a separate mount, add this guard so the worker
cannot silently start on the underlying system-disk directory if the
filesystem is unavailable:

```ini
# ~/.config/systemd/user/hive-worker.service.d/workspace-mount.conf
[Unit]
ConditionPathIsMountPoint=/home/hivemind/.local/share/hive-worker/workspace
```

### ubuntu-pc: Btrfs RAID at `/workspace`

On ubuntu-pc the two-device Btrfs RAID is mounted at `/workspace` and the
standard worker workspace path is a symlink to that mount. Host agents use
the RAID directly as their cwd; future container agents reach the same files
through the standard workspace path:

```fstab
UUID=<filesystem-uuid> /workspace btrfs nosuid,nodev,nofail 0 0
```

```sh
ln -s /workspace /home/hivemind/.local/share/hive-worker/workspace
```

```ini
# host-agents.conf
[Service]
Environment=HIVE_HOST_WORKSPACE_ROOT=/workspace

# workspace-mount.conf
[Unit]
ConditionPathIsMountPoint=/workspace
```

Reload both systemd managers after changing `/etc/fstab` or the unit,
mount the filesystem, verify `findmnt -T` reports the intended source,
and only then start the worker.

Skipping the `enable` is the classic way to make every agent on the rig
vanish after a reboot: the hub is enabled but the WORKER is not,
containers stay stopped, and the roster shows everyone offline.
Post-boot health check:
`systemctl --user is-enabled hive-worker && systemctl --user is-active hive-worker`.

The template sets `KillMode=mixed` on purpose: rootless podman's port
forwarder (pasta) and conmon are descendants of whichever process ran
`podman start`, and the default `control-group` kill mode reaps them on
every service restart — published container ports then refuse
connections (the Phase 54 screen-share bug). Do not remove it.


## Connection

One OUTBOUND WebSocket to the hub's dedicated worker port:

```
hive-worker --server wss://<server> --key hmwk_... --name <name>
# dials  wss://<server>/api/workers/channel  (TLS via the HAProxy edge;
# direct ws://<server>:8423 still works on a trusted LAN, and a
# co-hosted worker uses ws://127.0.0.1:8423 — loopback needs no TLS)
```

- Enrollment is CLI-only on the hub host: `hive-server enroll-worker
  <name>` prints the raw `hmwk_` key once (SHA-256 hashed in workers.db).
- No inbound ports, no DNS, no TLS setup on the rig -- it dials out.
- Auth: first frame must be `{"op":"hello","worker","key","caps","proto",
  "models"}`; the hub validates the key and replies `welcome` (or `error`
  + close). Legacy `models`/`default_model` hello fields are accepted
  and ignored: `/api/models` is backed by the hub-owned Phase-43 `llm.db`
  registry, not negotiated per worker.
- Reconnects with backoff (1s, 2s, 5s, ... capped). On every (re)connect
  the hub re-syncs the skills library and replays `agent_spawn` for every
  roster agent placed on this worker -- a rig can be wiped and rebuilt
  from the hub.

## Channel protocol (WS, JSON text frames)

Hub -> worker:

| op | payload | purpose |
|----|---------|---------|
| `welcome` / `error` | | handshake reply |
| `heartbeat_ack` | | application-level liveness reply to each worker heartbeat |
| `task` | id, agent_id, thread_id, text, roster, user_inbox, disabled_skills, llm | run one agent turn (roster/user_inbox feed the agent's list_agents and read_user_inbox tools) |
| `cancel` | agent_id | abort the in-flight turn |
| `agent_spawn` | agent_id, name, model, system_prompt, mcp_servers, secret_env | create/ensure container + exec hive-agent. Re-spawn of a running agent compares the whole spec: identical = no-op, changed (new secret grants, model, prompt...) = graceful restart with the fresh spec (Phase 65) |
| `agent_stop` / `agent_remove` | agent_id | stop exec / reap container + home |
| `exec` | id, agent, argv, env, timeout_s | one-shot command in the agent's container (exec_chunk/exec_done back) |
| `file_fetch` / `file_push` / `file_list` | | move bytes hub<->worker workspace, list dirs |
| `share_local_copy` / `share_delete` | id, src, dst / path | same-rig share fetch (copy staged blob to `incoming/`, ack via `share_copy_ack`) and revoke cleanup of `shared/<id>/` (2026-10-11 share_file) |
| `skill_begin` / `skill_file` / `skill_end` / `skill_remove` | | stream the skills library to the worker |
| `screen_ctl` | | start/stop the agent's screen share |
| `stream_open` / `stream_data` / `stream_close` | | bidirectional byte streams (VNC tunnel) |

Worker -> hub:

| op | purpose |
|----|---------|
| `hello`, `heartbeat` | handshake; liveness + per-agent state; heartbeat also carries `host` facts and `now` host telemetry (CPU, memory, disk, worker RSS, container count) every 15 s |
| `agent_status` | ready / error / down per agent |
| `spawn_req` | ask the hub to re-push `agent_spawn` (sent after a crash-respawn, which reuses the worker's cached spec — keeps secret grants/model/prompt fresh across restarts) |
| `task_delta` | streamed reply text while a turn runs |
| `task_result` | final reply body (or error) + any attachment records for a task |
| `agent_msg` | agent->agent message (fan-in at the hub) |
| `background_state` / `background_done` | managed background active count (durable idle gating); natural exit also wakes the originating thread |
| `trigger_req` / `trigger_resp` | durable one-shot event-trigger tool bridge (`create_trigger`/`list_triggers`/`delete_trigger`); the hub owns validation and `triggers.db` |
| `agent_log` | anything else the agent emits |
| `exec_chunk` / `exec_done` | exec output / completion |
| `file_chunk` / `file_done` / `file_error` / `file_list_result` / `file_push_ack` | file transfer results |
| `share_create_req` / `share_list_req` / `share_fetch_req` / `share_revoke_req` | share_file tool bridge (2026-10-11): the worker stages the blob at `workspace/shared/<uuid>/<name>` (path confinement + 50 MB cap) BEFORE forwarding create; the hub stores metadata only and enforces addressed-share fetch auth |
| `share_copy_ack` | completes a same-worker share fetch (hub relays `share_fetch_resp` to the requester) |
| `screen_result`, `skill_ack`, `stream_*` | screen control, skill sync, VNC streams |

Transport rules that are LOAD-BEARING (both ends):

- `keepAliveTimeout` must be 0 on the channel server (it is applied as
  SO_RCVTIMEO and inherited by upgraded WS sockets -- silence during a
  long `podman create` otherwise reads as peer-closed).
- Never use receiveText() for protocol frames (per-call buffer drops
  coalesced frames); drive the socket with readLoop() + onText.
- The hub never writes to a worker socket while holding the channel
  mutex: WorkerChannel::send() enqueues onto a per-connection outbound
  queue drained by a dedicated writer thread (a blocking sendText to a
  NAT-dead peer otherwise wedges every other worker's connect).
- Every `heartbeat` receives `heartbeat_ack` through that same writer.
  The worker requires a fresh acknowledgement within 60s (four 15s
  heartbeat intervals); otherwise it closes and reconnects. Successful
  local sends alone are not liveness proof: the 2026-10-28 ubuntu-pc
  outage stayed silent for hours while the transport was black-holed.
- Heartbeat telemetry is additive and optional at the protocol boundary:
  older workers omit `host`/`now` without affecting heartbeat acks or agent
  state. The hub validates each sample, keeps a separate 24 h in-memory
  history per worker, and exposes it through `/api/system` and
  `/api/system/history?worker=<name>`.

## Fleet management

The worker owns a container per agent (`hive-<agent-id>`):

- Image chain: `localhost/hive-agent:latest` (base) → `:gpu` (AMD ROCm
  layer) → `:browser` (screen-stack layer: Xvfb/x11vnc/websockify/
  Chromium + `hive-screen.sh`). `:latest` and `:gpu` build from the repo
  ROOT (they COPY `build/hive-agent/hive-agent`); `:browser` builds from
  `hive-server/data` (it COPYs `hive-screen.sh`). Built on the worker
  with `--build-arg HIVE_UID=$(geteuid)` so the container user matches
  the host uid. Non-GPU agents default to `:latest` (the retired `:v2`
  tag is no longer referenced).
- Image drift: when an agent's container is STOPPED and its image id no
  longer matches the target tag (images rebuilt after a dep bump), the
  worker recreates it instead of resurrecting the stale one. Running
  containers are never bounced — they adopt the new image at their next
  natural restart.
- Mounts: shared `/workspace` (all agents on this worker collaborate;
  also each agent's hive-brain PROJECT ROOT -- state lives at
  `/workspace/.hive-agent/<Name>/`), per-agent home volume
  (`~/.local/share/hive-worker/home-<agentid>/`), `/skills` read-only
  (synced library at hive-brain' global skills location).
- `--userns=keep-id` so container writes land as the worker user.
- Rootless networking is a shared pasta netns -- see docs/containers.md
  for the operational gotchas. Spawn's numeric `host_tcp_ports` array
  becomes a worker-owned `--network=pasta:-T,<port>...` mode (or plain
  `pasta` for empty). The worker validates and pins the desired list,
  compares `HostConfig.NetworkMode` with the retained
  `Config.CreateCommand` `-T` options (Podman 5.7 reports only `pasta` in the
  former), and recreates only on policy/image drift. Spec-less exec and screen recreation use the pin.
  Bare-metal agents reject non-empty grants; custom network modes fail
  closed rather than being recreated implicitly.
- Liveness: heartbeat reports per-agent state; desired state is replayed
  by the hub on every reconnect.
- Idle watcher (60s tick, worker-side, channel-independent):
  * **Screen auto-sleep** — counts ESTABLISHED :5900 conns per container
    (parsed from /proc/net/tcp{,6}, zombie-proof since zombies hold no
    sockets) and runs `hive-screen.sh stop` after
    HIVEMIND_SCREEN_IDLE_MIN (default 15) viewerless minutes.
  * **DNS wedge health check** — probes `timeout 8 getent hosts
    github.com` per container; after 3 consecutive failures, restarts
    the container (fresh netns) when the agent is idle (state "ready" /
    not in fleet). Busy agents get a journal warning and are recycled
    once idle — a busy agent may be doing legit offline work.
  * Gotcha behind both: popen pipes must ALWAYS be drained
    (`podman_simple` does) or the child dies with SIGPIPE (rc 141).
- State semantics: fleet state is EVENT-driven (ready/acting/down from
  the exec's NDJSON stream and the process monitor). A remembered state
  can go stale if a transition is missed -- any completed turn resets it
  to ready. Hub-side, an agent whose worker is OFFLINE always reports
  "down" regardless of the remembered state (HubRouter::agent_state,
  2026-08-31: Bob-on-dev-rig showed "ready" on a powered-off rig).

## Task routing (worker <-> hive-agent, NDJSON over exec stdio)

```
hub --task--> worker --stdin--> hive-agent (podman exec -i, CWD=/workspace)
hub <--ops--- worker <--stdout-- hive-agent
```

hive-agent stdin ops: `task` {id,text,thread_id}, `cancel`, `shutdown`
(persists hive-brain history, exits 0).

hive-agent stdout events and the channel op the worker maps them to:

| ev | mapped op |
|----|-----------|
| `ready` | `agent_status` state=ready |
| `delta` {task,text} | `task_delta` |
| `progress` {task,kind,tool,detail} | `task_progress` → live activity timestamps, LLM/tool phase and repeated-tool diagnostics; no tool arguments or output payloads |
| `message` {task,thread_id,body,error} | `task_result` |
| `background_done` {process_id,task,thread_id,command,exit_code,stdout,stderr} | `background_done` → targeted system nudge and normal agent turn in the originating thread |
| `send_agent_message` {target,text} | `agent_msg` |
| `status` {state,error} | `agent_status` |
| anything else | `agent_log` |

Failure semantics (Phase 65b): the worker tracks every `task` frame
DELIVERED to the exec's stdin until its `message` answer arrives. If the
exec exits with tasks still unanswered — crash or graceful stop alike —
the worker synthesises error `message` events for them, so the hub closes
those turns immediately instead of wedging until the watchdog grace
(cancel unconfirmable, thread queue stranded; the 2026-09-25 PA wedge).
Task frames still queued in `pending_` at `stop()` are failed the same
way rather than dying silently with the process object, and frames whose
stdin write fails (EPIPE) are requeued for the respawn flush instead of
being dropped. Net rule: a dispatched task ALWAYS gets exactly one
`task_result` — from the agent, or from the worker standing in for a
dead one.

## LLM configuration (hub-owned, injected per task)

The authoritative provider/model registry is the hub's
`~/.local/share/hivemind/llm.db`. For every dispatch the hub resolves the
agent's model (blank means hub default) and adds an `llm` object to the
`task` frame. It contains provider, host, API key, chat endpoint, plugin,
model/model_id, context and temperature metadata, plus the effective
thinking level. The worker forwards the task to hive-agent over stdio;
hive-agent upserts/applies the configuration before running the turn with
`explicit_model_wins`, so local settings cannot shadow it.

This is a credential-bearing control-plane path. Use authenticated `wss://`
for off-host workers, preserve the worker's `llm.api_key` diagnostic
redaction, and never dump unredacted task frames. The worker does not need
to persist the current registry. Legacy `models.json`/`secrets.json` files
may remain on old rigs as inert historical data; do not print their secret
values or treat them as authoritative.

### Removed legacy registry relay

Older hub/worker pairs exposed worker-local registry management through
`model_ctl`/`model_result` and `/api/workers/:name/models|secrets`. The
current worker has no such handler, and the dead hub waiter/catalog code
has been removed. Legacy hello catalog fields remain harmless ignored
input for older peers. Current model administration uses `/api/providers`,
`/api/models`, and `/api/models/default`; existing on-disk files are not
deleted automatically.

## Agent system-prompt boundaries

The HiveMind host appends a runtime-configuration and autonomy section to
every agent role. Provider/model selection and credentials are hub-owned:
the agent must not try to alter them through hub APIs, local settings or
task data. Ordinary assigned work remains autonomous; agents must not
invent human approval pop-ups or confirmation rituals. The prompt also
prohibits destructive/system-damaging shell commands and bypass attempts.
These are behavioral instructions, not a claim that `BashTool` currently
implements a dangerous-command denylist.

Thread etiquette permits a short specific acknowledgment when useful, but
not closing/housekeeping narration. This matches the library's mandatory
reply-discipline section and avoids courtesy-ack loops.

## MCP

MCP server specs arrive in `agent_spawn` (`mcp_servers`) and are seeded
into the agent's hive-agent.db by hive-agent at startup; hive-agent spawns
them as local child processes inside the container. No tunnels.

### Blender MCP (:gpu image, verified 2026-09-07)

Official `projects.blender.org/lab/blender_mcp` (both halves from one
snapshot). Chain: hive-brain spawns the `blender-mcp` stdio bridge → bridge
connects to the addon's TCP socket on localhost:9876 → requests execute
inside Blender. Gotchas:

- **Pin `mcp[cli]<2`** at image build — upstream declares `mcp>=1.2.0`
  unbounded and mcp 2.x renamed FastMCP → MCPServer, killing the bridge.
- The addon registers the `blender_mcp` CLI command in `register()`, so
  the extension must be **enabled** (persisted userpref) before
  `blender --background --command blender_mcp` works. `blender-mcp-up.sh`
  handles enable-once + launch + port-wait; `hive-agent-init.sh` (the
  :gpu CMD) runs it at container start.
- Background mode is synchronous-only (no deferred responses; that needs
  the UI event loop on the Xvfb desktop).
- Tools are namespaced `mcp__blender__*` in hive-brain and do NOT appear in
  the agent's static prompt tool list — agents must be told the exact
  names in their system prompt (Forge's prompt documents this).
- Executed code: `bpy` is NOT pre-imported; return data via the `result`
  variable (top-level `return` is a SyntaxError inside exec).

## Agent service sharing (LAN)

Every agent container gets a **fixed block of host ports** published 1:1
onto its public-service range (container ports 8000+):

    -p 0.0.0.0:<base>-<base+N-1>:8000-<8000+N-1>

An agent that binds a service (web app, API, demo) to a port in its
container range is immediately reachable on the LAN at
`http://<worker-host>:<base + (port - 8000)>` — a **stable URL** that
survives container recreation, image updates and worker restarts. No
tunnels, no port allocation at use time, no recreate to add a service.

- **Allocation**: the base port is allocated once per agent (lowest free)
  and persisted in `<worker_dir>/service_ports.txt`
  (`~/.local/share/hive-worker/service_ports.txt`).
- **Agent-side discovery**: containers get `HIVEMIND_SERVICE_HOST`,
  `HIVEMIND_SERVICE_PORT_BASE`, `HIVEMIND_SERVICE_PORT_COUNT`,
  `HIVEMIND_SERVICE_CONTAINER_BASE` env at create. The agent's
  `share_service(name, port, health_path?)` tool registers the service in
  `/workspace/.hivemind/services.json` (health-checked) and returns the
  URL; `list_services` / `unshare_service` manage the registry.
- **Boot hook**: after every (re)create the worker runs
  `/workspace/.hivemind/boot.sh` (detached, if present+executable) so
  agent-owned services self-recover; output appends to
  `/workspace/.hivemind/boot.log`.
- **Rolling adoption**: containers created before the feature are
  recreated once automatically (PortBindings probe beside
  `lan_ports_present`).

Knobs (worker process env): `HIVE_SERVICE_POOL_BASE` (default 18400),
`HIVE_SERVICE_PORT_COUNT` (default 10; 0 disables),
`HIVE_SERVICE_HOST` (default: first global non-loopback IPv4).

`HIVE_LAN_PUBLISH` remains the manual escape hatch for one-off ports —
keep its specs OUT of the pool range; the registry only tracks its own
pool. LAN-only by design: workers stay outbound-only; public ingress is
a separate phase-2 decision.

## Files

- `file_fetch` / `file_push` / `file_list` ops move bytes between the hub
  and the worker's workspace on explicit request only (file locality).
- Agent artifacts stay on the worker until someone asks for them.
- **Agent → chat attachments** (Phase 35): the agent's `attach_file`
  tool copies a workspace file into
  `/workspace/attachments/<thread_id>/outgoing/`; at turn end the worker
  moves those into the canonical `attachments/<thread_id>/` dir and
  attaches records to `task_result`. The hub injects the worker name
  into each record; clients download with
  `GET /api/files/download?path=…&worker=<name>`.

## Skills

The hub streams curated starters (`skill_begin` / `skill_file` / `skill_end` /
`skill_remove`; the worker answers `skill_ack`). The worker installs only
missing copies under `/workspace/.agents/skills/`, shared and writable by every
agent on that worker. Existing copies are never overwritten on reconnect, so
agent corrections survive. The former read-only `/skills` mount is retired;
agents' private and self-created workspace skills are not inventoried by the hub.
