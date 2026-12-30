# Containers — the agent's home

See [CLI agent runtime](cli-agents.md) for the v2 protocol, roster editor,
image preparation and session recovery.

A rootless Podman container runs the supervisor and its selected CLI as
`hive`. The worker uses `--userns=keep-id` so generated files on the
host belong to the worker account. The long-lived container idles between
execs. Restarting the supervisor leaves the two persistent mounts intact.

| Mount | Purpose |
|---|---|
| `/workspace` | Shared project files, `.agents/skills/`, `second-brain/`, `.hive-agent/<Name>/` and Icarus branches |
| `/home/hive` | Per-agent CLI account, session metadata, private skills and browser profile |

The worker injects identity, role, profile and granted secrets at spawn.
CLI provider credentials belong to the runtime account. Legacy dispatch
uses the hub's provider registry. The supervisor uses NDJSON on stdio
for tasks, acknowledgements, progress, steering, cancellation and results.

## MCP self-service (Phase 71)

Agents manage their OWN MCP servers at runtime — no hub involvement:
`mcp_list` / `mcp_add` / `mcp_enable` / `mcp_disable` / `mcp_remove`.
Registrations persist in `.hive-agent/<Name>/hive-agent.db` under the
workspace by default (`mcp_servers` table) with an `origin` column: `hub` rows come from the roster
(`mcp_servers` agent field, seeded at boot and hub-authoritative —
read-only to the agent); `local` rows are agent self-service and
survive re-seeds and container recreations. The boot seed
(`core/McpSeed.cpp`, fed by `HIVEMIND_MCP_SERVERS`, ALWAYS emitted by
the worker even when empty) manages only `origin='hub'` rows.
The supervisor updates registrations immediately. A native client can
cache its tool list until the session reconnects.
A built-in `mcp-self-service` skill (image-baked
at `/usr/local/share/hive-agent/skills`, before the workspace in `skills_dirs`)
teaches the install → register → verify → document loop.

## Lifecycle

The worker creates containers on agent spawn (`agent_spawn` op), starts/
stops them on demand, restarts crashed agents, and reaps containers when
an agent is deleted from the roster. The hub never talks to podman.

## Images and networking

Build `localhost/hive-agent:latest` using [the CLI setup steps](cli-agents.md#operator-setup).
It includes the browser stack and the chosen staged executables. Both
`:browser` (screen alias) and `:gpu` (ROCm and Blender) derive from that
base. Rebuild affected tags after changing the supervisor or CLI payload.
Inspect the effective image and account inside the actual container when
a roster entry reports startup failure. Replacing a container discards
changes outside the persistent mounts.

The worker selects rootless Podman with pasta for each managed container.
For connection errors, check DNS and the configured endpoint from the
affected runtime. Compare other containers before diagnosing a worker-wide
failure. Every 60 seconds the worker probes DNS using `getent hosts github.com`.
After three consecutive failures it can recycle an idle container. Keep
this external probe in mind on deliberately offline rigs.

### Selected host-loopback TCP services

The roster's `host_tcp_ports` array is the per-container outbound
allowlist for TCP services listening on the worker's own loopback (for
example a local ChimpFlow, ComfyUI or OzMail port). Empty is the default
and denies this path. The worker, not the caller, renders native Podman
networking:

```sh
podman inspect -f '{{.HostConfig.NetworkMode}} {{json .Config.CreateCommand}}' hive-<agent-id>
# HostConfig says "pasta" in both cases; CreateCommand records either
# --network=pasta or --network=pasta:-T,8090,-T,8765
```

This is not LAN publishing, host networking, UDP/DNS access, or a secret
store. Services still need their own authentication. Grant only ports
whose service exposure is appropriate for that agent.

The desired array is pinned under the worker state directory so exec,
crash recovery and screen-session recreation retain it. A desired/effective
mismatch (base mode plus the retained create-command `-T` options) causes a
controlled `podman rm` + `create` + `start`; home and
workspace mounts, image/screen/GPU pins, resource limits, service-port
mappings and the apex host route are preserved. Unchanged spawns leave the
container alone. Unknown custom `NetworkMode` values stop the operation
with an error rather than being discarded. Editing or revoking grants is
blocked while the agent is mid-turn or its worker is offline.

## On-demand desktop (Phase 36)

The worker starts Xvfb, x11vnc, websockify/noVNC and Chromium on demand.
Screen start can recreate the container if the required image or loopback
port mapping differs. The worker stops a viewerless screen after
`HIVEMIND_SCREEN_IDLE_MIN` (default 15). See [computer use](computer-use.md)
for lifecycle, image pins and browser access.

### Disposable integration proof

`hive-worker/tests/test_host_ports_live.py` drives the real worker lifecycle
against a unique `hive-host-port-test-*` container. It starts two temporary
host-loopback HTTP servers and verifies default deny, selected allow, a denied
port, unchanged-container reconciliation, persisted pins across driver
processes, stop/start, revocation, image preservation, and foreign-network
fail-closed behavior. Its `finally` block removes the test container and state.

Run only on a rig where `localhost/hive-agent:latest` already exists:

```sh
cmake --build build --target test_host_ports_live
python3 hive-worker/tests/test_host_ports_live.py   build/hive-worker/tests/test_host_ports_live
```

`HIVE_WORKER_DIR` isolates worker pins/workspace/mount state without changing
Podman's own `HOME` or image store. Normal CTest invokes the driver with no
arguments and skips it; this proof is never an implicit production-fleet test.
