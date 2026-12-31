# hive-worker — fleet manager + comms router

See [CLI agent runtime](cli-agents.md) for the v2 protocol, roster editor,
image preparation and session recovery.

A hive-worker runs on any Linux machine (including the hive-server host
itself, for always-online agents) and owns everything compute: podman
containers, the agents inside them, and the files they produce.

## Host agents (Phase 72)

With `--allow-host-agents` or `HIVE_ALLOW_HOST_AGENTS=1` the worker also
accepts bare-metal supervisors running as `hivex-<name>` with passwordless
sudo. **These accounts have full host privileges.** Read [host agents](host-agents.md)
before installing support locally. The scoped `hivex-provision` helper
can create accounts at spawn. Install and sign in the selected CLI as the
runtime user. The hub checks `host_agents`. Native commands follow the selected CLI approval policy.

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

For a headless rig use a dedicated, unprivileged **`hivemind`** account.
[Lee's AerynOS workstation](aerynos-deployment.md) uses the desktop user's
native worker service for rootless Podman, Wayland and PipeWire access.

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

Build the [agent image](cli-agents.md#operator-setup) under this account.
Replace `wss://hub.example.com` with the hub origin. Set `@WORKER_NAME@`
in the unit and store the enrollment key alone in
`~/.config/hivemind/worker.key` with mode 0600. Mint the key on
the hub with `hive-server enroll-worker <name>`, then, still as
`hivemind`, run:

```sh
systemctl --user daemon-reload
systemctl --user enable --now hive-worker
systemctl --user is-enabled hive-worker
systemctl --user is-active hive-worker
```

The standard on-disk workspace for this setup is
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

### Keeping the agent network alive

Both worker user units set `HIVE_PODMAN_SYSTEMD_SCOPE=1`. This runs
`podman start` and `podman restart` under `systemd-run --user --scope`.
Podman's network helper (pasta, sometimes named `passt.avx2`) and
container monitor (conmon) then live in the transient scope for as long
as the container needs them. Ordinary exec processes stay with the worker.
An error creating the scope fails the operation. Interactive workers
without the setting still invoke Podman directly.

`KillMode=mixed` sends the initial termination signal to the main worker
and kills remaining service processes when it exits. During a planned stop,
the worker refuses new spawns and drains the agent execs before exiting.
This lets Podman collect each exec's exit status and removes the private
runtime environment files. The systemd stop timeout still bounds shutdown.
If upgrading from a worker without this handling, stop the idle agent
through the hub first and wait for `podman inspect -f '{{len .ExecIDs}}'`
to show zero before restarting the service. A stale exec monitor can cost
five seconds per session on the next container stop. Previously, the
container could outlive its network helper. Podman reported it running
but only `lo` remained. DNS and outbound requests then failed together.

For an upgrade, drain the agent, install both the binary and the unit
and reload the user manager. If a container's helpers belong to the old
service, stop that container once while the worker is stopped. Verify
its state with `podman inspect` even if Podman reports a lost monitor.
Have the upgraded worker start it. Do not delete the home or workspace.
Check container DNS and HTTPS again after restarting only the worker.

Run the optional regression on a rootless host with the base image already
present. It creates a disposable agent and checks connectivity and port
grants after each temporary worker service exits.

```sh
python3 hive-worker/tests/test_host_ports_live.py \
  build-deploy/hive-worker/tests/test_host_ports_live --systemd
```

For the deployed workstation see [AerynOS desktop access](aerynos-deployment.md#desktop-access-and-cli-sign-in).
Only the locally pinned `HIVE_DESKTOP_AGENT` gets the private read-only
socket directory. This opt-in applies to normal and screen container creation.

## Connection

Enroll on the hub under its service identity with
`hive-server enroll-worker <name>`. Keep the one-time `hmwk_` key private.
The worker opens one outbound WebSocket and appends `/api/workers/channel`
to the supplied origin. Do not add the path or a trailing slash.

```sh
hive-worker --server wss://hub.example.com --key-file ~/.config/hivemind/worker.key --name rig
```

On the same machine use `ws://127.0.0.1:8423`. No inbound listener on the
worker is needed for the channel. Shared LAN services are a separate opt-in.

The first frame is `hello` with `worker`, `key`, `caps`, `proto: 2` and
`versions: [2]`. The hub validates enrollment and returns `welcome.proto`
or an error. Version 2 checks `caps.cli_engines`. The supervisor confirms
the selected CLI, profile and capabilities.

Reconnect uses backoff. The fleet survives socket loss. The hub resends
missing starter skills, reconciles desired agents and resumes outstanding CLI
tasks by ID. Roster replay cannot recover a lost home, account or workspace.

## Channel protocol (WS, JSON text frames)

Stop keeps every joined delivery dispatched at stage `cancelling` until
the worker returns a result or recovery retires the task. On reconnect
the hub restores the stage and requests `task_resume` with `cancel=true`.
Matching snapshots renew the cancellation grace period while a tool
finishes. New Sends wait for the agent slot. Never replay a prompt to
resolve an uncertain write.

Hub -> worker:

| op | payload | purpose |
|----|---------|---------|
| `welcome` / `error` | | handshake reply |
| `heartbeat_ack` | | application-level liveness reply to each worker heartbeat |
| `task` | id, agent_id, thread_id, text, roster, cli | claimed CLI turn with optional handoff |
| `approval_reply` | agent_id, thread_id, task, id, approved | one native action decision |
| `steer` | id, task, agent_id, thread_id, text | correlated request for a running CLI task |
| `task_resume` | task, agent_id, thread_id, optional cancel | obtain latest state or pending result |
| `result_ack` | task identity | retire cached result after persistence |
| `cancel` | agent_id, task when supplied | abort the in-flight turn |
| `agent_spawn` | agent_id, name, cli, system_prompt, mcp_servers, secret_env | create/ensure container + exec hive-agent. Re-spawn of a running agent compares the whole spec: identical = no-op, changed (new secret grants, model, prompt...) = graceful restart with the fresh spec (Phase 65) |
| `agent_stop` / `agent_remove` | agent_id | stop exec / reap container + home |
| `exec` | id, agent, argv, env, timeout_s | one-shot command in the agent's container (exec_chunk/exec_done back) |
| `video_range` | `id, path, offset, length, version` | read one video block on a worker advertising `caps.video_range` |
| `file_fetch` / `file_push` / `file_list` | | move bytes hub<->worker workspace, list dirs |
| `share_local_copy` / `share_delete` | id, src, dst / path | same-rig share fetch (copy staged blob to `incoming/`, ack via `share_copy_ack`) and revoke cleanup of `shared/<id>/` (2026-10-11 share_file) |
| `skill_begin` / `skill_file` / `skill_end` / `skill_remove` | | stream curated starters to the worker |
| `screen_ctl` | | start/stop the agent's screen share |
| `stream_open` / `stream_data` / `stream_close` | | bidirectional byte streams (VNC tunnel) |

Worker -> hub:

| op | purpose |
|----|---------|
| `hello`, `heartbeat` | handshake; liveness + per-agent state; heartbeat also carries `host` facts and `now` host telemetry (CPU, memory, disk, worker RSS, container count) every 15 s |
| `agent_status` | ready / error / down per agent |
| `spawn_req` | ask the hub to re-push `agent_spawn` (sent after a crash-respawn, which reuses the worker's cached spec — keeps secret grants/model/prompt fresh across restarts) |
| `task_ack` | CLI stages `received` and `started` |
| `task_delta` / `task_snapshot` | public text with `seq` for CLI tasks, snapshot replaces partial text |
| `task_progress` / `task_attachment` | live work diagnostics and files promoted before completion |
| `steer_result` | request ID, task and native acceptance |
| `msg_send_req` / `msg_status_req` / `msg_mark_req` | addressed communication and receipts with corresponding `*_resp` frames |
| `task_result` | final reply body (or error) + any attachment records for a task |
| `agent_msg` | agent->agent message (fan-in at the hub) |
| `background_state` / `background_done` | managed background active count (durable idle gating); natural exit also wakes the originating thread |
| `trigger_req` / `trigger_resp` | durable one-shot event-trigger tool bridge (`create_trigger`/`list_triggers`/`delete_trigger`); the hub owns validation and `triggers.db` |
| `agent_log` | anything else the agent emits |
| `exec_chunk` / `exec_done` | exec output / completion |
| `video_result` | matching `id`, `status`, and on success `size, version, data` (base64) |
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

- The base `localhost/hive-agent:latest` contains the supervisor, staged
  CLIs, built-in skills and desktop stack. Both `:gpu` (ROCm and Blender)
  and `:browser` (compatibility tag for screen pins) derive directly from
  the base. Build from the repository root with the worker's UID. Refresh
  derived images when changing the base. See [containers](containers.md).
- Image drift: when an agent's container is STOPPED and its image id no
  longer matches the target tag (images rebuilt after a dep bump), the
  worker recreates it instead of resurrecting the stale one. Running
  containers are never bounced — they adopt the new image at their next
  natural restart.
- Mount `workspace/` as `/workspace` and `home-<agent-id>/` as `/home/hive`
  from the worker data directory. Shared skills live under `.agents/skills/`.
  Keep native account state in the agent home. Icarus also uses a workspace
  branch. Back up both mounts.
- `--userns=keep-id` so container writes land as the worker user.
- Rootless containers use [pasta networking](containers.md#images-and-networking). Spawn's numeric `host_tcp_ports` array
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

## Task routing

The worker starts `hive-agent` with the agent workspace as cwd. Stdin
carries one JSON object per line. Reserve stdout for NDJSON events. The
supervisor's child transports are separate from this stream.

| Supervisor input | Effect |
|---|---|
| `task` | Run the claimed `id` on `thread_id` with text, roster, `cli` profile and optional handoff |
| `approval_reply` | Resolve the matching live CLI approval |
| `steer` | Validate request, current task and thread, then ask the native session to accept guidance |
| `cancel` | Interrupt the active turn |
| `shutdown` | Close native resources and stop |
| Tool responses | Complete pending message, trigger, routine, vault and share requests |

| Supervisor event | Channel operation |
|---|---|
| `ready` / `error` / `status` | `agent_status` with capabilities or safe startup error |
| `ack` | `task_ack` |
| `delta` / `progress` | `task_delta` / `task_progress` |
| `attachment` | `task_attachment` after promoting staged files |
| `steer_result` | `steer_result` |
| `message` | `task_result` with final body, error and remaining attachments |
| `background_state` / `background_done` | Managed job counts and completion nudge in the source thread |

### Recovery and retries

The hub assigns a stable `cli-<UUID>` to all joined rows before dispatch.
`TaskJournal` writes a private receipt under `~/.local/state/hive-worker/replies/`
before the worker forwards new work. It keeps the running snapshot in memory,
retains up to 8,192 bytes of public partial text, numbers deltas and caches
completed results on disk until acknowledged.
The hub requests `task_resume` on reconnect or a sequence gap. A snapshot
restores public partial text and stage. A cached result closes the original
rows using a stable reply ID. Acknowledgement removes the cached body.
Startup prunes receipts older than seven days.

A dead supervisor or worker can leave the side effects uncertain. If the
receipt cannot establish an outcome, inspect `error_code` and workspace
state before manually retrying. Never resend the prompt as recovery.
A rejected or unconfirmed steer must also stay out of the normal queue.
See [steering](api.md#steering) and [delivery semantics](design.md).

## Credentials and tool bridge

The worker forwards `usage` and `approval` events as `task_usage` and
`task_approval` for the owning turn. They do not advance the text sequence.
An empty approval detail clears the pending action.

Provision the CLI account in the container or host account. Keep
authenticated TLS off-host. Redact credentials and
never dump task frames, spawn environments or session data.

The static external-content and secrets policy is mandatory. Hub vault
grants are separate from model authentication. CLI child processes do
not inherit `HIVE_SECRET_*` grants. The browser helper receives only
the requested field. See [CLI tools](cli-agents.md#messages-tools-and-credentials).

### Vault requests on protocol 2

The supervisor receives granted API names in `HIVEMIND_VAULT_NAMES`.
API key values remain on the hub. Existing login and note integrations
still use private supervisor variables. The worker relays `secret_req`
with request ID, task, thread and action. The hub checks worker ownership,
agent, live turn, profile, grant and policy. Only the hub sets the
destination and authentication header. Responses use `secret_resp`
with the matching ID. Raw secret read, create and delete are unavailable.

For files, send ordered base64 `upload` chunks before `request` or fetch
`download` chunks afterwards. Offsets count decoded bytes. A transfer
is scoped to one task, with 192 KiB chunks and a 20 MiB ceiling. The
hub discards stale transfers after 90 seconds of inactivity on the next
request. Six network jobs and eight buffered transfers can run at once.
Do not replay requests on reconnect.

## MCP

The native CLI launches `hive-agent --desktop-mcp` as a local stdio relay.
A private Unix socket connects it to the supervisor. Tool discovery can
run while idle. Calls require an active turn. The supervisor registers
roster MCP specs from `agent_spawn.mcp_servers` and agent-managed servers
inside the runtime. Keep local registrations separate from hub-owned rows.
See [MCP self-service](containers.md#mcp-self-service-phase-71).

### Blender MCP (:gpu image, verified 2026-09-07)

Official `projects.blender.org/lab/blender_mcp` (both halves from one
snapshot). Chain: hive-agent spawns the `blender-mcp` stdio bridge → bridge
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
- Tools are namespaced `mcp__blender__*` in hive-agent and do NOT appear in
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
  `/workspace/attachments/<thread_id>/outgoing/`; on attachment events and at turn end the worker
  moves those into the canonical `attachments/<thread_id>/` dir and
  reports records via `task_attachment` or `task_result`. The hub injects the worker name
  into each record. Whole-file downloads use `GET /api/files/download`.
- Native video players use [bounded reads](api.md#video-playback).
  The worker opens canonical attachment files without following symlinks,
  checks the revision before and after reading, and returns at most
  512 KiB per request before base64 encoding. Only the connection that
  received the request can satisfy it. The hub allows 12 outstanding
  reads in total and waits at most 12 seconds per read.

## Skills

The hub streams curated starters (`skill_begin` / `skill_file` / `skill_end` /
`skill_remove`; the worker answers `skill_ack`). The worker installs only
missing copies under `/workspace/.agents/skills/`, shared and writable by every
agent on that worker. Existing copies are never overwritten on reconnect, so
agent corrections survive. The former read-only `/skills` mount is retired;
agents' private and self-created workspace skills are not inventoried by the hub.
