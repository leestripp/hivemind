# HiveMind deployment on Lee's machines

[Deployment skill](../hive-server/deploy/skills/hivemind-deploy/SKILL.md) · [Portable setup](deploy.md) · [CLI profiles](cli-agents.md)

For a full rollout, remind Lee to connect and unlock the phone over USB
unless it is already available. Install only when deployment was requested.

**Live installation, 2026-12-30.** The hub runs under `hivemind` on the
droplet from `/opt/hivemind/current`. The initial release is `20261230-cli`.
Lee's native `aerynos` worker runs one rootless GPU teammate, `Hive`,
using Codex. Both clients use `https://leestrippai.com`. The private
pre-cutover HAProxy backup is under `/root/backups/hivemind-edge-20261230`.
Make a fresh backup before subsequent edits.

## 1. Recheck both machines

Run from `/workspace/projects/AI/Hive-Mind` inside the development environment.

```sh
git status --short
bash hive-server/deploy/preflight.sh
```

[Preflight](../hive-server/deploy/preflight.sh) supports `hub` and `worker`
individually. It uses existing SSH trust. Review listener ownership, HAProxy
ACL ordering, certificate names, renewals and firewall rules privately.
Verify actual routes and health externally as well as on the host.

| Target | Pre-cutover baseline |
|---|---|
| `root@leestrippai.com` | DigitalOcean Ubuntu 26.04 x86_64. HAProxy serves both `leestrippai.com` and `monkeybytegames.com` on 443. Both roots returned 200. |
| Games and downloads | `monkey-games` on loopback 8765, `monkey-downloads` on 8766 under `/downloads/`, `monkey-stats` on 8767 and the proxy log socket. |
| Search | Authenticated SearXNG on TLS 8443 to loopback 8888. Anonymous access returned 401. |
| Certificates | Keep both hostnames, port 80 redirects, games ACME routing, deployment hooks and renewal timer. |
| `lee@localhost` | AerynOS, user lingering enabled, rootless Podman with crun, Btrfs `/workspace`, AMD render and compute nodes. Preserve `cpp-dev-init`, `chimpflow` and `osmail-server`. |

### Live HAProxy routes

Lee chose to split the two existing hostnames on standard TLS port 443.
Both already point to the droplet and have certificates. Keep DNS, both
certificates, renewal hooks and firewall ports as they are. The audit
above records the state before cutover.

| Original request | Destination |
|---|---|
| `https://leestrippai.com` | HiveMind dashboard, REST, files and screen routes on `127.0.0.1:8421` |
| `wss://leestrippai.com/api/workers/channel` | HiveMind worker WebSocket on `127.0.0.1:8423` |
| `https://monkeybytegames.com/downloads/…` | Existing downloads on `127.0.0.1:8766` |
| Other `https://monkeybytegames.com` requests | Existing games site and APIs on `127.0.0.1:8765` |
| `https://leestrippai.com:8443` | Existing authenticated SearXNG listener to `127.0.0.1:8888` |

Match the original HTTP Host, including an optional explicit `:443`,
before any rewrite. The old frontend unconditionally set Host to
`leestrippai.com`. Remove that global rewrite or scope any required
legacy rewrite to the games backend. Route the exact worker path on the
HiveMind hostname first. Scope downloads, game API filters, stats logging
and game-specific response headers to the games hostname. Reject unknown
hosts. Preserve existing HTTP redirects and ACME challenge handling.
Keep both backend ports private and preserve the WebSocket upgrade.

Before cutover check for game clients or download links hardcoded to
`leestrippai.com`. After cutover verify `GET https://leestrippai.com/api/health`
returns `{"status":"ok","service":"hivemind"}` and the dashboard loads.
Confirm the games domain still serves its original site, downloads and
game APIs and cannot route to HiveMind. A 200 on both roots alone cannot
verify the split. Only then use client keys or worker credentials.

## 2. Build and stage a release

Use an isolated build directory and test home. Do not change the sibling
Daedalus repository. Review what will be copied before transferring anything.

```sh
cmake -S . -B build-deploy -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DOMNINET_LOCAL=/workspace/projects/Custom_Libraries/OmniNet \
  -DOMNINET_AUTO_UPDATE=OFF -DHIVEMIND_BUILD_CLIENT=ON -DHIVEMIND_BUILD_SERVER=ON
cmake --build build-deploy --parallel 4
ctest --test-dir build-deploy --output-on-failure --no-tests=error
node --test web/tests/*.mjs
(cd hive-android && ./gradlew --offline :app:assembleDebug :app:testDebugUnitTest)
```

Use the [local test matrix](cli-agents.md#local-verification) and desktop
UI regression targets. Report opt-in skips and Android `NO-SOURCE` honestly.
Verify artifact hashes and runtime dependencies. Keep a backup of existing
artifacts and settings. Keep native logins, signing keys and workspace
contents out of image stages and release bundles.

## 3. Hub only on DigitalOcean

1. Administer via `ssh root@leestrippai.com`. Check for old data, units,
   users, backups and port conflicts. Preserve any existing installation.
   Run HiveMind under a dedicated unprivileged service user with a persistent
   home. At audit the `hivemind` account was absent.
2. Stage only `build-deploy/hive-server/hive-server`, `web/dist/` and any
   required hub data files. Adapt [the system unit](../hive-server/deploy/hive-server.service)
   to point at the versioned hub release and its working directory.
   Keep data and keys outside the release. Protect first-run key output
   from logs and transcripts. Initialize and enroll under the same service
   identity. Never install or enroll a droplet worker.
3. Verify local `GET /api/health`, dashboard assets, rejection of unauthenticated
   API requests and both loopback binds. On upgrades verify the current hub owns both ports.
   Route the chosen TLS origin to HTTP `127.0.0.1:8421` and the exact
   `/api/workers/channel` WebSocket path to `127.0.0.1:8423`. Keep HTTP/1.1
   Upgrade and a long tunnel timeout. Leave the backend ports private.
4. Save the live config privately. Validate the candidate via
   `haproxy -c -f <candidate>`, review its diff and reload only after validation.
   Check TLS, hub health, static assets, authenticated API and WebSocket
   negotiation. Recheck the games domain, a known download, stats,
   search authentication and renewal handling. On regression restore
   the saved config, validate and reload before proceeding.
5. Enroll `aerynos` once with `hive-server enroll-worker aerynos` under
   the hub account. Store the one-time worker credential separately from
   client keys. Verify the identity of any existing enrollment before reuse.

### API keys and worker enrollment

1. Preserve `/home/hivemind/.local/share/hivemind/auth.db`. Lee requested
   reuse of the saved desktop API key as master admin. Its hash was imported
   before first boot and authenticated over HTTPS. Preserve the separate
   vault record `hivemind/hub-api`. Never print or compare raw keys in logs.
2. Only for an explicitly authorized fresh install with **no existing keys**,
   pipe the saved `hm_` key via protected stdin to `hive-server import-master-key`
   under the service account with its correct `HOME` while the service is
   stopped. [AuthStore](../hive-server/src/AuthStore.cpp) rejects populated
   stores. Without an import the first launch of an empty store issues a
   new key once. Capture that privately before starting a logging service.
3. Verify TLS, `/api/health` and an anonymous 401 on `/api/agents`. Use
   `POST /api/keys` for separate devices. The Motorola uses a dedicated
   `agent` key. Never copy the desktop master to the phone or agent.

4. Configure and verify each client separately. Check the roster and
   relevant permissions. Use `POST /api/keys/:id/revoke` for superseded
   keys present in the active store only after replacements work. Do not
   delete old vault entries as part of setup.
5. The worker uses its own `hmwk_` enrollment from step 5 of the hub
   setup above. CLI model sign-ins and the agent secrets vault are also
   independent of client keys.

## 4. Native AerynOS worker and one container

Apply this site-specific setup via `ssh lee@localhost`. The generic worker
guide uses a dedicated account for headless rigs. Here Lee's user owns
rootless Podman and the graphical session. Keep host-agent mode disabled.
The worker manages the agent container itself. Avoid a second container
manager or a second user service creating the same agent.

- Install the tested Linux worker under `~/.local/bin/hive-worker`. Check
  dependencies with `ldd` on the host. The audited debug build resolved
  locally. Verify the exact release again. Stage the image build context
  privately outside the shared drive with only the relevant runtime files.
- The host Btrfs mount `/workspace` is reached via a symlink at
  `~/.local/share/hive-worker/workspace`. Only create it if absent.
  Never cover, recursively chown or relabel the drive. Podman bind-mounts
  this path as `/workspace`. The worker unit checks both `mountpoint`
  and directory identity before starting.
- Install [the AerynOS units and socket helper](../hive-server/deploy/aerynos/)
  under `~/.config/systemd/user/` and `~/.local/bin/` respectively.
  The private runtime build context is `~/.local/share/hive-worker/runtime`.
  Use `--key-file %h/.config/hivemind/worker.key` with one enrollment
  key, mode 0600. Keep user lingering, `KillMode=mixed` and
  `HIVE_PODMAN_SYSTEMD_SCOPE=1`. The [Podman scope](hive-worker.md#keeping-the-agent-network-alive)
  keeps pasta and conmon alive across service restarts.
  Run `systemctl --user daemon-reload` then
  `systemctl --user enable --now hive-desktop-sockets.timer hive-worker.service`.
  Check boot enablement and activity for both units.
- Stage the selected [CLI executables](cli-agents.md#operator-setup).
  Include `codex-code-mode-host` alongside `codex` and the matching `rg`
  in the worker build context, base image and GPU image. Use
  `--build-arg AGENT_BINARY=build-deploy/hive-agent/hive-agent` when building
  from this checkout. Build `localhost/hive-agent:latest` as Lee with the
  matching `HIVE_UID`. Build `localhost/hive-agent:workstation` from
  `hive-server/data/Containerfile.hive-agent-workstation` with the same root context.
  Add the [Android layer](#android-build-tools-on-aerynos) to the GPU candidate
  before switching the worker's `localhost/hive-agent:gpu` tag.
  Register one teammate on `aerynos` with `type: "gpu"`, `host_agent: false`
  and `cli.engine` set to `codex`. Configure the account as `hive` in that
  container. Check `cli_status.profile` and the model catalog.
  As `hive` verify `/opt/hive-cli/codex-code-mode-host --help`,
  `rg --version` and `codex sandbox -- pwd`. Codex can still chat without
  a command host. For an authorized live test, verify a real workspace
  operation through the agent and check its result on the host.
- Check `podman inspect` only for specific fields such as mounts, working
  directory and devices. Confirm files under `/workspace/projects` match
  the host, test a disposable write and remove only that test file.
  Verify the supervisor and actual CLI process cwd via `/proc/<pid>/cwd`.
  Both must be `/workspace`. A successful `podman exec pwd` alone checks
  only the new exec process.

### Passthrough and networking acceptance

| Capability | Required checks |
|---|---|
| AMD GPU | Worker GPU mode passes `/dev/dri`, `/dev/kfd` and supplementary groups. Verify access as `hive` and run a small rendering or compute check in the agent. |
| Wayland | Resolve Lee's current Wayland socket from the user session. Verify a real window appears on Lee's display. The container's virtual noVNC desktop is a different display. |
| PipeWire | Provide the user PipeWire socket and Pulse compatibility socket as needed. Verify sink and source discovery, audible playback and an agreed microphone check. |
| Internet and LAN | Keep rootless pasta. Test DNS, HTTPS to a known endpoint, package or source access and required LAN endpoints from inside the agent. Also verify access through the selected CLI's shell policy. A CLI sandbox can impose additional restrictions. |
| Host-only services | Grant only required loopback TCP ports via `host_tcp_ports`. ChimpFlow was on host loopback 8090. Confirm destination and authentication before enabling a port. Check same-host LAN routing separately. |
| Published services | Use the worker's [service sharing](hive-worker.md#agent-service-sharing-lan) for deliberate LAN publishing. The outbound worker WebSocket needs no inbound worker listener. |

### Android build tools on AerynOS

The workstation base includes CMake, Ninja, Java 21, FFmpeg, npm and the
native client development libraries. Stage only the installed SDK packages
from the development container on the host, in a new private build context.
Keep this image local. No developer home, device keys, USB devices or ADB
server forwarding are needed to compile. The image has a private symlink
for the shared checkout's `local.properties` SDK path.

```bash
# Run with Bash as Lee from the checkout on the host.
set -eo pipefail
stage=$(mktemp -d)
mkdir -m 755 "$stage/android-sdk"
podman exec cpp-dev-init tar -C /home/daedalus/Android/Sdk -cf - \
  build-tools/34.0.0 build-tools/35.0.0 platforms/android-35 platform-tools \
  ndk/27.0.12077973 cmake/3.22.1 cmdline-tools/latest licenses |
  (umask 022 && tar -C "$stage/android-sdk" --no-same-owner -xf -)
cp hive-server/data/Containerfile.hive-agent-android "$stage/Containerfile"
podman build --pull=never --network=none -t localhost/hive-agent:gpu-candidate "$stage"
```

Test a scratch checkout as `hive`. Configure CMake with writable dependency
sources for generated headers. Build and run `test_audio_common` and
`test_voice_halo`. Run `./gradlew :app:testDebugUnitTest` in `hive-android`
and compile `sphere` for ARM64 using the NDK. Keep the previous image tags
and container for rollback. Promote the candidate to `localhost/hive-agent:gpu`
and recreate the idle agent with its persistent home. Verify the resumed
session and its tool catalog. Keep the base, workstation and GPU tags aligned
when updating the supervisor.

### Desktop access and CLI sign-in

Set `HIVE_DESKTOP_AGENT=<roster UUID>` in Lee's private
`~/.config/hivemind/worker-session`. The worker checks that ID on both
normal and screen creation. On a change, drain work and recreate the
container with its existing persistent home. A restart alone keeps old mounts.
The socket timer refreshes hard links to the session's Wayland, PipeWire
and Pulse sockets every ten seconds. Only the 0700 directory of those
links appears read-only at `/run/hive-desktop`. Never mount all of the
user runtime directory or the host Podman socket. No graphical login is
needed to start the worker. Test logout and cold boot separately.

The workstation image adds Mesa, ROCm discovery, audio and Wayland tools,
and Tini to reap orphaned children. Build from the base with the staged
CLIs. Verify all three executables as `hive`. The installed Codex profile
uses workspace-write with `network_access = true` in `[sandbox_workspace_write]`.
Check an ephemeral thread without starting a model turn.

Use `codex login status` privately first. For a fresh login, prefer device
authorization in a visible terminal. If Lee needs a browser callback, run
a temporary login-only container as `hive` with `--rm --userns=keep-id`,
host networking for the loopback callback and only this agent's private
`.codex` directory mounted at `/home/hive/.codex`. Open the generated
OpenAI authorization URL privately in Lee's Firefox. Lee signs in with
Google. Do not record URLs, tokens or codes. Confirm the helper exits,
the agent stays on pasta and the roster reports a model list and readiness.

## 5. Desktop and phone

**Desktop** — use the existing persistent GUI development container so
the client is available independently of agent restarts. The installed
`~/.local/bin/hive-client-container` defaults to `cpp-dev-init`.
Check `HIVEMIND_CLIENT_CONTAINER` for overrides. Preserve
the launcher and desktop entry for rollback. Verify the selected container
has the Wayland, PipeWire and session bus mounts. Follow `hive-client-deploy`
to install the tested executable at `/home/daedalus/.local/bin/hive-client`
inside it, update the GSettings schema and icon when needed, and compare
hashes. Launch through the real host menu entry and verify hub and
ChimpFlow connections. Keep existing preferences and unsaved work.

**Streaming** — update the hub and worker before the clients. Keep video
files in the worker workspace. Check `appsrc`, `gtk4paintablesink`, `qtdemux`
and `avdec_h264` with `gst-inspect-1.0` in the desktop client container.
Run `test_video_relay` and the [phone playback check](../hive-android/README.md#streaming-video-check)
with a silent disposable fixture. Check that opening a thread produces no
video requests, seeking fetches the requested range, and stopping releases
the player. Full-file download is a separate desktop action.

**Android** — load `android-phone-adb`. Confirm the host's existing
`adb-server.service` and loopback listener on 5037 before using ADB.
The development container uses host networking. Never start, kill or
replace the shared ADB server, switch to wireless debugging, uninstall
the app or clear its data. With USB authorization, select Lee's verified
device serial explicitly. Check the installed package and signing identity
before upgrading. A debug APK is eligible only for a compatible test
installation. Use the matching signed build for a release.

```sh
adb devices -l
adb -s "$SERIAL" install -r "$APK"
adb -s "$SERIAL" shell dumpsys package com.hivemind.voice | grep -E 'versionName|versionCode|lastUpdateTime'
```

Verify launch, saved hub origin, roster, voice and text. Preserve Lee's
silent notification relay to Hive. Check Android Notification Access and
the selected recipient without inspecting notification content. Verify
microphone capture only during an agreed voice test.
If unplugged or unauthorized, ask Lee to reconnect or accept the USB
prompt and leave the phone step pending. Do not retry in a loop.

## 6. Verify and recover

Confirm one v2 worker, one matching CLI teammate and zero droplet agents.
Exercise queued Send during a turn, accepted and stale Steer, Stop, voice,
file transfers, switching threads, reconnect and session resume. Verify
both clients show replies in the source thread. Use local fixtures unless
live provider testing was requested. Inspect uncertain outcomes before retrying.

Preserve matching hub data and release snapshots. Drain work before swapping
a worker or agent image. Restore the previous artifact, unit, mount or edge
change individually. Do not delete an agent to roll back. Deletion can
permanently remove its state. Avoid Android downgrades that require wiping
data. Recheck the original sites, client versions, worker and workspace.
Record what was actually installed, verified and still pending.
