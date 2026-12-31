# hive-server API

GTK, Android and the web console call the hub over HTTP(S). Send
`Authorization: Bearer <key>` for `/api/*` requests. The health probe
`/api/health` is public. The OAuth callback uses one-time state. Read-only
keys cannot post messages. Key management, `/api/secrets`, share audits,
migration and container exec require admin access. The [worker WebSocket](hive-worker.md#connection)
uses its own enrollment key on a separate listener.

## Threads and messages

All replies, files and accepted steering stay in the originating thread.
See [CLI agents](cli-agents.md) for the optional `cli` roster field, runtime
capabilities, delivery acknowledgements and compatibility.

| Endpoint | Notes |
|----------|-------|
| `GET /api/threads` / `POST /api/threads` | list / create (agent_ids + title) |
| `POST /api/threads/:id/steer` | Send `{"body":"…","task_id":"cli-…","source":"user"}` for a live activity turn with `can_steer`. Voice may use `source:"voice"`. Text only, 1–16384 bytes. 201 stores accepted text without a wake, 409 unavailable or stale, 504 uncertain. Never retry automatically. |
| `GET /api/deliveries?agent=&state=&limit=` | durable delivery queue (Phase 66): every agent wake/relay with state (`queued`/`dispatched`/`done`/`error`/`dropped`/`expired`), `read` receipt, timestamps, stage, error_code and error text — the message-loss diagnosis surface |
| `GET /api/shares?agent=` | agent-to-agent file shares (2026-10-11, admin scope): metadata audit surface for the `share_file` tool — sender/target/size/state (`active`/`revoked`)/fetch counters; cross-rig fetch relays bytes without storing them in the hub DB (staged on the sender's worker) |
| `GET /api/threads/:id/messages?after=` | incremental poll |
| `POST /api/threads/:id/messages` | enqueue a user message for eligible participants. Optional `"source":"user"` or `"source":"voice"`; anything else → 400 |
| `GET /api/threads/:id/activity` | `turns[]` with `task_id`, `source_message_ids`, `can_steer`, `sequence`, `error_code`, `notice` and live state (streamed deltas, busy flags, elapsed/quiet time, LLM/tool phase, repeated-tool count and warning-only `stalled`) |
| `POST /api/threads/:id/cancel` | Stop in-flight turns and mute agent fan-in on the thread (~10 min). New Sends wait for the stopped task to retire. |
| `GET /api/threads` | each thread carries `unread`: non-user messages newer than the persisted `user` read mark (no mark → all) — the client's badge count, survives restarts. `unread` is gated to user-relevant threads (2026-10-01): kind `user`/kind `dm`, or any group the user has posted in — pure agent-to-agent threads always report 0. Also `group_id`: custom thread-group id or null (= smart group derived from `kind`) |
| `GET /api/thread-groups` | user's custom thread groups (id/name/position/member_count) |
| `POST /api/thread-groups` | create group `{name}` → 201 `{id}` |
| `PATCH /api/thread-groups/:id` | rename `{name}` |
| `DELETE /api/thread-groups/:id` | delete group; members revert to their smart groups (202) |
| `PUT /api/threads/:id/group` | move thread: `{"group_id":"…"}` into a custom group, `null`/absent back to smart. Folders — one group per thread |
| `POST /api/threads/:id/read` | the user viewed the thread → advances ONLY the reserved `user` read mark (202). Never flips agent-addressed delivery receipts — those key off each target agent's own mark. Idempotent, monotonic |
| `POST /api/threads/:id/attachments` | user upload into the shared attachment store |
| `GET /api/files/download?path=[&worker=]` | attachment/file download (image MIME inline — Phase 34); `worker` routes to a worker-hosted store (Phase 35 agent attachments) |
| `GET /api/files/video?path=…&worker=…` | authenticated on-demand video range from the attachment's worker |

Message records carry an `attachments` array. The worker promotes
`attach_file` output from `attachments/<thread>/outgoing/` immediately or
at completion. The hub adds the worker name for download. Retired global
messages have no chat route. The reserved `user` read mark remains active.

### Video playback

Use the attachment worker and URL-encoded relative path
`attachments/<thread>/<filename>`. Send the normal bearer header and one
explicit `Range: bytes=START-END` (inclusive, at most 524288 bytes).
The hub returns `206`, `Content-Range` including the total size, `ETag`,
`Accept-Ranges: bytes` and `Cache-Control: private, no-store`. Send that
ETag as `If-Match` on subsequent reads. A read spanning EOF is shortened.
Restart playback on `412` (file changed). A starting offset past the last
byte returns `416` with `Content-Range: bytes */SIZE`. Missing, open-ended,
multiple, or oversized ranges and invalid paths return `400`. Missing files
return `404`, older workers `501`, invalid replies `502`, offline or busy
workers `503` and timeouts `504`. Playback never falls back to a full download.
Watch time and seeking determine how many bytes cross the hub. No media URL
contains the key and the hub keeps no video copy.

### Turn status and steering

Match the posted message ID against `source_message_ids` before showing
progress or speaking an error. A joined turn can have several IDs. On
failure, use the hub's safe `notice` for guidance. The hub also records the
failure on the original thread as a system message. Check the work before
retrying any turn with an uncertain outcome.

1. Read `GET /api/threads/:id/activity`. Select one live `turns[]` entry with
   `can_steer: true`. Use that exact task ID even in a multi-agent thread.
2. POST the following JSON to `/api/threads/:id/steer`. Omit `source` for
   user input or use `"voice"` for a transcript.

   ```json
   {"task_id":"cli-<uuid>","body":"Use the smaller data set.","source":"user"}
   ```

| HTTP | Meaning |
|---|---|
| 201 | Native acceptance. Returns `message_id`, `task_id` and `steered: true`. No new wake. |
| 400 | Invalid payload, attachments, unknown source or blank/oversize text. Maximum 16,384 bytes. |
| 404 | Unknown thread. |
| 409 | Task absent, stale, cancelling or unavailable. Nothing queued. |
| 504 | No confirmed outcome within the six-second acknowledgement window. Check the thread before retrying. |

## Phone notifications

`POST /api/notifications` accepts `agent_id`, `app`, `title` and `text`.
The hub appends a silent system message to the agent's DM. A successful
request returns 201 with `message_id` and `thread_id`. Notifications
do not start a model turn. Pending notifications become context on the
next DM wake. See [Android](android.md#notification-relay).

## Roster

| Endpoint | Purpose |
|---|---|
| `GET /api/agents` | Roster with worker placement, `busy` and `state`. CLI profiles also expose `cli_status`. |
| `GET /api/agents/:id` | Individual roster settings and `cli_status` for a CLI agent. |
| `POST /api/agents` | Create with name, role and worker. `cli` defaults to Codex on creation. |
| `POST /api/agents/:id/approval` | Send `{"task":"cli-…","id":"1","approved":true}` for the current request. One client can claim it. A stale or unavailable request returns 409. |
| `PATCH /api/agents/:id` | Update profile, role, placement, assigned MCP servers or resource settings. |
| `DELETE /api/agents/:id` | Remove the agent and its authored messages, cancel active work and request worker cleanup. Back up first. |
| `GET /api/agents/activity` | Active turns across threads, keyed by agent ID under `agents`. |
| `POST /api/agents/:id/cancel` | Interrupt the agent's live work. Returns `cancelled` count. |
| `POST /api/agents/:id/start` and `POST /api/agents/:id/stop` | Request supervisor startup or shutdown on its worker. |

`host_agent` controls execution on the bare host. It is independent of
the CLI engine. The hub rejects unsupported host placement with 409.
Read [host privileges](host-agents.md) before enabling it.

### CLI profile and migration

Example PATCH body

```json
{"cli":{"engine":"icarus","model":"","effort":"","features":{"brain":"hive","web_search":"off"}}}
```

Supported engines are `codex`, `icarus` and `kimi`. Send the desired profile
as one object. Omitting `cli` on PATCH preserves it. Empty profiles are invalid.
Blank `cli.model` means CLI default. An effort requires an
explicit model. With a matching live catalog the hub rejects unknown models
or unsupported levels with HTTP 400 before changing the profile or restarting
the agent. Inspect `cli_status` for profile, capabilities and setup
errors. See [feature choices](cli-agents.md#roster-and-context).

Use `POST /api/agents/:id/migrate` with
`{"target_worker":"rig2","target_type":"container"}` for a managed move.
It returns 202 and `job_id`. Inspect `GET /api/migrations` or
`GET /api/migrations/:id` and request cancellation via
`POST /api/migrations/:id/cancel`. A plain placement edit does not transfer
files. Drain the agent, provision the destination CLI and account, and
leave rollback enabled. Only portable personal notes move with CLI agents.

Per-agent container resources (Phase 69): `memory` is a podman size
string (`"4g"`, `"1536m"`; `""` = worker default 4g) and `cpus` a core
count (`0` = worker default 2). Both are cgroup CAPS, not reservations —
a 32g cap costs nothing until used. On PATCH, `""`/`-1` = keep current,
`"default"`/`0` = reset to the worker default. The worker applies them
at container create AND reconciles live containers in place via
`podman update` — no recreate needed when limits change.

### Container host TCP grants

`host_tcp_ports` is a JSON array of integer TCP ports (1–65535), maximum
64 entries. The hub sorts and deduplicates it; the default is `[]`.
Example: `{"host_tcp_ports":[8090,8188,8765]}`. Strings, floats, `auto`,
port mappings and arbitrary Podman/pasta options are rejected with 400.
The field is persisted in the roster and included as the normalized numeric
array in worker spawn and migration-import frames.

Each number grants the container outbound TCP access to that port on its
**agent worker's host loopback**. It does not publish an inbound service,
open UDP/DNS, provide credentials, or select another host/network. Empty
`[]` preserves Podman's default pasta `-T none` behavior. Non-empty grants
are invalid for `host_agent:true` because bare-metal agents already share
the host network.

Changing the array on PATCH requires an idle agent and an online worker
(409 otherwise). The worker compares desired grants with
`HostConfig.NetworkMode` plus the retained `Config.CreateCommand` `-T`
options; a difference recreates the existing container
without rebuilding its image. An unchanged array does not recreate it.
PATCH response `container_recreate_required:true` means the asynchronous
spawn/recreate was queued, not that it has finished; the normal agent
`ready`/state heartbeat is the applied signal. Revocation follows the
same path. Foreign/custom network modes fail safely instead of being
silently replaced.

A container-to-container migration preserves the array. Moving an agent
with grants to a different rig requires `force:true`, which acknowledges
that the operator reviewed services on that target. Clear the grants
before migrating to bare metal.

## Long turns and stall notifications

There is no wall-clock turn timeout. A legitimate turn may run for hours.
After `HIVEMIND_STALL_NOTIFY_S` seconds without an assistant delta or
LLM/tool lifecycle event (default 300), the hub posts a system warning and
sets `stalled:true`; it leaves the turn and its delivery running. Fresh
progress clears the flag. The warning is advisory—use the normal Stop
operation if interruption is actually wanted. Setting the interval to 0
disables warnings but not explicit-cancel recovery or queue maintenance.

## Workers

| Endpoint | Notes |
|----------|-------|
| `GET /api/workers` | list with online status + last_seen |
| `DELETE /api/workers/:name` | decommission |

Worker enrollment is **CLI-only** (admin runs it on the hub host):
`hive-server enroll-worker <name>` prints the raw `hmwk_` key ONCE
(SHA-256 hashed in workers.db). The worker then dials OUT:

```
hive-worker --server wss://<server> --key-file ~/.config/hivemind/worker.key --name <name>
```

Worker channel: **dedicated WebSocket port** (`worker_ws_port`, default
8423), path `/api/workers/channel`. See [worker protocol](hive-worker.md) for the
full op inventory.

## System telemetry

| Endpoint | Notes |
|----------|-------|
| `GET /api/system` | original hub `host`/`now` fallback plus a `workers` array: name, online/last_seen, telemetry availability, and each reporting worker's own `host`/`now` CPU, memory, disk, RSS and container count |
| `GET /api/system/history?minutes=N&worker=name` | one worker's in-memory samples, oldest first; omit `worker` for the original hub series. `minutes` defaults to 60 and is capped at 1440 |
| `GET /api/system/agents` | per-agent exec/message usage for the last 24 h |

Every current worker samples its own Linux host every 15 seconds and sends
`host` + `now` on its existing authenticated heartbeat. The hub retains 24
hours per worker in memory; history resets on hub restart and no extra
connections are opened. Older workers stay online and appear with
`telemetry: false` until upgraded. The System page uses worker sections when
workers are enrolled and the original hub view only as a no-worker fallback.

## Models and credentials

CLI accounts and model catalogs belong to the selected runtime. The hub
persists `cli` preferences. See [settings and approval policies](cli-agents.md#agent-settings).
`cli_status.models[]` supplies `id` and `levels` for the active CLI.
`cli_status.usage` is a live snapshot. `cli_status.approval` carries the
pending `id`, `task`, `thread_id` and action `detail`. All are optional.
Vault grants are independent of model access.

### Vault grants

| Endpoint | Behavior |
|---|---|
| `GET /api/secrets` | List secret metadata and grants without returning values |
| `POST /api/secrets` | Create a named, typed entry. Duplicate names return 409. |
| `PUT /api/secrets/:name/policy` | Replace the complete API policy. Send `{"policy":null}` to disable it while keeping the encrypted entry and grants. |
| `GET /api/secrets/audit` | Latest 100 request records under `entries`, newest first. The hub retains up to 1,000. |
| `DELETE /api/secrets/:name` | Delete the secret and cascade grant removal |
| `GET /api/agents/:id/secrets` | List names granted to a teammate |
| `POST /api/agents/:id/secrets` | Set `{"name":"example","granted":true}` or explicitly send `false` to revoke |

Grant changes refresh the agent's spawn configuration. CLI tools cannot
read raw credentials or create vault entries. Use [granted integrations](cli-agents.md#messages-tools-and-credentials)
and keep credentials out of task text and tool histories.

All routes in this table require admin scope. API keys start with no allowed
requests. A grant controls who can use the policy. The policy applies to
every agent with that grant. For example, to allow reading and creating
articles and editing individual articles, send this body to the policy route.

```json
{"policy":{"host":"news.example.org","auth":"x-api-key","rules":[
  {"path":"/posts","methods":["GET","POST"]},
  {"path":"/posts/*","methods":["GET","PUT"]}
]}}
```

Use a DNS hostname with public IPv4 addresses, HTTPS on port 443 and
`bearer` or `x-api-key`. The hub verifies the certificate for that hostname,
pins the resolved address and rejects redirects. Up to 32 rules match exact
paths or descendants via a final `/*`. Methods are GET, POST, PUT, PATCH and
DELETE. Query parameters and JSON fields are outside the path check.
Only grant trusted endpoints. Use separate site credentials for different
roles, and avoid endpoints that echo credentials or proxy arbitrary URLs.
The audit records time, agent, grant name when authorised, method, outcome
and HTTP status. It excludes request paths, queries, headers and bodies.

## Skills

| Endpoint | Notes |
|----------|-------|
| `GET /api/skills/registry` | Curated catalog with installed state |
| `GET /api/skills` | Installed curated starters only |
| `POST /api/skills/install` | `{"name":"catalog-entry"}` → writable workspace copies for all agents |
| `DELETE /api/skills/:name` | Uninstall for all agents; every enrolled worker must be online |

Installation is fleet-wide. The CLI profile independently controls which skills integration a teammate uses. Agents create and edit shared workspace
skills and private skills themselves; the hub does not inventory them. Offline
workers receive missing installed starters automatically on reconnect. Existing
workspace copies are preserved, so reconnects do not undo agent corrections.

## Agent event triggers (worker bridge)

These are agent tools, not public REST endpoints. `create_trigger`,
`list_triggers`, and `delete_trigger` use authenticated
`trigger_req`/`trigger_resp` frames over the agent's worker channel. The only
supported event is currently `agent_idle`.

Create payload: `{action:"add", event:"agent_idle", target:<id-or-name>,
prompt?:<text>}`. The optional prompt is capped at 4000 bytes. List and delete
are owner-scoped; delete takes `{action:"delete", trigger_id:<id>}`.
Registrations live in `triggers.db`, fire once, and are removed after their
normal durable wake is accepted. Idle excludes live turns, queued wakes, and
active managed background processes. An already-idle target fires immediately;
a background completion fires only after its nudge turn also finishes.
See `docs/design.md` for the exact idle and crash-recovery semantics.

## Autonomous execution

Native command approvals follow the selected CLI profile. A decision applies
once to its originating turn. Host provisioning and vault grants stay separate.
