# Reliable message delivery and visible errors · 31 December 2026

Two Sends after Stop were rejected while the worker still owned the cancelled task. The hub had released its busy check early. The active Codex profile remained full access with approval set to never. An earlier vault download also failed before its destination folder existed.

1. Reproduce both failures in regression tests. Exercise thread Stop and agent Stop, two follow-ups, duplicate ready and completion events, joined messages and the existing cancellation watchdog.
2. Keep the single agent slot occupied until worker completion or bounded recovery. Close access to steering, approvals and vault operations immediately on Stop. Preserve the originating thread, queue order, task identity and cancellation across reconnects. Never resubmit an uncertain turn.
3. Create missing private download directories under the workspace without symlinks, traversal or overwrites. Keep file access gated by the existing profile.
4. Distinguish busy, unavailable, profile mismatch and uncertain delivery. Show concise, actionable, credential-safe failures in the originating thread and check the desktop and Android delivery indicators. No duplicate replies or automatic sends after a failed Steer.
5. Test normal Send, rapid Stop and Send, Steer rejection, cross-thread messages, reconnect, late results, shutdown, and file paths. Run the full regression suite and CLI checks. Release the affected components, preserve homes, credentials and settings, and verify the live agent. Leave stopped publication work untouched unless Lee confirms it.

## Delivery verification for 1.5.9

- The local hub integration test holds two Sends across Stop and a supervisor refresh, rejects stale steering, suppresses late output and checks that one safe notice survives a simulated private error. The delivery tests also exercise restart, cross-thread ordering and joined delivery rows.
- CTest passed all 122 default tests. The host networking test requires a disposable Podman container. The native CLI checks used real Codex, Kimi and Icarus processes with local model fixtures. The Android build, signature comparison and ten web tests passed.
- Before switching, verify the release binary against the same integration test and back up the hub state. After switching, compare the vault and native session, verify the live CLI profile, test the client installations and check the queue without resending the two failed messages.

# Generic vault upgrade

The hub keeps API keys encrypted and performs authenticated HTTPS calls. Skills describe the API. An agent supplies a grant name and a relative request, and receives only the result. No site-specific code or credentials in skills.

1. Preserve the encrypted store, encryption key, grants and admin accounts. Take a consistent, restricted backup, restore to an isolated directory, and verify decryption and grant counts before rollout. Keep a rollback copy of deployed binaries and assets.
2. Add default-deny per-secret HTTP policy and bounded metadata audit. Configure HTTPS host, credential header, paths and read/create/update/delete permissions through the admin dashboard. Prevent non-admin grant changes and agent deletion of shared credentials.
3. Keep API values off spawn frames and the worker. Resolve grants on the hub per live task, worker, agent and thread. Retain credential discovery and the existing login and note integrations. Bind requests to the task, reject redirects and unsafe destinations, cap transfer size, filter responses and avoid retrying uncertain writes.
4. Expose one vault_request via the existing secret bridge for all CLI engines with secrets enabled. Support JSON CRUD, multipart uploads and file downloads confined to the workspace. Keep secret values and request bodies out of diagnostics and audit.
5. Test migration, policy isolation, revocation, authentication, redirects, error redaction, file boundaries, CRUD and the dashboard locally. Run the full test suite. Document the protocol, operation and rollback.
6. Deploy with rollback copies. Configure editorial access on leestripp.com and leestrippmedia.com. SeeOzTogether retired publishing, so remove its news skill and restrict the remaining grant to guide and stats reads. Verify live reads through Honey Bee and exercise writes on disposable fixtures.

## Verification on 31 December 2026

- Deployed the hub, dashboard and three agent images. Preserved the agent home and shared workspace. Restored isolated vault backups before and after rollout. All four encrypted entries decrypted, ciphertext and grants were unchanged, and the three new policies survived restore. The running supervisor received website names without their keys.
- Honey Bee loaded the revised skills and returned IDs 246 and 245 on Lee Stripp and 120 and 118 on Lee Stripp Media. Both site databases showed read and write scope at the exact time of her GETs. The SeeOzTogether overview and guide listing also returned HTTP 200. No live publishing or mutations were tested.
- Local HTTPS CRUD, upload, chunked download, grants, revocation, certificate mismatch, redirect rejection, response filtering and dashboard access checks passed. CTest passed 122 tests and skipped the opt-in live port test. All 10 web tests passed.
- Installed Codex, Kimi and Icarus passed isolated app-server checks. Icarus also used live local Qwen to discover a temporary grant and fetch the hub health endpoint through the broker. Kimi used a simulated model. No model credentials were moved.
- Keep pre-upgrade releases and protected state backups. Never reconnect a pre-upgrade hub to workers with website grants active. That version sends API key values to workers.

# CLI-only HiveMind · 30 December 2026

This supersedes the earlier dual-runtime rollout. Daedalus is read-only.

1. Remove the direct LLM loop and its plugins, model discovery, provider
   store, HTTP routes and hub-to-worker key dispatch. Build one supervisor.
   Preserve independent HiveMind tools, vault, files, shared memory and history.
2. Require a CLI profile and the durable v2 task protocol. Do not silently
   run old roster rows using another account. Existing CLI profiles keep
   their previous runtime permissions until explicitly edited.
3. Support Codex read-only, workspace-write and full access with on-request
   or never approval. Support Icarus ask or auto-approve, and Kimi manual,
   yolo or auto. Route live approval requests to the correct active task.
   Keep container boundaries, worker enrollment and secret grants separate.
4. Replace legacy controls in GTK and web. Add per-agent Android settings,
   model and reasoning pickers, permission controls and feature overrides.
   Preserve CLI defaults when no model or effort is selected.
5. Update documentation and regression fixtures. Verify snapshots, edits,
   approvals, invalid combinations, queue/recovery and all three CLIs locally.
   No destructive database or home cleanup. Keep production rollout separate.

## 1.5.5 verification and worker shutdown follow-up

- Published `1.5.5` at `1added0`. The Android build is version 6. The Motorola
  displayed three and four quota windows without clipping. Desktop pointer
  checks covered Edit, voice entry and Back.
- Used a temporary hub, worker, runtime homes and an exec shim with real
  Kimi Code and Icarus processes. Kimi’s managed model reported three
  allowance windows. Icarus used Qwen on the LAN. Both reproduced a short
  test string after a supervisor restart with the same session ID. The
  other conversation remained empty. No production profile was switched.
- Isolated tests used all three CLIs with simulated responses for steering
  and queue checks. A separate loopback proxy dropped traffic mid-turn on
  Icarus while keeping TCP open. The 60-second watchdog recovered the
  result in about 63 seconds with one model request and one thread reply.
- Ten live requests per route gave median times of 40 ms for agents,
  41 ms for threads and 512 ms for a 512 KiB video range. This short
  single-client sample leaves limited headroom for high-bitrate playback.
- Testing exposed stale Podman exec records on service stop. The shutdown
  regression failed on the tag. The worker follow-up drains execs on
  SIGTERM. On AerynOS, stopping left zero execs. Starting only the worker
  brought back the stopped container and the same Codex session within
  four seconds. Verified GPU, Wayland, audio, workspace, network and
  startup configuration. A physical reboot remains untested.

## Android media sharing

- **Share** on image and video rows and fullscreen viewers opens the Android
  share sheet with temporary read permission for a single file. Images reuse
  local data. Video sharing downloads on request with progress and Cancel.
- Verified the PNG and MP4 on the Motorola with the chooser and matched
  SHA-256 values. Cancel removed the partial video. Playback still starts
  after one block on Android. No recipient was selected.
- See [Android sharing](docs/android.md#share-an-image-or-video) for cache
  lifetime and [device checks](hive-android/README.md#android-share-sheet-check).

## Stream video attachments on demand

- Keep the full file on the producing worker. No video fetch on chat open.
  Relay explicit single byte ranges via `GET /api/files/video`, protected by
  the normal bearer middleware. Limit each worker read and response to
  512 KiB. Check attachment paths, connection ownership, file revision,
  EOF and content ranges. Preserve the separate full download action.
- Android uses a seekable MediaDataSource, desktop a seekable GStreamer
  source. Cache a small number of blocks in memory. Release on close,
  show playback failures and support scrubbing without preloading the file.
- Run range, HTTP and channel tests plus real playback and seeking checks.
  Verify the installed clients against a silent disposable test video,
  check no video file lands in client caches and confirm hub health.

### Streaming verification on 30 December

- Deployed the hub and AerynOS worker and installed the GTK client.
  Checked running binaries and Hive's reconnect. The 120 regular CTest
  checks passed. The opt-in Podman test passed separately on the host.
- The desktop player began playback after 2,095,990 of 8,387,446 bytes
  and sought to 10 seconds over the live hub. A separate pointer test on
  the installed client checked no eager transfer, seek, stop and no cache file.
- Android built and passed 11 JVM tests. Its compiled range reader matched
  the live worker file on nonsequential reads. Installed on the Motorola.
  The [on-device playback test](hive-android/README.md#streaming-video-check)
  rendered a frame after 524,288 bytes, tapped the player to expose the
  scrubber, sought to 25.02 seconds, closed and left no video cache file.

## 1.5.4 tool audit and release plan

The live Codex agent advertised 56 HiveMind tools in the initial audit.
Hive verified the workspace, local shell, Second Brain, personal memory,
skills, roster, schedules, triggers, services, file-share list, MCP list,
icon read, browser tab list and URL fetch. Thirteen HiveMind calls passed.
Two search paths failed. Forty-one tools were listed only. The audit did
not exercise destructive actions or inspect credentials or notifications.

1. Remove the failed HTML search fallback from sources, build and catalog.
   Its HTTP 202 bot challenge looked like a successful empty search.
   Route automatic web search to Codex and Kimi natively and Icarus to
   SearXNG. Keep explicit HiveMind, native and off choices. Test launch,
   resume and actual tool discovery in all three model-free fixtures.
   Preserve notes, Second Brain and skill search, and direct URL fetch.
   Return images as MCP image blocks with separate metadata. Test the
   decoded image bytes through the supervisor and all three CLI fixtures.
   Codex Apps search is a separate connector.
2. Give Hive a dedicated SearXNG login via the hub broker. Preserve the
   existing HAProxy account, TLS routes and anonymous 401. Verify a real
   result through Hive before switching her to native search. Keep the
   grant available for a later explicit provider or engine change.
3. Include matching Codex helpers, CMake, Ninja, native development
   libraries, npm, FFmpeg, Java and an Android SDK/NDK in the AerynOS
   workstation image. Use Gradle Wrapper. Never copy accounts, Android
   signing keys or ADB credentials. Verify actual builds in scratch space.
4. Verify the installed phone and GTK client. Check normal taps, settings,
   model-provided effort levels, all Kimi usage windows, bundled Kokoro
   speech, playback position, interruption and the rendered halo.
5. Build and test, commit and push an annotated `1.5.4` tag. Upgrade the
   affected runtime on AerynOS with an idle check and rollback image.
   Preserve the workspace, home and CLI session. Verify the resumed agent,
   active tools, networking, GPU, display, sound and shared hub services.
   Do not install a worker on the droplet.

## Android thread access and file delivery

- Preserve agent tap → Talk and the chat bubble → default one-to-one
  thread. Add **Threads** to the roster and chat toolbar. List every hub
  thread in activity order with participants, type and unread count.
- Open the chosen thread ID directly. Keep Send, Steer, read receipts and
  attachments on that ID. Back returns to the list. Never replace a
  missing thread with a new DM during a send.
- Give the visible transcript its own message cursor. Keep it live during
  voice activity and after resume. Wait for the DM ID before binding.
  Show loading, empty and retry states. Share in-flight image downloads
  between preview and full-screen views and only cache completed files.
- On the USB phone verify both existing conversations, the generated
  astronaut image inline and enlarged, new attachment arrival without
  reopening chat, and byte equality between worker and Android cache.

## Verification record

- Found a server-side cause of blank chats. On a reused HTTPS connection,
  a live poll's `after` filter persisted into a later full history fetch.
  The same conversation returned 15, 0, 0 messages. Reset the decoded
  OmniNet query map in the build tree. The new `test_http_keepalive`
  failed before the fix and passes after it. The deployed sequence now
  returns 15, 0, 15. Source checkouts remain untouched.
- The USB phone showed all hub conversations. Verified both Threads buttons,
  Talk, the default chat bubble, inline viewing and full-screen zoom mode.
  Hive generated a 1254×1254 PNG with Codex. The phone's cached copy
  matched the worker via SHA-256. Sent a second request from the phone in
  the separate guest conversation. Its JPEG appeared in the same open
  thread within 13 seconds of Send and matched the original. Both device
  regression checks passed. No automatic upload from prose.
- The AerynOS supervisor resumed the saved Codex session with 54 HiveMind
  tools. Hive confirmed native search was visible. Checked worker startup,
  workspace access, network, GPU, Wayland and audio services. The hub
  remains the only HiveMind service on the droplet.
- 117 native tests passed locally. The one opt-in Podman networking test
  passed separately with systemd on AerynOS. Five web tests and ten
  Android unit tests passed. Android lint reported 0 errors, 113 warnings.
  The three CLI fixtures are model-free. Live generation used Codex.

- Removed DuckDuckGo and its build inputs. The old scraper returned an
  empty list when presented with a bot challenge. The dedicated SearXNG
  login returned 55 results in a direct test and Hive confirmed three
  through the broker. Anonymous search still requires authentication.
- The candidate workstation built and passed the desktop audio and halo
  tests and linked the Android ARM64 renderer. SDK staging is limited
  to build components and licenses. Gradle also passed the Android unit suite
  in the new image using an empty initial dependency cache.
- Deliver generated images to the originating thread with `attach_file`.
  Accept an explicit `sandbox:/workspace/` tool path after the usual file
  checks, reject escapes and inaccessible paths, and leave prose inert.
  Verify image bytes through the authenticated download used by clients.

- A live phone request exposed the missing Codex tool host. After repair
  Hive updated `/workspace/index.md`. Matching hashes confirmed the write
  on the host and container. A separate thread verified brain search and
  read by ID. Neither check sets a new ownership boundary.
- Phone checks covered name and avatar taps, long press, settings, chat,
  three and four Kimi limits, two Kokoro voices, pause, interruption and
  a real voice-screen playback. The normalized ring radius range rose
  from 6.83 to 18.88 using the same phrase. GTK tests covered pointer
  behavior, Back, message routing and a metered PipeWire test.
- The earlier CLI migration retained logins, preserved existing databases
  and flagged interrupted pre-v2 deliveries for review.

# Live agent stats for desktop and Android

## Implementation plan · 30 December 2026

1. Match the read-only MonkeyByte reference (`ui/StatusBar.cpp`,
   `ui/chat/ChatController.cpp` and Workbench app servers). Show the
   effective model, latest response tokens including input, cached input
   tokens, context occupancy where reported and remaining account windows.
   Mark estimated context. Use separate fields for context and allowances.
2. Read Codex `account/rateLimits/read` and live updates before thread
   filtering. Read Kimi `/api/v1/oauth/usage` and prefer its last step
   over cumulative turn counts. Use Icarus native stats without quotas.
   Bound optional reads, tolerate missing data and omit expired windows.
3. Send normalized, allowlisted stats on readiness and during active turns.
   Keep the latest snapshot in the worker for reconnect. Validate task
   ownership at the hub. Return it in `cli_status.usage` on existing
   roster reads. Keep private provider replies, credentials and account
   quotas out of message history. No database migration or new client API.
4. Add a GTK footer for the selected conversation, with agent identity
   for group threads, and compact Android strips on both the voice and text
   screens. Show local reset times and time remaining on hover or tap.
   Preserve the composer, Send, Steer, Stop and voice controls.
5. Exercise all three CLI fixtures, malformed and unavailable readings,
   expiry, routing and UI formatting. Run CTest, GTK UI regression, Android
   builds and device checks where authorized. Keep live rollout separate
   from local testing and do not initiate a model turn.

---

# HiveMind agent refactor — CLI app servers

**Implementation plan · 30 December 2026**
Source review at HiveMind `c7d727b` and Daedalus `7dff73b`. Implemented for local verification. See [operator notes](docs/cli-agents.md) for the supported runtime and rollout gates. Production deployment and live provider calls remain out of scope.

## Local delivery status

The eight protocol changes and the shared [AgentSession](hive-agent/src/cli/AgentSession.h)
interface are implemented. The supervisor, worker and hub passed a local
rootless Podman run with the three pinned CLIs, a disposable Ubuntu image and
loopback model fixtures. Each engine accepted guidance, kept Send queued,
rejected a late steer and resumed after container replacement. A separate
isolated test killed the hub after native acceptance and recovered the
reply without repeating the request. [Operator guide](docs/cli-agents.md)

Additional safeguards include loopback listener defaults, removal of vault
grants from child environments, separate personal and team memory tests,
and rejection of stale task IDs. The global user conversation and its
navigation, tools and relay are retired. The upgrade retains prior rows in
an offline table. Delivery and attachment routing follow the originating
thread even when the user is elsewhere.

The CLI-only implementation replaces the initial mixed-fleet proposal.
Use [agent settings](docs/cli-agents.md#agent-settings), the [worker protocol](docs/hive-worker.md)
and the [REST API](docs/api.md) for current contracts. Live rollout is separate.

## Decision

Keep `hive-agent` as the worker's long-lived process for each named teammate. Give it one child CLI server in the agent's real workspace. Codex, Kimi Code or Icarus owns model calls, reasoning, tool iteration, compaction and native history. HiveMind owns identity, durable work, communication, shared tools and the lifecycle of that child.

A user can ask a Codex teammate to consult an Icarus teammate, then hear the answer on Android. The first agent calls the existing `message_agent` tool through a local bridge. The hub queues the second agent's turn and routes its reply through the existing thread. Neither agent needs to know the other one's CLI or location.

[![HiveMind architecture showing the clients, hub, worker, agent supervisor, CLI server and private MCP tool relay](docs/hivemind-cli.svg)](docs/hivemind-cli.svg)

Follow blue arrows for a task, green for the reply and amber for a tool call and its result. [Open the full diagram](docs/hivemind-cli.svg).

**Repository boundary.** All changes belong in HiveMind. Daedalus, including MonkeyByte, Workbench and Icarus, is read-only reference material. Port small, licensed pieces with attribution where useful. Build and test HiveMind without a sibling checkout, symlinks, desktop dependencies or changes to any upstream CLI. Require only the selected CLI at runtime.

## Reference findings and driver design

MonkeyByte's `monkeybyte/src/monkeybyte/ui/chat/ChatController.cpp` selects a driver, opens a session and translates events. The reusable concepts live in `workbench/include/workbench/{AppSession,CliAgents}.h` and `workbench/src/{AppSession.cpp,KimiServer.cpp,DesktopMcp.h}`. Use the single-owner session lifecycle, bounded input, interrupt handling, workspace checks and local MCP pattern. Leave out GTK, desktop controls, the desktop vault, independent goal queues and OpenCode for this scope.

| Driver | Launch and open | Run, interrupt and recover |
|---|---|---|
| Codex | `codex app-server`, private stdio. Exchange `initialize` / `initialized`. Select a supported model, pass `cwd`, `developerInstructions` and explicit runtime policy to `thread/start`. Validate the returned workspace and sandbox. | `turn/start`, item events, `turn/completed`, `turn/interrupt`. Persist the thread ID after the first persisted turn. On restart use `thread/read` then `thread/resume`, verifying ID and cwd again. Distinguish an unused new thread from lost durable history. |
| Icarus | `icarus app-server`, private stdio, protocol 1. Initialize, check `model/list`, then `thread/start` with a configured local model, `systemPrompt`, `branch`, supported thinking and tool settings. | Same basic turn methods plus `icarus/stats`, `icarus/progress` and `icarus/catalog`. The server returns `workspace` as its thread ID. Restart with the same branch via `thread/start`. It does not implement Codex's read/resume pair. |
| Kimi Code | `kimi web --json --host 127.0.0.1 --port 0`. Validate the startup line, exact loopback origin, port, ephemeral bearer token and KAP version. Use OmniNet against `/api/v1`, with redirects and proxies off. Never publish this port. | Create a session with `workspace_root` and `agent_config`, or verify saved ID, cwd and idle state. Record the last turn ordinal, submit a unique prompt ID, use `:wait` and page through main-agent turns. Emit only new text per item. Cancel with `:cancel` and confirm outcome. |

**Two compatibility checks come first.**

1. In `icarus/src/app_server.cpp`, a named branch must already exist and start with `fork-`. The default path is shared by every process using the same cwd. In a disposable workspace, pre-create a distinct valid `.daedalus/daedalus-fork-hive-<id>/` for each agent, pass its `fork-hive-<id>` branch and prove restart and simultaneous use. Use a stable, validated ID and reject unsafe paths or unexpected existing ownership. Prefer a private per-container mount for this state. A namespace in a writable shared directory alone does not protect data from peers. Never fall back to the default branch.
2. Kimi's local session schema supports a profile at creation and has no direct `systemPrompt` field. Test an agent-specific [Kimi profile](https://www.kimi.com/code/docs/en/kimi-code-cli/customization/agents) in a private `KIMI_CODE_HOME` with the standard prompt plus HiveMind instructions. Verify template expansion, profile precedence and resume behavior. If the CLI cannot retain the mandatory instructions, mark that version unsupported. Never write a role into a shared workspace instruction file.

**Evidence.** In isolated temporary homes, Codex 0.180.0 and Icarus 1.16.11 answered `initialize`. Kimi Code 2.11.1 reported KAP 1.0.0. I inspected Codex's generated v2 schemas and Kimi's local `/openapi.json` and `/api/v1/kap.md`. These probes did not run model turns or verify deployed images. Use the [Codex server protocol](https://developers.openai.com/codex/app-server/) and [Kimi CLI reference](https://www.kimi.com/code/docs/en/kimi-code-cli/reference/kimi-command) alongside pinned binary schemas. Kimi's guide marks the older prompt POST used by Workbench deprecated. Prefer capability-checked PUT with prompt ID and test both acknowledgement shapes.

## Which features should stay in HiveMind?

**Keep useful capabilities available and select one provider per feature per agent.** Give each CLI a tested default profile. Let administrators override it for an individual teammate, even when two teammates on the same worker use the same CLI. The worker reports installed versions and actual runtime capabilities. A missing feature on a particular rig must be visible before a switch.

### Memory research

| CLI | What survives a restart | Implication for HiveMind |
|---|---|---|
| Codex | A saved thread can resume. [Codex memories](https://developers.openai.com/codex/config-reference/) can also generate and recall information across sessions. The installed CLI's `features list` showed `memories` as stable and **off** in a clean home. | Inspect the effective settings. Native memories are optional and tied to that profile. Disable generation and recall in the managed profile when HiveMind owns explicit notes. Do not assume the flag is the same on all rigs. |
| Kimi Code | [Sessions and context](https://www.kimi.com/code/docs/en/kimi-code-cli/guides/sessions.html) describes saved conversations and compaction. [Data locations](https://www.kimi.com/code/docs/en/kimi-code-cli/configuration/data-locations.html) also documents persistent instructions and skills. I could not verify a separate automatic cross-session fact store in 2.11.1. | Resume by saved ID. Keep HiveMind notes available for preferences that must survive a new session or engine change. Do not present compaction as long-term memory. |
| Icarus | The reference engine registers `remember`, `memories`, `forget`, `memory_stats`, a **second brain** and a **vault** in `daedalus/src/tools/ToolFactory.cpp`. Per-branch session memory and history are distinct. The app server's desktop MCP mode disables native brain, vault and web tools. | Check the actual `icarus/catalog`. Native personal memory is a viable choice for an Icarus-only agent. Its own knowledge directory and vault do not implement HiveMind's fleet-wide grants or automatically point at this worker's notes. See `icarus/docs/{app-server,cli}.md`. |

A saved conversation answers “what were we doing?” Personal notes answer “what should I remember next time, even after changing CLI?” The shared brain answers “what should teammates know?” Keep these operations independent. Clearing a chat thread must never erase personal notes or team knowledge.

### Implemented defaults and switches

CLI engines own model calls, compaction, native history and tool iteration.
HiveMind owns communication, attachments, addressed shares, routines and
triggers. The roster stores feature preferences under `cli.features`.
All six switches default to `auto`. Web search uses the native provider
on Codex and Kimi Code, and HiveMind SearXNG on Icarus. The remaining
switches default to `hive`. Each supports `off`. Explicit overrides win.
Keep `web_fetch`, brain search and skill discovery independent of web
search. Test the actual tool catalog on launch and resume. HiveMind
offers only `searxng_search` when it supplies the web search provider.

| Integration | Native override |
|---|---|
| Personal notes | Codex and Icarus |
| Shared brain | None |
| Web search | Codex and Kimi Code |
| Skills | Codex, Icarus and Kimi Code |
| Browser and granted secrets | None |

The selected provider controls tool registration. Native model accounts
remain separate from team secrets. Raw grant reads and credential creation
are excluded from the CLI bridge. The supervisor retains managed background
jobs, service sharing and assigned MCP servers.

Disabling an MCP tool only removes that interface. It cannot prevent a shell from reading shared files. Distinguish hiding a tool from preventing native state writes. For example, verify Icarus automatic memory injection separately from `disabledTools`. If full suppression cannot be guaranteed, mark that combination unavailable and explain why. Never use a destructive clear-memory option to implement Off. Treat native history as sensitive even with personal notes disabled.

## Protocol contract for the refactor

Keep REST, the authenticated worker WebSocket and the agent's NDJSON pipes. MCP stays local to the agent. These eight changes apply to the new CLI path.

1. **Version negotiation.** Require worker protocol 2 at hello and welcome. Verify the matching supervisor profile before dispatch.
2. **Task acknowledgements.** Distinguish received, started and completed. Record progress against every joined delivery. Acknowledge a terminal result only after processing it.
3. **Persistent task IDs.** Generate a UUID before transmission, claim the joined set atomically and deduplicate by task across reconnects. Never blindly replay a submitted prompt.
4. **Stream recovery.** Number text deltas per task. Ignore duplicates, request a snapshot on a gap and recover the bounded public snapshot on reconnect. Reconcile with the authoritative final result.
5. **Capability discovery.** Report supported engines, protocol, runtime readiness, available models and feature choices. A worker declaration alone cannot prove sign-in inside an agent.
6. **Structured errors.** Return a stable error code and safe message. Distinguish authentication, rate limits, model selection, incompatible protocol, unavailable tools, connection loss, cancellation and uncertain submission.
7. **Targeted cancellation.** Match the dispatch ID and current native turn. Ignore stale cancels. Preserve the hub's partial reply and cancellation watchdog.
8. **Credential-safe logs.** Log allowlisted operation metadata only. Exclude raw frames, provider keys, grants, login data, tool payloads and CLI stderr.

Use a common C++23 `AgentSession` interface with `start()`, `capabilities()`, `list_models()`, `open_session()`, `resume_session()`, `send_message()`, `steer()`, `interrupt()`, `get_usage()` and `shutdown()`. Drivers translate native protocols and normalize events. The supervisor owns exactly one active turn. Protocol tests must cover v1 compatibility, duplicate and lost events, restart, stale cancellation, and synthetic secret markers.

### Thread-only replies

Remove the global inbox, its relay, snapshots, prompt hints, tools, client navigation and startup creation. Archive historical rows during the schema upgrade outside all chat queries. Resolve normal output, file attachments, cancellation and background completion against the original turn and thread, regardless of the active client view. Preserve addressed teammate deliveries. Unknown recipients return a tool error. Never redirect them to a human or broadcast them.

### Live guidance on an active turn

Keep **Send** on the durable queue. Add **Steer** alongside Send to the GTK and Android text composers and both voice capture controls. Select the target in a multi-agent thread. The dashboard currently has no chat composer. Steering is text guidance for the current turn only. A client supplies the exact live task ID from activity. The hub verifies thread and worker ownership and forwards a unique control ID. Codex and Icarus use `turn/steer` with `expectedTurnId`. Kimi uses the active session’s `/steer`. Extend `AgentSession` with `steer()`. Store the raw guidance in chat only on acceptance. Never enqueue it, retry on another turn or convert it to cancellation. Report stale, busy, rejected and uncertain outcomes. Test each driver with live and stale task IDs.

## Agent implementation

### 1. Keep the worker protocol and isolate the child

Extract the NDJSON reader, serialized writer, task queue and tool callbacks from `hive-agent/src/main.cpp`. Add the common `src/cli/AgentSession.h` interface described above. Share a stdio transport between Codex and Icarus. Give Kimi a separate OmniNet transport. Keep the child alive between turns, reopening it at an idle boundary when its effective configuration changes.

* Launch an administrator-installed absolute executable with argv, the verified workspace as process cwd and the same cwd in the session request. Never resolve commands from a writable workspace. Keep a private home per agent, close inherited descriptors, continuously drain stdout and stderr, and bound frames, queues, startup, cancellation and shutdown. Isolate the process group and reap it on stop, EOF or crash. Preserve long-running work under the existing hub watchdog policy.
* Keep stdin responsive while the owner thread runs one turn. Capture immutable task ID, thread ID, text, roster, attachment references and settings revision together. A queued frame must never replace the live task's tool context. Preserve the existing task text byte-for-byte and append only separately supplied attachment paths once.
* Bind the active Hive task to the child generation, native session ID, acknowledged turn or prompt ID and item IDs. Ignore stale events. Turn setup and unsupported requests must return clear errors. Choose tested unattended modes within the configured runtime, verify the effective policy on resume, and reject unexpected interactive requests promptly. Preserve worker opt-in, host warnings and existing runtime limits.

| Child observation | Agent stdout → worker WS | Handling |
|---|---|---|
| Ready or state change | `ready`, `status` → fleet state | Expose missing binary, login, invalid model or incompatible protocol distinctly. Never advertise a failed CLI as ready. |
| Assistant text | `delta` → `task_delta` | Emit append-only public text. Filter private reasoning and raw tool output. Reconcile item snapshots with prior deltas, including Kimi polls and Codex completed items. |
| Tool activity, wait, usage | `progress` → `task_progress`, optional final `stats` | Keep existing safe detail fields. Map only known measurements with matching semantics. Unknown usage stays absent. |
| File attached | `attachment` → `task_attachment` | Preserve immediate promotion and the final sweep of leftovers. Interrupted turns must retain files already posted. |
| Success, failure, interrupt or child exit | `message` → `task_result` | Emit exactly one terminal event per live task with original IDs, body, error and background count. Keep Fleet's unanswered-task fallback if the supervisor itself dies. |

Adapt `ReplyAccumulator` tests to prefer the final assistant item, fall back to the final text segment for delta-only engines and preserve intentional user-facing outputs. Exclude tool narration from the stored answer. Preserve silent fan-in endings and attachment-only turns. Test partial speech on Android because spoken text cannot be retracted.

### 2. Serve Hive tools through a private MCP relay

Add a headless relay mode to the same binary. The CLI launches it as a stdio MCP server. It forwards tool discovery and calls over a private per-session Unix socket to the running supervisor. The supervisor owns tool state and uses existing worker NDJSON request IDs and replies. It exposes no hub key, public listener or direct database access to the CLI.

* Configure Codex's session MCP entry and Kimi's isolated `mcp.json`. For Icarus v1, implement the existing parent executable contract in HiveMind, including `--desktop-mcp` and the validated `/tmp/monkeybyte-mcp-XXXXXX/rpc` socket layout. Its `hostTools` allowlist cannot carry arbitrary Hive tools. Verify namespaced tool discovery before the first prompt. Account for native web tools disabled by this mode.
* Convert existing function definitions to MCP schemas. Restrict socket permissions, check peer identity, validate arguments, correlate calls to the active task and reject late calls after cancellation. Keep discovery available while idle. Handle tool requests concurrently with the CLI reader so a blocking hub response cannot deadlock cancellation.
* Reuse the message, share, routine, trigger and secret bridges in `main.cpp`. Preserve `message_agent` delivery IDs, status and marks, roster snapshots, grants, sender/target checks and path confinement. Retain `McpSeed` reconciliation for hub and local entries. Avoid launching one assigned server twice. Preserve live skill discovery, priority, read-only sources and writable workspace skills.
* Keep `BackgroundProcessManager` for managed jobs. Report `background_state`, `background_done` with origin and remaining count, and final `background_active`. Route completion nudges through the hub. Disable overlapping native automation where possible. Never translate `icarus/pending` or a native goal into an untracked turn. Require an explicit integration for native jobs before counting them toward idle. Keep the idle check after queue draining and the nudge turn.

### 3. Make engine selection explicit

* Require `cli.engine`, support `model` and `effort`, and validate `approval`, `sandbox` and `features` per engine. Keep host placement, Podman memory and GPU selection independent.
* Advertise versioned CLI support in worker `hello.caps`. Probe executable, protocol, sign-in, model, effort and MCP readiness **inside the selected runtime**. The worker host's PATH cannot establish container availability. Return sanitized capabilities and failure reasons, never credentials. Reject incompatible placement on create, edit, reconnect and migration, including old images on upgraded workers.
* Propagate the full profile through spawn, worker equality checks and runtime startup. Defer changes until the active turn finishes. Reject tasks carrying provider configuration.
* Edit profiles on GTK, Android and the web. The CLI supplies its model catalog and supported reasoning levels. Keep native logins local to each agent.

### 4. Protect secrets and instructions

**Credential-safe diagnostics.** Before this change the worker dumped non-exec frames after masking only `llm.api_key` in `hive-worker/src/main.cpp`. The same path could print `agent_spawn.secret_env`, task text and roster data. Replace frame dumps with allowlisted identifiers, operation, duration and error category. Apply this to stderr, MCP, crash diagnostics and Kimi startup. Test with synthetic markers. Check existing log exposure operationally without printing values.

Keep CLI authentication in the agent's private profile. Use native Codex/Kimi sign-in and provision Icarus's local provider settings per runtime. Keep worker enrollment keys, hub API keys and other agents' profiles out of the child. Filter `HIVE_SECRET_*` from inherited CLI and relay environments. Use the existing grant broker for explicitly scoped operations such as browser fill. Preserve deferred grant refresh after a tool response.

Review raw `secrets_get` results and create payloads before exposing them to a CLI that records MCP inputs and outputs. Prefer broker-side use by name with a status receipt. Retain the legacy operation for compatibility, mark it unsupported on any CLI path that cannot avoid disclosure, and document the difference before migration. An environment filter cannot isolate a same-user process with sudo. Keep the existing runtime trust warnings.

Extract a CLI instruction composer from `SystemPromptBuilder`. Preserve the role, runtime facts, thread etiquette, attachments and workspace guidance. Always insert the existing B1 **External Content and Secrets** section byte-for-byte before volatile notes. Remove obsolete internal loop and `set_status` instructions. Update model-ownership wording. Verify effective instructions on first open, resume and compaction. Never promote incoming messages, tool results or old transcripts to privileged instructions.

### 5. Preserve continuity and improve recovery

1. Key session metadata by stable agent ID, engine, runtime profile and canonical workspace. Keep one active conversation per teammate across hub threads as today. Persist native ID or branch, configuration revision and last confirmed turn atomically in private state. A rename must preserve identity. Enforce one writer per agent across restarts. Never select the most recent conversation by cwd.
2. Drain active work before switching. Back up existing state, keep the original history untouched, and expose existing explicit notes through the selected provider. Start a new CLI history with a bounded, sanitized handoff from recent relevant messages where needed. Label it as past context. Never replay old commands, raw tool results or full histories. Switching back resumes only that engine's validated session.
3. Add a durable, globally unique dispatch ID for CLI turns. CLI tasks use `cli-<UUID>`. Use a shared ID for the joined set, persisted before sending, and record receipt, submission and terminal status. Correlate cancel with the exact task on capable workers. Reconcile results with existing hub restart recovery and cancellation tombstones. Deduplicate terminal results by dispatch ID before posting, including the orphan-reply path. A disconnect after submission is an uncertain outcome. Recover a confirmed result once or surface the interruption. Never resubmit automatically or switch engines mid-turn.
4. On cancellation, interrupt the active native turn, continue draining and wait for a bounded acknowledgement. Terminate and reap an unresponsive child before accepting fresh work. Leave partial posting to the hub. Distinguish a cancelled turn from a healthy long-running turn.
5. Transfer only explicit notes on migration. Check target readiness before cleanup and keep private CLI data on the original worker.

## Live checks after an authorized rollout

* Smoke-test each pinned CLI with a configured test account in the actual runtime. Check GTK and Android text, spoken partials, interruption, media and unread counts, plus web roster editing. Exercise queued bursts, fan-in limits, background completion before idle, reconnection, host/container migration and rollback.
* Update `docs/design.md`, `docs/hive-worker.md`, `docs/api.md`, runtime and client guides, operator instructions and `AGENTS.md` as each behavior ships.

**Baseline for this plan.** The unmodified C++ project built in a separate Ninja build directory. All 28 selected existing tests passed, including vault, secrets, shared brain, migration, queue and cancellation coverage. Live model turns and the proposed adapters remain implementation work.
