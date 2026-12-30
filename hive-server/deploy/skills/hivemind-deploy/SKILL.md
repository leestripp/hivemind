---
name: hivemind-deploy
description: "Use whenever planning, deploying, upgrading, verifying or rolling back HiveMind, Hive Mind, hive-server on leestrippai.com, the AerynOS host worker, the single Podman CLI teammate, the GTK desktop launcher, or the Android phone APK. Includes the USB reminder and shared HAProxy preflight."
metadata:
  version: "3.3.1"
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
   `Containerfile.hive-agent-workstation`. Check the actual workspace mount before
   enabling the service. Keep one agent, `Hive` on Codex. Pin
   `HIVE_DESKTOP_AGENT` to its ID. Preserve its existing private CLI home.
   For fresh Google sign-in, see the browser procedure in the runbook.
   Validate capability negotiation, real cwd, GPU, network, audio and GUI
   from the agent. Check reconnect and session recovery.
   Keep `HIVE_PODMAN_SYSTEMD_SCOPE=1` in the installed worker unit. On
   2026-12-30 `KillMode=mixed` alone killed pasta and conmon on restart.
   Follow docs/hive-worker.md for upgrading containers from that unit.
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

## API keys and enrollment

- The live hub uses Lee's existing desktop key as master admin, imported
  before first boot. Preserve `/home/hivemind/.local/share/hivemind/auth.db`
  and the prior vault entry. Do not re-import, regenerate or rotate on upgrade.
- `hive-server import-master-key` is only for explicitly requested first
  installs with an empty key store. See `docs/aerynos-deployment.md`.
  Keep credentials off command lines, logs and the shared workspace.
- The Motorola has its own `agent` key. The enrolled `aerynos` worker
  uses its own 0600 key file. Keep both separate from model logins.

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
