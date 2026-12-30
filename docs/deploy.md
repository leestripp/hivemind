# Deploying HiveMind

For Lee’s machines use [the DigitalOcean and AerynOS runbook](aerynos-deployment.md).
The shared droplet hosts the hub only. The native worker and single container
belong on AerynOS. The rest of this guide covers general installations.

Start with one hub, one worker and one containerized teammate. The worker
can run on a separate Linux machine or alongside the hub. The hub needs
Podman only if the host also runs a worker. See the [local walkthrough](../README.md)
before changing a live installation.

## Network layout

| Caller | Public endpoint | HAProxy backend |
|---|---|---|
| Desktop, Android, web console | `https://hub.example.com` | HTTP `127.0.0.1:8421` |
| Remote worker | `wss://hub.example.com/api/workers/channel` | WebSocket `127.0.0.1:8423` |
| Co-hosted worker | Local connection | `ws://127.0.0.1:8423` directly |

Use the origin alone for `hive-worker --server`. The worker supplies the
channel path. The HTTP listener defaults to loopback and accepts `--bind`
and `--port`. The worker listener uses `worker_ws_bind` and `worker_ws_port`
in the hub's `~/.local/share/hivemind/server.json`.

The [HAProxy sample](../haproxy/README.md) uses HTTP/1.1 Upgrade and long
tunnel timeouts. Its default HTTPS backend is HiveMind. On a shared domain,
scope both routes to the HiveMind hostname and preserve existing site,
search, certificate and renewal rules. Keep backend ports private.

## Hub service

1. Build `hive-server` and stage `web/dist/` relative to its working directory.
   The [server template](../hive-server/deploy/hive-server.service) is a
   system unit running as `hivemind`. Adjust paths for the installation.
2. Run initial setup under the service identity so enrollment and the service
   use the same databases. Save the first-run master key privately. Check
   `GET /api/health` locally and use a bearer key for authenticated requests.
3. Run `hive-server enroll-worker rig` as that user and transfer the one-time
   enrollment key securely to the worker. Give clients their own hub keys.

## Worker service

Use the [worker account and user unit](hive-worker.md#standard-service-account).
Check rootless Podman, subordinate UID/GID ranges and the persistent workspace.
Build `hive-worker` and `hive-agent` together for protocol 2. The
[worker template](../hive-server/deploy/hive-worker.service) expects a URL,
worker name and private `--key-file` path. Keep the
[separate systemd scope](hive-worker.md#keeping-the-agent-network-alive)
for Podman starts and restarts.

For a checkout-free installation, set the working directory to a staged
runtime root with the relevant files below. Point each unit's executable
path at its installed binary.

```text
web/dist/                         hub dashboard
hive-server/data/                 worker image recipes and helper scripts
hive-server/data/cli-bin/         verified CLI executables only
hive-agent/skills/                built-in skill payload
build/hive-agent/hive-agent       default image build input
```

Follow [CLI setup](cli-agents.md#operator-setup) to stage executables,
build the base image as the worker user and authenticate inside the runtime.
Refresh any `:browser` or `:gpu` derivatives. A running container retains its
old image. Drain work before replacing it. Host execution requires
[separate provisioning](host-agents.md).

## Upgrades and rollback

1. Take consistent backups of hub SQLite data and keys, including vault,
   uploads and `server.json` under `~/.local/share/hivemind/`.
   Include any custom workspace. On workers protect `~/.local/share/hive-worker/`,
   CLI homes, host accounts and `~/.local/state/hive-worker/replies/`.
   Keep matching binaries and images. Verify that the backups are usable.
2. Drain active work. Upgrade hub, workers, supervisors and clients together.
   Configure missing CLI profiles before starting those agents. An interrupted
   pre-v2 dispatch is recorded as `outcome_unknown`. Inspect the workspace
   before retrying it.
   Upgrading retires the former global conversation into
   `threads.db` table `retired_messages`. It is absent from chat and tools.
3. Check a single disposable CLI teammate first. Confirm protocol 2, engine
   and profile readiness, Send, Steer, Stop, attachments, source-thread
   replies and reconnect recovery. Inspect delivery state before retrying.
   Local fixtures cover the protocol. Real accounts and quota need a separate
   live check.
4. Switch profiles only while idle. For cross-worker moves use the
   [migration API](api.md#cli-profile-and-migration). Keep the source intact.
   To switch back, select the previous CLI profile. Engine changes do not convert history or reverse schema
   changes. A database rollback needs the corresponding backup and binaries.

## Host TCP grant rollout / rollback

The per-agent `host_tcp_ports` feature needs the new hub AND worker binaries;
the GTK/web controls alone are not a rollout. The hub schema addition is
additive (`agents.host_tcp_ports TEXT NOT NULL DEFAULT '[]'`) and existing
rows remain empty/default-deny. Use the disposable proof in
[containers.md](containers.md#disposable-integration-proof) on each Podman rig
before deployment; it must not be retargeted at production agents.

No image rebuild is required for a grant-only edit. Worker network-policy
drift recreates just that agent's container, preserving its current image and
pins. Rolling back to an older worker fails closed: it ignores the new pin and
uses default pasta on any subsequent recreation, revoking host-loopback TCP
access rather than retaining an unrecognized policy. Restore the paired
hub/worker version to manage grants again.
