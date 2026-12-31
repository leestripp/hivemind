---
name: hivemind-deploy
description: "Use whenever planning, deploying, upgrading, verifying or rolling back HiveMind, Hive Mind, hive-server on leestrippai.com, the AerynOS host worker, the single Podman CLI teammate, the GTK desktop launcher, or the Android phone APK. Includes the USB reminder and shared HAProxy preflight."
metadata:
  version: "3.4.7"
---

# HiveMind deployment

**First step for a full or Android deployment** — tell Lee early, “Please
plug the phone into the AerynOS host by USB, unlock it and accept USB debugging
if prompted.” Continue independent checks and builds while waiting. Skip the
reminder if USB is already connected, for planning, audits or a deployment explicitly scoped to other components.

I own the deployed outcome, including existing site availability, reboot
behavior and both installed clients. Report each component as verified,
pending or failed. A build alone is insufficient. Keep a skill update or
inspection read-only on the targets. Apply changes only for a deployment
request. Never push, tag, reboot or run a paid model as an incidental step.

## Site contract from Lee, 2026-12-30

- `ssh root@leestrippai.com` reaches the DigitalOcean droplet. Install
  **only hive-server and web/dist** there. Run the service as a dedicated
  unprivileged `hivemind` account. No droplet worker, Podman agents, CLI
  profiles, GPU jobs or host agents.
- `ssh lee@localhost` reaches AerynOS from the development container.
  Run one **native hive-worker** as Lee's systemd user service at boot.
  It dials out and owns **one rootless Podman agent**. No nested Podman,
  worker socket mount or bare-metal agent. Keep the desktop client separate.
- Bind the host's actual `/workspace` read-write at `/workspace`. The
  supervisor and selected Codex, Kimi Code or Icarus process must start
  at that root. Preserve native state in a separate persistent home.
- Include AMD GPU, Wayland, PipeWire audio input/output and networking.
  Include the GTK desktop launcher and Android app in a full deployment.

## Run in order

1. Work from `/workspace/projects/AI/Hive-Mind`. Read `AGENTS.md`,
   `docs/aerynos-deployment.md` and `docs/cli-agents.md`. Keep the sibling
   Daedalus repository read-only. Review the actual diff and release inputs.
   Run `bash hive-server/deploy/preflight.sh`. Recheck any difference
   against the live configuration. Do not print secrets, private keys, full
   container inspections, login files or process command lines.
2. Preserve the live hostname split. Keep existing DNS,
   certificates and HAProxy port 443. Route `leestrippai.com` to HiveMind
   on loopback 8421, except `/api/workers/channel` to 8423. Keep
   `monkeybytegames.com` on games and downloads with existing stats.
   Preserve authenticated SearXNG on `leestrippai.com:8443` and ACME.
   Match the original Host before rewrites. Follow the site runbook for
   validation, backups and rollback. Verify `/api/health` identifies
   `hivemind` on the chosen host before connecting the clients.
   Never send keys to an unverified origin. Never run the legacy
   `hive-deploy` or `install.sh` for this site.
3. Build a reviewed release and test it locally. Preserve the previous
   binary, web assets, database backups, worker unit, image IDs, launcher
   and compatible APK. Verify checksums and runtime dependencies on target.
   Install and verify the loopback hub first, then its isolated HAProxy
   route. Repeat baseline probes before enrolling the host.
4. Install the AerynOS worker with `--server wss://leestrippai.com` and protected
   `--key-file` credentials. Use `hive-server/deploy/aerynos/` and
   `Containerfile.hive-agent-workstation`. Include `Containerfile.hive-agent-android`
   for the GPU image using the runbook's allowlisted SDK staging. Preserve
   the Codex helpers and verify a native and Android build in scratch space.
   Do not transfer developer accounts, signing keys or ADB credentials.
   Check the actual workspace mount before
   enabling the service. Keep the existing single agent (HoneyBee on Codex at last check). Pin
   `HIVE_DESKTOP_AGENT` to its ID. Preserve its existing private CLI home.
   For fresh Google sign-in, see the browser procedure in the runbook.
   Validate capability negotiation, real cwd, GPU, network, audio and GUI
   from the agent. Check reconnect and session recovery.
   Keep `HIVE_PODMAN_SYSTEMD_SCOPE=1` in the installed worker unit. On
   2026-12-30 `KillMode=mixed` alone killed pasta and conmon on restart.
   Follow docs/hive-worker.md for upgrading containers from that unit.
   Workers through 1.5.5 can leave stale Podman exec records on SIGTERM.
   Stop the idle agent via the hub before upgrading those binaries. Check
   `podman inspect -f '{{len .ExecIDs}}'` on its container for zero after
   the worker stops. Check the session ID locally after restart without
   printing it. A container restart alone does not verify a host reboot.
   Verify the same container retains its network interface, monitor, DNS
   and HTTPS after a worker restart. Check its running binary by hash. Do not claim
   desktop passthrough until tested inside the worker-created container.
5. Load `hive-client-deploy` for GTK. Verify the actual launcher target
   (`cpp-dev-init` at audit), settings, installed executable and voice.
   Load `android-phone-adb` before ADB use. Install the matching signed APK
   over USB with data preserved. If the phone is unavailable, finish
   independent work and report Android as pending. Never reset ADB.
   Preserve notification access and silent relay to Hive. Check roster
   and listener state without reading messages. Keep HiveMind voice enabled.
6. Verify both clients against `https://leestrippai.com`. Check queued Send, live
   text and voice Steer, Stop, attachments, thread-only replies after
   navigation and no global inbox. Recheck existing services, single
   worker/agent count and boot enablement. Record untested cold boot,
   real model or device steps explicitly. Roll back a failing component
   without deleting the roster, homes, workspace or client data.

## Mandatory Codex runtime checks

On 2026-12-30 Codex signed in, advertised models and chatted while every
workspace command failed. The image lacked `codex-code-mode-host`.

- Stage the complete pinned Linux tool set via
  `python3 hive-server/deploy/stage-agent-clis.py`. Keep the matching
  `codex-code-mode-host` beside `codex` in `/opt/hive-cli/` and the package's
  `rg` on PATH. Never copy just the main Codex binary. Never copy profiles.
- Require the same checks on **every** base, GPU or incremental image and
  on the running agent as `hive`. Check the worker build context too.
  A version, login or model list alone cannot verify tool execution.

```sh
podman exec --user hive "$agent" sh -ec '
  test "$(readlink -f "$(command -v codex)")" = /opt/hive-cli/codex
  test -x /opt/hive-cli/codex-code-mode-host
  /opt/hive-cli/codex-code-mode-host --help >/dev/null
  rg --version
  codex sandbox -- /bin/sh -ec "test -d /workspace/projects && pwd"
'
```

- If a runtime file is missing, fail staging, correct the image and
  recreate the drained container with its existing home and workspace.
  Verify the new image ID. Restarting an old container keeps its filesystem.

## Search provider acceptance

- Check the saved `cli.features.web_search` preference and effective
  `cli_status.features.web_search`. Omitted or `auto` selects native search
  on Codex and Kimi Code, and HiveMind on Icarus. Respect explicit choices.
- Check the actual HiveMind MCP catalog after updating the agent image.
  Only `hive` exposes `searxng_search`. Never restore a second fallback
  tool named `web_search`. Keep `web_fetch` and enabled brain and skill
  tools available independently. Check for a granted `searxng` login before
  testing HiveMind search. Do not print its value or silently grant access.
  An empty result list alone cannot establish successful search.

## Client acceptance checks

- On Android test a tap on the name and avatar, long-press for voice
  selection and the settings gear. Check the thinking level list against
  the selected CLI model. Do not save test changes or record audio.
- Run `test_http_keepalive`. On a single authenticated HTTPS connection,
  fetch a populated conversation, poll `?after=<last-id>` and fetch
  `?limit=300` again. Confirm the historical messages still appear.
  A new connection per request can hide stale query parameters.
- On Android check **Threads** on the roster and in chat. Compare with
  the hub list and open a non-default conversation. Verify Talk still
  opens the default DM through its bubble. For authorized image tests,
  check arrival while the chat stays open, tap to enlarge, and compare
  cached bytes with the worker file. See `-e imageThread` in the Android
  README. A sandbox link or a text acknowledgement alone is insufficient.
- For video, deploy both hub and worker before clients. On AerynOS verify
  the running worker with `sha256sum /proc/<pid>/exe` against the build.
  Check `appsrc`, `gtk4paintablesink` (Ubuntu `gstreamer1.0-gtk4`), the
  demuxer and decoder in the desktop container. Use a disposable silent
  MP4 and verify anonymous denial, authenticated `206` ranges, no fetch
  on chat open, playback before full transfer, seek, stop and no new
  video cache file. Use the `videoPath` check in `hive-android/README.md`.
  Remove only the test fixture. Avoid creating a user thread for it.
- Keep the bundled Kokoro GGUF, eSpeak-ng data, audio.cpp and JNI libraries
  in the APK. Verify offline speech with the on-device test in `hive-android/README.md`
  when device playback is in scope. Warn Lee before playback. Confirm that
  the HiveMind queue plays `af_heart` followed by `bm_george` with nonzero
  audio and no errors. Never substitute platform TTS for Kokoro.
- When Lee requests a live test, send the agreed task from the client,
  confirm delivery and tool execution, inspect the result in the **same
  thread**, then independently verify the requested file on the host.
  A chat reply alone is insufficient. Report untested live steps.

## API keys and enrollment

- The live hub uses Lee's existing desktop key as master admin, imported
  before first boot. Preserve `/home/hivemind/.local/share/hivemind/auth.db`
  and the prior vault entry. Do not re-import, regenerate or rotate on upgrade.
- `hive-server import-master-key` is only for explicitly requested first
  installs with an empty key store. See `docs/aerynos-deployment.md`.
  Keep credentials off command lines, logs and the shared workspace.
- The Motorola has its own `agent` key. The enrolled `aerynos` worker
  uses its own 0600 key file. Keep both separate from model logins.

## Vault backup and acceptance

- Before any upgrade, use SQLite online backup for `secrets.db` and preserve
  the matching `secrets.key` in a root-only directory outside the shared
  workspace. Also preserve auth, worker enrollment and the complete state
  during a drained stop. Retain the previous release and agent image tags.
- Test a restore privately. Check database integrity, decryptability,
  ciphertext equality, grants and API policies without printing values.
  A missing or mismatched key requires recovery from backup. Never create
  a replacement over an existing vault. Repeat the check after deployment.
- Run `python3 hive-server/tests/vault_smoke.py build-deploy/hive-server/hive-server`
  before switching. Require the Stop, two follow-up Sends, rejected Steer,
  late result and safe failure checks. Check both queued and dispatched
  deliveries before stopping an idle agent. A cancelling task still owns
  the worker slot. Never replay stopped publishing work after a release.
  Verify the new image and running supervisor. Grantee
  spawns may contain API names but must contain zero website key variables.
  Keep workers disconnected from older hubs that still send raw API values.
- Confirm the existing admin session, agent grants and request history.
  Verify editorial GETs on both Lee Stripp sites when authorised. Keep
  SeeOzTogether limited to stats and guides. Never restore its retired
  publishing skill. Exercise writes on local fixtures only unless Lee
  explicitly requests a live edit.
- Preserve Honey Bee's host user service `hive-narration.socket`. Verify
  `/run/hive-desktop/narration.sock` is a socket inside her container and
  the website news narration skill is readable. Keep the ChimpFlow TTS
  credential on the host. ChimpFlow handles normalization.

## Hygiene and learning

The 2026-12-30 inspection found stale droplet-worker instructions, a
games backend where the old skill expected HiveMind and a launcher
defaulting to an absent container. Recheck all three on each rollout.
Compare zombie counts in `/proc` and `pids.current` against `pids.max`
before and after tests. Reap only task-owned test processes, tunnels and
builds. Leave intended services running. Correct stale instructions after
each run. Maintain the canonical skill at
`hive-server/deploy/skills/hivemind-deploy/SKILL.md` and compare it with
`~/.agents/skills/hivemind-deploy/SKILL.md` before updating the installed copy.
