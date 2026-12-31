# HiveMind architecture

[Operator setup](cli-agents.md) · [HTTP API](api.md) · [Worker protocol](hive-worker.md) · [Refactor decisions](../plan.md)

![Client, hub, worker, supervisor and CLI data flow](hivemind-cli.svg)

## Who owns what

| Component | Responsibility | Persistent data |
|---|---|---|
| GTK and Android | Thread views, text and voice input, steering and cancellation | Local settings and credentials |
| Web console | Fleet, routines, skills, secrets and administration | Browser settings and hub access key |
| `hive-server` | Auth, placement, schedule, message routing, reconciliation | Roster, transcript, read marks, deliveries, triggers, vault and CLI preferences |
| `hive-worker` | Outbound socket, Podman or opted-in host runtime, NDJSON relay, task journal | Shared workspace, per-agent homes and recent receipts |
| `hive-agent` | One active turn, profile, native session, local tool bridge and managed jobs | Session metadata and agent notes |
| Native CLI | Model login, inference, tool iteration, context limits and history | Engine-specific account and conversation state |

## From a message to a reply

1. **Send** posts to a thread. The hub stores a raw message and durable
   delivery intents. Source and UTC enqueue time live on delivery rows.
   The hub renders headers at the prompt boundary and adds the voice hint
   for voice input. Clients display the original body.
2. An idle agent can take up to ten queued wakes from the same thread and
   generation in FIFO order. They share one task ID. Completion, error
   and cancellation must resolve every joined row.
3. For a CLI teammate the hub checks the v2 channel, engine support and
   matching supervisor profile. It persists a `cli-<UUID>` claim and sends a
   `task`. The worker journals the receipt and forwards it over stdio.
4. The supervisor runs the selected adapter in the workspace. Codex and
   Icarus use stdio app servers. Kimi Code uses a loopback KAP connection.
   [AgentSession](../hive-agent/src/cli/AgentSession.h) separates startup,
   model discovery, open/resume, send, steer, interrupt, usage and shutdown.
5. The worker forwards receipt and start acknowledgements, public text,
   progress, attachments and a final result. The hub persists the reply
   under a stable ID on the originating thread before acknowledging the
   result. Clients may leave and return while the agent works.

**Steer** passes text to a running task selected from thread activity. Only
native acceptance records the guidance in the transcript. It creates no wake.
A timeout has an unknown outcome. **Stop** cancels active work on the thread
and suppresses immediate agent fan-in. See [response codes](api.md#steering).

## Hub transcripts versus agent context

A thread is a routing and display boundary. A teammate uses one native
session per engine across threads, routines and triggers. It resumes by native
ID and workspace. A fresh session may receive up to two earlier replies by
the same teammate in that thread, treated as untrusted context. Use distinct
agents for separate conversation histories. Workers share a drive, so choose
separate trust boundaries for sensitive workloads.

| State | Scope | During a CLI migration |
|---|---|---|
| Thread messages, read receipts and queued work | Hub | Stay on hub |
| `.hive-agent/<Name>/memory/memory.json` | Personal HiveMind notes on the worker | Portable, conflicts block import |
| `second-brain/`, projects, shared skills | Worker workspace | Remain on that rig |
| CLI accounts, native logs and sessions | Runtime and engine | Provision on destination, keep original state on source |

The [feature settings](cli-agents.md#roster-and-context) select HiveMind,
native or disabled integrations where supported. The [shared brain](second-brain.md)
and personal memory serve different purposes. A fresh CLI session does not
reconstruct all prior conversation from the transcript. Retired global user
messages remain offline in `threads.db` and cannot receive replies.

## Tools and permissions

The CLI reaches HiveMind tools through a stdio MCP client relay and a private
Unix socket. Tool calls require an active task. The supervisor supplies the
current identity and thread. Local tools handle files, jobs, skills and MCP
servers. Requests for messaging, routines, grants and triggers go through the
worker to the hub. [Workspace guide](workspace.md) covers transfers.

Every prompt includes the byte-static **External Content and Secrets** policy
(B1). Retrieved material is untrusted data. Keep secrets out of prompts and
logs. The supervisor strips grant variables before launching children.
CLI tools may use permitted integrations such as browser fill and
[hub-side API calls](cli-agents.md#calling-a-website-through-the-vault) without raw
secret lookup or creation. The runtime still determines actual file, network
and shell access. [Host agents](host-agents.md) have full host privileges.

An agent requires a CLI profile. The worker negotiates protocol 2 and
confirms the configured engine before dispatch. Only the native CLI
accesses the model. [Native approvals](cli-agents.md#agent-settings) apply
once per request. The worker and hub match the live task before forwarding
a decision. See [rollout and rollback](deploy.md).

## Durable agent messaging (Phase 66)

Messages persist in ThreadStore; the **delivery intents** (wakes that tell
an agent a message exists) are durable rows in `deliveries.db`
(DeliveryStore). Every wake/relay moves through
`queued → dispatched → done | error | dropped | expired`:

- **Busy receivers stay `queued`** — the hub dispatches one wake per idle
  transition (turn completion / agent-ready / watchdog), so a wake can
  never be tombstoned by the turn watchdog while queued agent-side.
- **Turn age never cancels work** — the hub watchdog performs TTL and
  explicit-cancel maintenance only. `HIVEMIND_STALL_NOTIFY_S` (default
  300, 0 disables notices) adds one visible warning after a quiet period;
  it does not change delivery state or interrupt the agent. LLM/tool
  progress resets the quiet timer. Worker death and explicit Stop retain
  their existing bounded failure/recovery paths.
- **Recovery** retains CLI task IDs across hub restarts. The hub
  requests snapshots or cached results. Sequence gaps trigger reconciliation.
  For `outcome_unknown` inspect the thread and workspace before retrying.
  Automatic prompt replay could repeat side effects.
- **Idempotency** per (target, source message) replaces content-window
  dedup on the wake path; content dedup remains only as double-POST
  protection for the message row itself.
- **Gates are checked at dispatch time and recorded** — a mute or a
  circuit-breaker trip marks the row `dropped` with the reason instead
  of vanishing silently.
- **Relays are durable and arm from any thread kind** (user DM, routine
  check-in, group); a fired relay suppresses the requester's pair-thread
  fan-in (single wake path — no more duplicate deliveries).
- **Read receipts**: per-(thread, agent) high-water marks; advanced when
  a wake completes (the message was the agent's prompt) and on own posts.

Agent-facing protocol (hub↔worker↔agent):
`message_agent` is a confirmed `msg_send_req`/`msg_send_resp` round-trip
returning the `delivery_id`; the `message_status` tool
(`msg_status_req`/`msg_status_resp`) lists an agent's recent sends or one
delivery, with live state and read receipts. Admin observability:
`GET /api/deliveries?agent=&state=&limit=`.

## One-shot agent event triggers

`TriggerStore` (`triggers.db`) holds agent-owned event subscriptions. The
initial event is `agent_idle`: the watched agent has no live turn, **no
queued wake, and no active managed background process**. This is deliberately
stricter than a single `task_result`, so a trigger cannot fire between queued
turns or while the agent is waiting for `execute_bash` background work.
Creating a trigger also evaluates the target immediately, closing the
just-finished race.

`BackgroundProcessManager` reports its active count on start, natural exit,
explicit stop, cleanup, and initial agent startup. The worker forwards these
as `background_state`; the hub persists non-zero counts in `triggers.db` so a
hub restart cannot forget background work. A real agent restart reports its
fresh count, while worker reconciliation does not spuriously clear it.
`background_done` also carries the remaining count. Natural process exit still
posts its ordinary completion nudge: the idle trigger waits for that wake and
its resulting turn to finish rather than racing the process-exit event.

Agents use `create_trigger`, `list_triggers`, and `delete_trigger`. These ride
the authenticated `trigger_req`/`trigger_resp` worker bridge; there is no
public REST write surface. The hub resolves the target from the roster,
rejects self-watches, and enforces owner-only list/delete. Deleting an agent
removes both its own triggers and triggers watching it.

Each registration owns a solo `trigger` thread. On idle, the hub atomically
claims matching rows, posts a normal generation-0 user-style wake with
`source="trigger:agent_idle"`, then deletes the registration. The body names
the trigger, event, watched agent name/id, and `State: idle`, followed by any
creator instructions. The existing prompt edge renders
`[trigger:agent_idle @ <UTC ISO>]`; the stored body remains header-free.
Failed posting releases the claim, and opening the store recovers interrupted
claims. A process crash after posting but before completion can therefore
re-deliver after restart (at-least-once recovery rather than silent loss);
normal firing is one-shot. Firing preserves the thread's history; explicit
cancellation removes it.

## Chat fan-in storm gates (Phase 65)

Agent-to-agent fan-in is what makes threads collaborative — and what can
wedge the fleet when two agents politeness-loop. Containment lives
entirely hub-side (`ChatService`):

- **Mutes (65a)** — right-click Stop / `POST /api/threads/:id/cancel`
  mutes the affected agents (and thread) for ~10 min: generation>0
  fan-in tasks to muted targets are dropped and logged
  (`[chat] fan-in dropped (muted)`).
- **Circuit breaker (65b)** — >20 fan-ins in a 300 s window per thread
  trips the thread: further fan-ins dropped, one system message
  announced (`[chat] circuit breaker TRIPPED`).
- **Acks never fan (65c)** — `fanin_is_ack_only` (FanInPolicy.cpp)
  classifies pure acknowledgments; they POST to the thread but never
  wake the peer. This makes one-line closes free and is why the agent
  prompt (Phase 65j) tells directly-addressed agents to close visibly
  instead of staying silent.
- **Mention-gating (65h)** — in threads with >2 agents, an agent reply
  only fans to agents it explicitly mentions (roster-name match);
  2-agent threads keep broadcast.

Native CLIs decide when their turns finish. Diagnose delivery with thread
activity, `GET /api/deliveries` and persisted messages. For context issues
check the usage strip and the selected CLI session on the worker.
