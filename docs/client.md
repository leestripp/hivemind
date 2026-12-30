# hive-client — GTK4/gtkmm4 native app

The desktop app talks to the [hub API](api.md). It saves connection
settings in `~/.config/hivemind/config.json`. ChimpFlow handles desktop
speech separately. CLI executables and logins belong on the agent runtime.

The conversation footer reports CLI context and available quota. Hover for
details. Edit the agent to change [settings](cli-agents.md#agent-settings).

## What it shows

- **Roster** — agents grouped by their hive-worker, with presence dots.
  Online workers sort first and start expanded; offline workers sort last,
  start collapsed, and render greyed out — click the group header to
  expand/collapse. Agents on an offline worker are dimmed.
- **Threads** — DM and group threads; chat with streaming replies.
- **Integrated voice** — this is part of the same `hive-client` process and
  binary; no standalone desktop voice application remains. Left-click an agent to
  open or reuse its DM. Keyboard activation does the same. Right-click
  opens the agent menu. Choosing an action, moving focus or refreshing
  the roster leaves voice closed. When the configured ChimpFlow gateway and API key
  are available, the left sidebar
  switches to the voice session while the DM remains visible on the right.
  The halo traces recent voice levels on a luminous ring. The desktop
  measures each PipeWire playback buffer before the master gain. Pauses
  and gaps quiet the ring while playback stays queued. It drifts blue at
  rest, draws cyan particles inward while listening, folds into violet
  during transcription, turns amber while thinking and radiates mint
  while speaking. **Back** restores Agents/Threads without losing the DM.
  Left-clicking the same agent again re-enters voice. If ChimpFlow is unavailable, agent selection
  keeps the ordinary DM behavior. Hub connection settings come from the main
  client; existing voice preferences and per-agent speaker assignments are
  preserved. **Super+Alt+Backspace**
  activates the same Talk/Send button through the XDG GlobalShortcuts portal.
  The key is bound only while this voice page is open; Back, thread changes,
  and window close destroy the portal session, so ordinary chat has no global
  binding. The portal may request permission on first use. See
  [Voice global shortcuts on GNOME/Wayland](voice-global-shortcuts.md) for the
  portal contract, giomm callback-order warning, accessibility rules, and
  diagnostic runbook. The voice page also shows the shortcut and a live
  ChimpFlow Online/Offline status card. Agent busy/ready state comes from the
  main window's existing roster snapshots, not a second voice-side roster
  poll; a shared ready transition restores the idle halo and Talk control,
  hides Cancel, and drains any remaining narration before completing.
- **Message narration** — readable agent bubbles have a small Play/Stop
  toggle. Play reads that exact message through ChimpFlow with the sender's
  configured voice. While narration is active
  the same button becomes Stop; clicking it immediately silences playback and
  drops the remaining queue. Natural completion restores Play. Clicking another
  bubble interrupts the previous narration, and entering an agent's voice page
  stops bubble narration so it cannot play beneath Talk. Long messages are
  queued in UTF-8-safe speech chunks, and markup, links and code are cleaned
  for speech.
- **Master volume** — the speaker button beside Settings opens a popover with
  a 0–100% slider and **Mute all app audio**. The shared gain covers voice-mode
  speech, message narration, feedback sounds, and inline video without changing
  the system volume. Mute changes gain only: playback and agent work continue
  normally, and unmuting restores the selected level. The preferred volume is
  stored immediately in GSettings (`org.hivemind.Client master-volume`) and
  restored on launch; mute is session-only and always starts off.
- **Chat images** — image attachments (png/jpg/jpeg/gif/webp) render
  inline, scaled to 480px, click for full-size; downloaded via the hub
  into `~/.cache/hivemind-client/attachments/<thread_id>/` (cached — a
  thread re-open is offline-fast). Agent `attach_file` calls and
  user uploads appear on the source thread. Worker downloads include
  `?worker=<name>`.
  Attachment-only messages (no caption) render their attachments normally.
- **Files and uploads** — non-media attachments show a filename/size chip
  with open and Save-to-Downloads actions. Images larger than 1024 px on
  their longest edge are downscaled proportionally before upload; smaller
  images and non-image files keep their original bytes. Picking a file
  displays an animated prepare/upload row until the transfer succeeds or
  reports an error; the blocking transport does not expose byte-level
  percentage progress.
- **Theming** — no in-app Dark/Light switch: the client follows the
  GNOME system style live (Phase 37). Ubuntu drives dark via
  `gtk-theme='Yaru-dark'` while `color-scheme` stays 'default', so BOTH
  `org.gnome.desktop.interface` keys are watched. On GTK 4.20+ the client
  selects Adwaita's variant through process-local `GtkSettings`; it never
  writes the desktop's GSettings. Matching `GtkCssProvider` properties govern
  the application's own CSS media queries. GNOME high contrast is watched
  through `org.gnome.desktop.a11y.interface`; the older prefer-dark property
  is only a compatibility fallback. Adwaita is selected explicitly for
  consistent GTK4 styling across Ubuntu's Yaru installations. The embedded
  voice page inherits the same window colors rather than loading a separate
  dark theme. Primary icon-only controls have explicit AT-SPI accessible
  names. Non-GNOME desktops keep GTK's default appearance detection.
- **Video** — click **Stream** on a chat attachment to start. Click the
  picture to pause or resume, skip ten seconds in either direction, or
  stop to release the stream. The active card uses one GStreamer `playbin`,
  seekable `appsrc` and `gtk4paintablesink`. Install `gstreamer1.0-gtk4`,
  the base and good plugins and a decoder for the clip (e.g. libav for H.264).
  The range cache holds up to four 512 KiB blocks in RAM. No video bytes
  are requested when a chat opens. **Download** and **External player**
  still fetch a full file. See [video playback](api.md#video-playback).
- **Audio** — audio attachments (mp3/flac/wav/ogg/m4a/aac/opus/wma)
  render as a card: big round play/pause button + filename + size,
  opens the file in the desktop's assigned media player (no in-process
  audio decoder).
- **Agent management** — choose a worker and runtime, select a CLI engine
  and configure model, thinking, command approvals, access and features. Inspect activity
  and use the web console to migrate idle teammates. See [CLI setup](cli-agents.md).
- **Skills** — install curated starters across the fleet. Shared copies
  belong to the workspace and private copies to the agent home.
- **Computer use** — watch an agent's browser live (worker-hosted
  browser containers), take over logins, hand control back.

## Conversation and composer reliability

**Send** or Enter queues work. **Steer** sends text to one running CLI
turn. When several teammates can accept guidance, use the target picker.
Pending attachments disable Steer. Send them as a new message. A stale
target never queues a replacement message. Check the thread before
retrying an uncertain request.

On the voice page, press **Steer** while the agent is thinking or speaking
to stop local narration and record guidance. Submit the take for that
same task. Leaving the thread or returning to the roster preserves the
reply destination. See [voice controls](../hive-client/voice/README.md).

- Agent clicks, thread clicks, new-thread creation, and test automation share
  one conversation-activation path. Opening a DM accepts either the canonical
  single-thread response or a legacy `{"threads": [...]}` envelope, but only
  an exact agent-membership match with a non-empty id. It never falls back to
  the first thread: an invalid response leaves the current conversation in
  place and shows an error instead of risking a message to the wrong agent.
- Text and pending attachments are saved separately per thread while the app
  is open. Switching conversations restores that conversation's own draft.
  Send and Enter use the same path; while a send is in flight its controls are
  locked against duplicates. The draft clears only after the hub acknowledges
  a non-empty stored message id. HTTP failures and malformed acknowledgements
  preserve the complete draft for retry.
- `check-messaging-ui` runs an isolated fake-hub/AT-SPI regression through
  the real GTK composer and Send button. It covers long Unicode input,
  direct/enveloped responses, wrong-DM rejection, per-thread drafts and
  attachments, failed sends, invalid acknowledgements, and retries.

## Internals worth knowing

- Poll loop: incremental `?after=<msg_id>` message fetch + activity
  snapshot; dedupe by message id; bubbles render once (no full
  re-render per poll).
- Async: network on worker threads (`run_async`), UI updates posted to a
  main-thread queue with a guaranteed final dispatcher wake. Shared async
  state owns the API client, queue and dispatcher so long requests can finish
  after window closure without touching destroyed widgets; closing disconnects
  the UI handler and drops pending UI jobs. API connection settings are
  mutex-snapshotted per request. Agent-option loading, ownership checks,
  skill creation and task saves stay off the GTK thread. Widget-lifetime
  guards cover deferred touches.
- UiApi (`HIVEMIND_UI_PORT`, default 8481): headless control for tests —
  see [local automation](client_api.md).
- The hub manages placement and vault grants. Native CLI credentials live
  in the agent account. The desktop never needs a model credential.
