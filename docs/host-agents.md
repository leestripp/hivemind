# Host Agents (Phase 72)

A **host agent** runs **bare-metal on the worker machine** as a real unix
user (`hivex-<name>`) with **passwordless sudo** — no podman container, no
sandbox. It exists for agents that must administer the
machine itself: installing packages, managing services, touching files
outside any container.

## Runtime comparison

| | Container agent | Host agent |
|---|---|---|
| **Per-agent state** | `home-<id>` dir → bind-mounted `/home/hive` | real unix home `/home/hivex-<name>` (sudo `-H`) |
| **Shared workspace** | worker workspace → bind-mounted `/workspace` | the real worker workspace (`--host-workspace-root`) — cwd for every host agent on the rig |
| **On delete** | container + `home-<id>` + private state permanently removed; shared files kept | unix user + home + private state permanently removed (NO archive); shared files kept |

Back up private state before deletion. Shared projects remain on the worker.

The shared drive includes `second-brain/`, the Markdown knowledge base used by
the `brain` tool when enabled. Provisioning grants all `hivex` users write access
through the shared group and default ACLs. A shared `--host-workspace-root` is
required for cross-agent brain sharing. Provisioning keeps these directories
owned by the worker user (the uid mapped into containers), group `hivex`, and
adds each bare-metal user through group/default ACLs; root ownership here would
break container writes. See [second-brain.md](second-brain.md).

## ⚠ READ THIS BEFORE ENABLING

A host agent can do **anything root can do**. Through error,
hallucination, or prompt injection it can **destroy the machine**. Only
run host agents on machines you don't mind losing. Container agents
remain the default and the recommendation for everything else.

The safety model is explicit runtime provisioning and isolation, not
per-command review:

1. **Worker opt-in** — the worker must be started with
   `--allow-host-agents` (or `HIVE_ALLOW_HOST_AGENTS=1`). Default is OFF;
   a hub frame alone can never conjure one. Opted-in workers advertise
   `host_agents: true` in their hello capabilities.
2. **Rig-level root opt-in** — `sudo hive-worker
   install-host-agent-support --worker-user <account>` on the rig
   installs two root-owned helper scripts (`hivex-provision`,
   `hivex-deprovision`) plus a scoped sudoers grant covering exactly
   those scripts. Nothing reachable via the hub API can mint a sudo
   user on a rig that never ran this — the helpers + grant ARE the
   consent. After it, creating a host agent in a client auto-provisions
   the unix user at spawn; deleting one auto-deprovisions.
3. **Autonomous execution** — host agents run valid tools directly with
   the privileges of their provisioned unix account, including sudo.
   Native commands follow the [CLI approval policy](cli-agents.md#agent-settings).
   Approving a command grants it access to that account’s privileges.
   Review the account and tool grants separately.
4. **Unmissable UI** — host agents are a first-class **Type** choice in
   the clients' agent dialog ("Bare-Metal ⚠", offered only when the
   selected worker advertises the capability).
   Selecting it reveals the red warning block and hides the
   container-only rows
   (memory/CPU caps). Existing host agents show a red **HOST ⚠** badge
   wherever they appear.

## Setup (on the worker rig)

Use the standard `hivemind` service account and configure the worker as
documented in [hive-worker.md](hive-worker.md#standard-service-account):

```ini
# ~/.config/systemd/user/hive-worker.service.d/host-agents.conf
[Service]
Environment=HIVE_ALLOW_HOST_AGENTS=1
Environment=HIVE_HOST_WORKSPACE_ROOT=/home/hivemind/.local/share/hive-worker/workspace
```

```sh
# ONCE per rig, as root — helpers + scoped sudoers grant:
sudo /home/hivemind/hivemind/build/hive-worker/hive-worker \
  install-host-agent-support --worker-user hivemind
```

Select the bare-metal runtime in the roster editor. At spawn the worker
auto-provisions via the `hivex-provision` helper, creating:

| Piece | Where |
|-------|-------|
| unix user | `hivex-<name>` (home `/home/hivex-<name>`, password **locked**) |
| sudoers | `/etc/sudoers.d/hivex-<name>` — `NOPASSWD: ALL` (validated with `visudo -c` before install) |
| worker launch rights | the hive-worker account may `sudo -u hivex-<name>` run exactly: `tee`/`chmod` of `/home/hivex-<name>/.hive-env` and `/usr/local/bin/hive-agent` |
| binary | `/usr/local/bin/hive-agent` (shared by all host agents on the rig; source: `--host-agent-binary` / `HIVE_HOST_AGENT_BINARY`, default auto-resolved next to the worker executable) |

For a [CLI profile](cli-agents.md), install the selected executable where
the supervisor resolves it and provision the account as `hivex-<name>`.
A login owned by the worker user is separate. Verify `cli_status` after
startup. Both native tool calls and HiveMind tools run in a privileged
environment. CLI feature settings cannot limit root privileges.

Manual per-agent provisioning remains for repair/audits:

```sh
sudo hive-worker provision-host-agent rooty
# prints the red warning; type the machine's hostname to proceed
```

Removing one:

```sh
sudo hive-worker deprovision-host-agent rooty
# stops its processes and permanently removes its home, user + sudoers
# (NO archive)
```

**Deleting the agent from the roster cleans everything up.** `DELETE
/api/agents/:id` stops the process, drops the roster row, and the worker
auto-deprovisions: processes killed, home permanently deleted with the
unix user, and sudoers entry removed. **No archive is made.** Media and
model homes can be enormous; delete means delete. The hub logs a
`HOST AGENT deleted …` audit line. A
bare-metal delete is rejected with **409** while its worker is offline,
before any roster/thread/routine changes; bring the worker online and
retry. This prevents the roster from forgetting an account that still
exists on the machine. Persistent `Restart=always` processes are killed
again while `userdel -r` is retried. Account-removal failure returns an
error in the worker journal and never falls back to a plain
`userdel` that would strand the home. Manual `deprovision-host-agent`
uses the same helper for repair.

**Delete Agent permanently deletes ALL agent-private contents.** There
is no archive, trash, or undo: the roster record, running process, Unix
account, home, sudoers entry, brain/history/state under
`.hive-agent/<Name>/`, legacy private state, generated prompt/config
files, and worker-local environment are deleted. Empty transport folders
are removed when possible.

**Only SHARED company files are preserved.** With the worker's
`--host-workspace-root DIR` (env `HIVE_HOST_WORKSPACE_ROOT`) every host
agent on the rig runs with cwd = `DIR` itself — the same shared company
drive the containers see bind-mounted at `/workspace`. Other agents and
people may own or depend on those shared files, so deletion never removes
the workspace itself or shared work products. With the standard service
account, use `/home/hivemind/.local/share/hive-worker/workspace`; a large
filesystem may be mounted there. Without the flag the agent's cwd is its
home dir, which is permanently deleted on delete.

## Runtime mechanics

- The worker launches the agent as
  `sudo -n -H -u hivex-<name> /usr/local/bin/hive-agent
  /home/hivex-<name> --env-file /home/hivex-<name>/.hive-env`.
  No `-D`/`--chdir`: sudo-rs (Ubuntu 25.x default) rejects it even with a
  sudoers `CWD=` tag — hive-agent chdirs into the project root itself,
  matching the container path's `podman -w /workspace` exactly.
- Secrets ride the **0600 env file** (staged via the worker's sudoers
  `tee`/`chmod` grant), never argv — `ps` is world-readable.
- `hive-agent --env-file` applies `KEY=VALUE` lines before config load;
  it also accepts the sandbox/workspace/personality vars the container
  path injects, so the agent binary is identical in both worlds.
- The worker supervises the process directly and skips `ensure_container`.
- `memory`/`cpus` caps are podman-only and do not apply to host agents.

## Runtime descriptor env (2026-10-12)

One hive-agent binary serves both worlds; the worker's env file says
which one it landed in (`runtime_env_lines` in fleet.h renders these):

| var | container | host agent |
|-----|-----------|------------|
| `HIVEMIND_RUNTIME` | `container` | `host` |
| `HIVEMIND_WORKSPACE_ROOT` | `/workspace` | the shared `--host-workspace-root` path |
| Shared skills | `/workspace/.agents/skills/` | `<host-workspace-root>/.agents/skills/` |
| `HIVEMIND_SERVICE_*` | podman `-e` (8000+ → per-agent host block) | env file, **identity mapping** — the agent binds the advertised port directly (`CONTAINER_BASE == PORT_BASE`), same `service_ports.txt` registry so blocks never collide on the rig |

Worker file ops resolve against the **agent's** workspace root
(`Fleet::workspace_root`, "" → shared staging workspace):

- `share_file` reads the SOURCE from the agent's workspace; the staged
  blob still lands in the shared staging `shared/<share_id>/` so every
  later fetch is runtime-agnostic.
- The worker promotes `attachments/<tid>/outgoing/` from the agent's
  workspace into the canonical thread attachment store. Both runtime
  types use the same thread ID and worker-routed downloads.
- `file_fetch`/`file_list` accept an `agent` field (hub sends it);
  agent workspace first, staging fallback.
- Hub-driven `exec` for a host agent runs via the scoped sudo grant
  (`timeout`+`env` wrapped), NEVER `ensure_container`.
- Host spawn fires `<ws>/.hivemind/boot.sh` detached, same contract as
  the container boot hook.

## Host browser and screen

`POST /api/agents/:id/screen/start` routes through the worker. For a host
agent, `screen_ctl_host` runs `/usr/local/bin/hive-screen.sh` as the
dedicated account. The helper uses a per-user display and port slot.
Websockify listens on the host at `6080 + slot`. No Podman mapping exists.
The worker checks listener state and caches the screen password under
its data directory. Protect this directory and keep the listener private.

Verify that the rig has the current host screen scripts, browser driver,
browser and display dependencies. The bare-metal account cannot use the
copies in the container image. Inspect [the worker implementation](../hive-worker/src/runner.cpp)
and [screen script](../hive-server/data/hive-screen.sh) when updating a rig.
See [computer use](computer-use.md) for the shared viewer workflow.

## API

`POST /api/agents` and `PATCH /api/agents/:id` accept:

| Field | Type | Notes |
|-------|------|-------|
| `host_agent` | bool | `true` selects bare-metal; `false` selects a container |
| `host_tcp_ports` | integer array | Container-only; must be empty when `host_agent` is true. Bare-metal agents already share host networking and receive no pasta forwarding. |

Errors: **409** target worker lacks the `host_agents` capability.
Roster JSON exposes `host_agent` on every agent. Legacy `require_approval`
and `host_agent_ack` request fields are ignored, never used to gate work.
