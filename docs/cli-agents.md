# CLI teammates

[Architecture diagram](hivemind-cli.svg) · [Implementation plan](../plan.md) · [API](api.md)

The hub owns chat, delivery, permissions and placement. A worker connects
outbound. Its fleet starts one `hive-agent` per teammate. The supervisor
opens a native session in the worker workspace. The CLI owns inference,
tools, compaction and model history. The hub stores the visible transcript.

## Operator setup

1. Start with one disposable teammate on a v2 worker. Back up the hub databases
   and worker state first. The hub HTTP and worker listeners default to
   `127.0.0.1` on ports 8421 and 8423. Keep the worker channel behind TLS
   for remote workers. See [worker setup](hive-worker.md).
2. Install one of the following in the agent runtime. A CLI installed only
   on the worker host is invisible to a container. The supervisor looks in
   `/usr/local/bin`, `/usr/bin` and `$HOME/.local/bin` in that order.

   | Engine | Tested release | Local transport | Session identity |
   |---|---|---|---|
   | `codex` | 0.180.0 | `codex app-server` over stdio | Codex thread ID and configured sandbox |
   | `icarus` | 1.16.11 | `icarus app-server` over stdio, protocol 1 | workspace branch `fork-hive-<agent ID>` |
   | `kimi` | 2.11.1 | `kimi web --json --host 127.0.0.1 --port 0`, KAP v1 | Kimi session ID, local bearer token |

   For an image with all three engines, run the following from the repository
   root after building. The staging script validates versions and copies only
   executables. It accepts explicit paths via `--codex`, `--kimi` and `--icarus`.
   Keep `codex-code-mode-host` next to the matching `codex` executable.
   Codex also ships `rg` for search. The staging script includes both.
   Without its host, Codex can chat but fails to run workspace commands.
   Never put profiles in `hive-server/data/cli-bin/`.

   ```sh
   python3 hive-server/deploy/stage-agent-clis.py
   podman build --build-arg HIVE_UID="$(id -u)" -t localhost/hive-agent:latest \
     -f hive-server/data/Containerfile.hive-agent .
   ```

   `AGENT_BINARY` defaults to `build/hive-agent/hive-agent` relative to the
   build context. One supervisor supports all three engines. A running container keeps its
   previous image until replaced. Drain active work before switching.
3. Select **Engine** in the desktop or web roster editor. Configure the
   account as user `hive` inside the new agent's container, for example with
   `podman exec -it -u hive hive-<agent-id> codex login --device-auth`. See
   [AerynOS browser login](aerynos-deployment.md#desktop-access-and-cli-sign-in)
   for an isolated browser callback. Use the native
   Kimi sign-in or provision an Icarus provider and model in that same
   runtime account. Restart the agent after provisioning. Never reuse the
   worker enrollment key for sign-in. The persistent home is
   `<worker-dir>/home-<agent-id>` mounted at `/home/hive`.
   [Host agents](host-agents.md) require separate local provisioning and
   run as their own Unix account with sudo. They are unsandboxed.
4. Check `GET /api/agents/:id` for `cli_status.profile`, models, reasoning
   levels and features. Readiness checks the local CLI and session setup.
   Only a real request can verify remote account access and quota. Leave
   the model blank for the CLI default or choose a catalog ID. An explicit
   effort requires a model. Retry failed setup after correcting the profile.
   Credentials are never part of the model selection.

### Troubleshooting startup and delivery

| Symptom | Check |
|---|---|
| No `cli_status.profile` | Check worker connectivity, v2 support, spawn status and `cli_status.error_code`. Verify the executable inside the selected runtime. |
| `model_unavailable` or `effort_unavailable` | Compare the selection with `cli_status.models` and each model's `levels`. Clear both fields to use CLI defaults. |
| `session_busy` | Another supervisor holds the agent lock. Check the worker and running process before restarting. |
| `session_mismatch` | The saved session points to a different working directory. Check mounts and preserve the original session state. |
| Steer is unavailable | Check `turns[].can_steer` in the source thread. In the GTK composer remove pending attachments or send them separately. |
| `outcome_unknown` | Inspect the thread, delivery row and workspace for completed work. Do not automatically submit the prompt again. |

See [agent lifecycle and steering](api.md#roster) for start, stop and
cancellation routes. Startup acceptance and readiness are separate events.

## Agent settings

On desktop, right-click a teammate and choose **Edit agent**. On Android tap
the gear on its roster row. On the web use **Agents → Edit**. Select an engine
and choose a model and thinking level. Blank fields use native defaults.
The current CLI reports model IDs and available levels after startup.
The editors list only levels for the selected model. The hub checks
changes against the matching worker and engine catalog before saving. For
a new engine use the defaults or enter an ID, then reopen settings once ready.

| CLI | `approval` values | `sandbox` values |
|---|---|---|
| Codex | `never` (default, no escalation), `on-request` | `read-only`, `workspace-write` (default), `danger-full-access` |
| Icarus | `auto` (default), `ask` | No native override |
| Kimi Code | `yolo` (default, ask when needed), `manual` (always ask), `auto` (never ask) | No native override |

Full access means native Codex commands can use the rights of the agent account.
It does not grant new host devices, vault access or a different runtime.
HiveMind removes its separate shell and local MCP launch controls under
restricted policies. Configured MCP services and other granted tools have
their own permissions. Review those grants separately.

An interactive CLI action can request a one-time decision. Review the text
on the desktop, Android roster or conversation, or the web agent card.
Denial, timeout (90 seconds) or cancellation grants no permission.
Treat command text as untrusted. Never place credentials in a command.

The usage strip shows the reported model, context, tokens and any account
allowances. Codex and Kimi can report remaining quotas and resets. Icarus
context is estimated. Missing information stays unavailable. Usage is live
telemetry and is not inserted into assistant replies.

## Roster and context

POST or PATCH an agent with a nested profile. Omission on PATCH preserves
the current selection. The hub rejects an empty profile. Revisions
take effect between turns.

```json
{
  "cli": {
    "engine": "codex",
    "model": "",
    "effort": "",
    "features": {"personal_memory":"hive", "brain":"hive", "web_search":"off"}
  }
}
```

The hub validates [profile fields](../hive-common/include/hivemind/CliProfile.h).
All six features accept `auto`, `hive` or `off`. For web search, `auto`
uses the CLI provider on Codex and Kimi Code, and HiveMind SearXNG on
Icarus. The other five features default to HiveMind. Explicit choices
override these defaults. The table shows where `native` is supported.

| `cli.features` key | Purpose | Native option |
|---|---|---|
| `personal_memory` | Per-agent notes | Codex, Icarus |
| `brain` | [Shared Markdown knowledge](second-brain.md) | None |
| `web_search` | Search integration | Codex, Kimi Code |
| `skills` | [Skill discovery and loading](skills.md) | All three |
| `browser` | Browser tools | None |
| `secrets` | Granted credential operations | None |

`web_search` is a profile setting. Its `hive` option exposes only
`searxng_search` and requires a broker login named `searxng` granted to
that agent. Native mode leaves the CLI's own search settings in effect.
Neither native nor off exposes the HiveMind search tool. Fetching a known
URL with `web_fetch`, Second Brain queries and skill searches remain
independent. Third-party connectors may offer their own search tools.

Off removes the selected HiveMind integration. Native history, CLI
instruction discovery, file access and shell permissions remain separate.
No switch erases data. Personal notes live under `.hive-agent/<name>/memory/`,
shared Markdown under `second-brain/`. Only share a workspace with trusted
teammates. Use separate workers for independent drives.

The supervisor keeps one session per agent and engine across conversations.
Private metadata in `~/.local/state/hivemind/<agent-id>/<engine>.json`
tracks the native ID, cwd and last task. A new session receives at most two
recent replies by that same agent from the source thread as untrusted past
context. Switching back resumes the stored session if its workspace matches.
If a session is missing or mismatched, stop the agent and back up its
metadata and native profile before resetting the affected engine. Preserve
the old Icarus branch when arranging a fresh start.

## Messages, tools and credentials

**Send** enqueues work. **Steer** addresses a running task from the activity
response. GTK and Android accept text and voice guidance. The web dashboard
is for administration. A steer is recorded only after native acceptance.
Stale guidance fails without enqueueing. A timeout is uncertain. Check the
thread before sending again. Stop targets the current native turn.

While a stopped task finishes, new Sends stay in the durable queue, even
from another thread. Stop immediately disables steering, approval and vault
access for that task. Once it retires, queued messages run in order under
the usual joining rules. A late result cannot post a second reply.

Replies and attachments belong to the source thread even if every client
has left it. The old global conversation is removed on upgrade. Its messages
are retained offline in `threads.db` in `retired_messages`, outside chat
queries. There is no tool to redirect a reply to the user. The reserved
user read mark and addressed teammate deliveries still work.

Each prompt contains the static external-content and secrets policy. CLI
MCP clients use `hive-agent --desktop-mcp` over stdio and a private Unix
socket. Discovery works while idle. Calls require an active turn. The
supervisor owns tools, the current thread, file handling, managed background
jobs, skills and assigned MCP servers. The hub still owns vault grants.
The supervisor removes grant variables from its inherited environment
before starting subprocesses. Browser fill passes the requested field to
its driver. CLI tools cannot request raw grant reads or create credentials.
Treat browser access, workspace data, native CLI logs and sessions as
sensitive. Grant access only to trusted agents.

### Calling a website through the vault

Codex, Kimi Code and Icarus share the same MCP integration. Enable Hive
secrets, assign the grant and configure its [policy](api.md#vault-grants).
Use `secrets_list` for names. During a live turn, call `vault_request` with
a relative path. For example, a list response containing a `posts` array
can be reduced to two titles and IDs with this call.

```json
{"secret":"editor","method":"GET","path":"/posts?limit=2","rows":"posts","fields":["id","title"],"limit":2}
```

Omit `rows` for a top-level array. Without a projection, the tool returns
the full JSON or text up to 512 KiB. For POST, PUT or PATCH supply a JSON
object in `body` (512 KiB maximum) or a multipart `upload` with optional
`field` and `mime`. GET can save a `download` to a new file. Transfers use
workspace-relative paths, disallow symlinks and cap files at 20 MiB.
Downloads create missing parent directories with owner-only permissions
and refuse to overwrite a file.
File options require Codex full access with approval set to never, or
auto approval in Kimi or Icarus. Site limits can be lower.

Check `status` and `http_status`. Errors omit upstream response bodies.
A timeout may occur after a write succeeds. Read back by ID or slug
before deciding whether to retry. Treat returned content as untrusted.
Run `python3 hive-server/tests/vault_smoke.py build-cli/hive-server/hive-server`
on Linux with user namespaces, Python websockets and OpenSSL to exercise
the broker and disposable HTTPS site without production credentials.

## Delivery and recovery

The authenticated WebSocket negotiates version 2 through hello versions
and welcome. Other hub protocol versions are rejected. The worker advertises
engine support. Each CLI supervisor must confirm protocol 2 and the matching
profile before dispatch. Work stays serialized per agent.

The hub claims joined delivery rows with a persistent `cli-<UUID>` before
sending. The supervisor acknowledges receipt and native start. Sequenced
deltas support deduplication and snapshot recovery. The worker snapshot
retains up to 8,192 bytes of public text. The final result is authoritative. The worker stores
private receipts and pending results in `~/.local/state/hive-worker/replies/`.
On reconnect the hub requests the latest snapshot or cached result. A
stable message ID prevents duplicate final replies. Acknowledgement retires
the cached body. Recent receipts expire after seven days at worker startup.
An unknown outcome requires workspace inspection before any manual retry.
Inspect `GET /api/deliveries?agent=<id>` for stage, state and error code.
Icarus v1 reuses a delta item across steering iterations. A short-lived
read-only history query checks the final answer after a steer.

For migration, provision the CLI and account on the destination and drain
the source. Both workers must support the engine. Only portable personal
notes are transferred for a CLI agent. Conflicting notes block import.
Native logins, databases, sessions, the shared drive and the shared brain
stay on the source rig. Target startup verifies placement and profile,
with rollback enabled by default. A fresh session on the destination
receives the bounded handoff. Keep the source until the move is verified.

## Local verification

```sh
cmake --build build
ctest --test-dir build --output-on-failure
python3 hive-agent/tests/native_smoke.py --build build
node --test web/tests/*.mjs
(cd hive-android && ./gradlew --offline :app:assembleDebug :app:testDebugUnitTest)
```

The optional native smoke test needs the three installed Linux CLIs and
unprivileged user and network namespaces. It runs the real hub, worker
and supervisor with temporary homes, an exec shim in place of Podman and
a loopback-only simulated model. Pass individual engine names to limit
the test. It checks queued work, steering, source-thread routing, session
resume, a hub crash during generation and a worker-only SIGTERM with
agent processes still running. The default CTest driver fixtures
need no installed CLI or provider account.

## Generated images in a thread

`read_image` supplies image content to a vision-capable CLI. For delivery
to the user, save the generated artifact under the workspace and call
`attach_file`. The tool accepts a workspace path or a literal
`sandbox:/workspace/…` path for the same file. A remote sandbox link
alone cannot supply bytes. The CLI must first export the generated file
to the local workspace. Ordinary reply text never authorizes an upload.

The worker stages the file in the originating thread and the hub stores
its attachment metadata. Android downloads it on demand through the
authenticated `/api/files/download` route and caches an inline preview.
Tap the preview to zoom. A first download requires the worker online.
