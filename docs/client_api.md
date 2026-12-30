# hive-client UiApi — embedded REST test surface

The embedded OmniNet server drives the local GTK client for tests.
It runs independently of the authenticated [hub API](api.md). Keep it on
loopback and use an isolated client profile and disposable hub for tests.
Actions can post messages, upload local files and delete threads.

`/ui/action/send` follows the queued Send path. There is no local Steer
action. Exercise Steer through the [composer](client.md#conversation-and-composer-reliability)
or the hub's [activity and steer endpoints](api.md#steering).

## Binding & configuration

| | |
|---|---|
| Address | `127.0.0.1` only (never exposed) |
| Default port | `8481` |
| Override | `HIVEMIND_UI_PORT=<port>` |
| Disable | `HIVEMIND_UI_PORT=0` or `off` |

The API starts after the main window is presented (`HiveApplication::
on_activate`) and stops on application shutdown. No authentication — it
is localhost-only by design; do not change the bind address.

## Endpoints

### GET /ui/health
Liveness probe.

```json
{"app": "hive-client", "ok": true}
```

### GET /ui/state
Example fields from a GTK-thread snapshot. The full response includes additional voice and composer state.

```json
{
  "connected": true,
  "current_thread": "cf0b48a8-…",
  "busy": false,
  "status": "Connected",
  "agents":  [ { "id": "…", "name": "Bob" } ],
  "threads": [ { "id": "…", "title": "…", "kind": "dm" } ],
  "rendered_count": 4,
  "upload_in_flight": false,
  "upload_preparing": false,
  "attach_row_visible": true,
  "attach_label": "📎 upload.bin",
  "master_volume": 1.0,
  "master_muted": false,
  "master_gain": 1.0,
  "volume_popover_visible": false
}
```

- `status` — the literal status-bar text (poll errors surface here).
- `rendered_count` — number of chat bubbles actually on screen. This is
  the key assertion for "did the UI render it" tests.
- `upload_in_flight`, `upload_preparing`, `attach_row_visible`, and
  `attach_label` expose the composer’s upload activity for image-preparation
  and delayed-transfer UI regression tests.
- `master_volume`, `master_muted`, `master_gain`, and
  `volume_popover_visible` expose the app-wide speaker control.

### GET /ui/messages
The bubbles actually rendered in the chat view, in order.

```json
{ "messages": [
  { "sender_kind": "user",  "sender_label": "You", "body": "…", "created_at": "…" },
  { "sender_kind": "agent", "sender_label": "Bob", "body": "…", "created_at": "…" }
] }
```

### POST /ui/action/new-thread
Body: `{"title": "…", "agent_ids": ["<agent-id>"]}` → `201` thread JSON.

Same path as the "+ Thread" dialog's Create button. Always creates a new
thread (never DM-deduped — see below).

### POST /ui/action/select-thread
Body: `{"id": "<thread-id>"}` → `{"selected": "<id>"}` or `404`.

Same as clicking a thread row: switches the view, clears the transcript,
kicks a poll. Errors if the id is not in the loaded thread list.

### POST /ui/action/select-agent
Body: `{"agent": "<name-or-id>"}` → `{"selected": "<agent-id>"}`.
Selects/reuses the agent DM and runs the same ChimpFlow health probe as a
roster click. `GET /ui/state` exposes `voice_mode`, `voice_available`,
`voice_agent`, `voice_phase`, `voice_status`, `voice_agent_busy`,
`voice_cancel_visible`, `voice_talk_sensitive`, `voice_talk_label`,
`voice_turn_done`, `voice_tts_outstanding`, `voice_tts_speaking`,
`voice_shortcut_active`, `voice_shortcut`, `voice_shortcut_activations`,
`sidebar_visible`, `chat_visible`, `app_color_scheme` and `high_contrast`
for integration assertions. `voice_agent_busy` is delivered from the main
window's roster poll, so a busy-to-ready transition can be compared directly
with the working Agents list. The activation counter increments after a real portal Activated
signal reaches the live voice callback. Shortcut fields report the mode-scoped
portal lifecycle; they do not synthesize key presses. The physical-delivery
runbook is in [voice-global-shortcuts.md](voice-global-shortcuts.md).

### POST /ui/action/voice-back
→ `{"voice_mode": false, "was_open": true|false, "current_thread": "…"}`.
Runs the embedded voice page's Back path, preserving the current DM.
Navigation tears down only the local voice panel; it does not cancel the
agent's hub-side turn. `cmake --build build --target check-voice-back-ui`
regression-tests Back → roster → the same agent → Back against an isolated
fake hub and fails on any agent/thread cancel or stop request.

### POST /ui/action/send
Body: `{"body": "…"}` → `202 {"sent": true, "thread": "<id>"}`.

Same as the Send button: fills the composer entry and fires `on_send()`
(posts to the selected thread, async agent turns). `400` if no thread is
selected or body empty.

### Additional desktop actions

| POST endpoint | Body and behavior |
|---|---|
| `/ui/action/open-dialog` | `{"name":"volume"}` opens the volume controls. |
| `/ui/action/connect` | `{"server":"<origin>","key":"<test-key>"}` runs the connection probe and reports `ok`. |
| `/ui/action/attach` | `{"path":"/absolute/file"}` starts an upload. Empty path opens the file chooser. |
| `/ui/action/download-attachment` | `{"name":"report.txt"}` downloads a selected-thread attachment to the client cache. |

### POST /ui/action/play-attachment
Body: `{"name": "<attachment filename>"}` → `{"activated": "<name>"}` or
`404`. Finds the named inline video's red play button and activates it on
the GTK main loop. Activating the same card again toggles pause/resume;
activating another card moves the single persistent player to that card.

### POST /ui/action/master-volume
Body: `{"volume": 0.65, "muted": false}` → the effective `volume`, `muted`,
and `gain`. Drives the real GTK slider and mute checkbox. `volume` is clamped
to 0.0–1.0. Muting sets gain to zero but preserves the selected volume and
never stops, pauses, clears, or cancels playback or agent work. Volume is
persisted in GSettings as `org.hivemind.Client master-volume`; mute is
session-only. The regression closes and relaunches the real app to verify
restoration. Use
`POST /ui/action/open-dialog` with `{"name": "volume"}` to activate the
speaker button. `cmake --build build --target check-master-volume-ui` runs
the isolated live-GTK regression.

### POST /ui/action/stop
Requests thread-level cancellation through `POST /api/threads/:id/cancel`.
Check the JSON body for `cancel_requested: true` or an `error` if no
thread is selected. The desktop roster also has per-agent controls.

### POST /ui/action/close
→ `{"closing": true}`. Closes the main window through GTK's real close path,
including configuration persistence and window/voice teardown. Intended for
clean UI-test shutdown.

### POST /ui/action/delete-thread
Body: `{"id": "<thread-id>"}` → `{"deleted": true}`.

Same end state as the Delete-thread button's confirm dialog (the dialog
itself is UI chrome; the API performs the delete + view cleanup directly).
Clears the view if the deleted thread was selected; refreshes the list.

## Headless end-to-end recipe

```bash
# 1. Xvfb FIRST, and verify it is actually accepting connections —
#    GTK fails with "Failed to open display" otherwise (client stays
#    alive but headless, UiApi never starts).
Xvfb :99 -screen 0 1280x800x24 &
DISPLAY=:99 xdpyinfo >/dev/null || exit 1

# 2. Launch in an isolated session with a disposable test profile
setsid dbus-run-session -- env GDK_BACKEND=x11 DISPLAY=:99 \
    ./build/hive-client/hive-client &

# 3. Drive it
curl -s http://127.0.0.1:8481/ui/health
curl -s -X POST -H 'Content-Type: application/json' \
     -d '{"title":"t","agent_ids":["<agent-id>"]}' \
     http://127.0.0.1:8481/ui/action/new-thread
curl -s -X POST -H 'Content-Type: application/json' \
     -d '{"body":"ping"}' http://127.0.0.1:8481/ui/action/send
curl -s http://127.0.0.1:8481/ui/messages    # poll until the reply renders
```

### Gotchas (learned the hard way)

- **`json{vec}` double-wraps** — nlohmann brace-init on a vector makes
  `[[...]]`. Use `json(vec)`. `/ui/messages` had this bug.
- Set `GDK_BACKEND=x11` under Xvfb. The Wayland backend requires a compositor.
- GTK uses a single instance per session. Run in an isolated test session
  and use `POST /ui/action/close` to finish the test.
- **DM dedup is caller-scoped**: server-side `POST /api/threads` reuses an
  existing 1:1 thread only when the request has `"reuse_dm": true`
  (sent by the roster click, NOT by New Thread or this API's new-thread).

(The `/ui/action/theme` endpoint was removed in Phase 37 — the client
now follows the GNOME system style and has no in-app toggle.)

`GET /ui/state` includes `usage_bar`, the plain text of the desktop usage strip.
