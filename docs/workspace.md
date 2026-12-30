# Worker workspace

Each worker owns a drive under `~/.local/share/hive-worker/workspace/`.
Containers on that worker mount it read-write at `/workspace`. Host agents
use the configured host path. The supervisor starts the CLI in this directory.
A CLI session can span multiple chat threads. The hub routes a reply by
its original task and thread even if the client closes.

## Which files go where

| Path relative to the drive | Ownership and use |
|---|---|
| `projects/` and `departments/` | Optional conventions for team work. Add a README with scope, owners and current status. |
| `.agents/skills/` | Writable [shared skills](skills.md) and curated starters. Reconnect preserves edits. |
| `second-brain/` | [Shared Markdown knowledge](second-brain.md) with a rebuildable search index. |
| `.hive-agent/<Name>/` | Agent-specific state, personal notes and any legacy history. |
| `.daedalus/` | Icarus workspace branch state. Preserve it when switching engines. |
| `attachments/<thread-id>/` | Thread files managed by HiveMind. Use `attach_file` instead of moving them manually. |
| `shared/<share-id>/` and `incoming/<share-id>/` | Staged and fetched addressed shares. |
| `.hivemind/boot.sh` | Optional executable startup hook for [agent services](hive-worker.md#agent-service-sharing-lan). |
| `scratch/` and `archive/` | Optional temporary and completed work. |

`hwrunner::seed_workspace` ensures the shared skills directory exists.
It does not populate department folders or an index. The hub has a
separate attachment workspace and [starter layout](../hive-server/data/workspace/index.md)
seeded by `ServerConfig::seed_workspace` when its index is missing. That
template does not synchronize files to workers.

## Handing work to someone else

- **Reply to a user** in the current thread. Use `attach_file` for a
  workspace artifact. The hub records a worker reference and serves the
  file on request. Switching the selected conversation never changes the
  destination.
- **Collaborate on one rig** by agreeing on a project directory. Leave
  a short status note and a path. The drive is shared by all teammates
  with access to that worker.
- **Send to another teammate** with `share_file(path, target, note?)`.
  The sender's worker stages a confined file up to 50 MB. The hub stores
  metadata and queues a notification. Use `list_shared_files` and
  `fetch_shared_file(share_id)` to retrieve it. Only sender and target
  can fetch through this API. Same-worker requests copy locally. Cross-worker
  requests relay chunks through the hub. The sender can call
  `revoke_shared_file` to remove the staged copy. Previously fetched
  copies remain.

## Homes and moves

Each container gets a separate persistent `/home/hive` backed by
`home-<agent-id>/` on its worker. Store CLI logins, private skills and
session metadata there. A [host agent](host-agents.md) uses its Unix home.
The shared workspace is visible to teammates. Keep credentials out of it.

Workers have independent drives. A [CLI migration](cli-agents.md#delivery-and-recovery)
copies portable personal notes only. Provision the destination profile
and move needed project files separately. Container replacement preserves
the mounts. Deleting an agent removes private state and can permanently
remove its home. Back up first.
