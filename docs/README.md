# HiveMind documentation

[Start locally](../README.md#start-one-teammate-locally) · [Architecture diagram](hivemind-cli.svg) · [Contributor instructions](../AGENTS.md)

## Set up and operate a team

| Goal | Read |
|---|---|
| Understand how a turn travels from a client to a model and back | [Architecture](design.md) |
| Configure Codex, Icarus or Kimi Code and verify recovery | [CLI teammates](cli-agents.md) |
| Deploy Lee’s hub, AerynOS worker and both clients | [Site runbook](aerynos-deployment.md), [deployment skill](../hive-server/deploy/skills/hivemind-deploy/SKILL.md) |
| Run the hub and worker on separate machines | [Deployment](deploy.md), [HAProxy sample](../haproxy/README.md) |
| Enroll a worker, inspect the protocol or share a LAN service | [Worker guide](hive-worker.md) |
| Choose an execution environment | [Rootless containers](containers.md), [privileged host agents](host-agents.md) |
| Open an agent browser or take over a login | [Computer use](computer-use.md) |
| Share files and choose what agents remember | [Workspace](workspace.md), [shared knowledge and personal memory](second-brain.md) |
| Install skills or connect tools | [Skills](skills.md), [MCP self-service](../hive-agent/skills/mcp-self-service/SKILL.md) |

## Use the clients

| Interface | Guides |
|---|---|
| Desktop | [Chat and media](client.md), [container launcher](../hive-client/container/README.md), [avatars](../hive-client/data/avatars/README.md) |
| Desktop voice | [ChimpFlow setup](../hive-client/voice/README.md), [GNOME shortcuts](voice-global-shortcuts.md) |
| Android | [Voice and text](android.md), [build and installation](../hive-android/README.md) |
| Web | [Administration and roster settings](web.md) |

## Develop and troubleshoot

- [Hub HTTP API](api.md) covers chat, steering, activity, delivery, migration and credentials.
- [Worker protocol](hive-worker.md#channel-protocol-ws-json-text-frames) covers the authenticated WebSocket and supervisor events.
- [Desktop automation API](client_api.md) drives a local GTK instance.
- [Local verification](cli-agents.md#local-verification) lists the fixture and native smoke tests.
- [Hub workspace template](../hive-server/data/workspace/index.md) describes the optional department layout.

## Design history

The [CLI refactor record](../plan.md) includes the original research,
protocol decisions and rollout gates. Earlier proposals for [per-rig defaults](plans/2026-09-30-per-rig-resource-defaults.md)
and [environment-aware tools](plans/2026-10-12-environment-aware-agent-tools.md)
are retained as historical records.
