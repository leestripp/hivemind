# hive-android — voice-first Android client

The [Android app](../hive-android/README.md) uses the [hub API](api.md)
for roster, voice transcripts, text, activity and media. Speech processing
runs on the device. CLI accounts and model execution stay on workers.

## Finding a conversation or image

Tap **Threads** on the roster or at the top of chat. The list comes from
the hub and shows all conversations in activity order, including additional
one-to-one chats, groups and routines. Pick the title to open that exact
conversation. The thread screen is text-only. **Back** returns to the list.
**Send** and **Steer** act on the displayed thread. Steer requires one
unambiguous active target. An unavailable thread never redirects a typed
message into the default chat.

Tapping an agent still opens **Talk**. Its chat bubble opens the default
one-to-one conversation. Messages and attachments update independently
of narration. Tap an image to enlarge it. **Load earlier messages** pages
backward in conversations with more than 300 messages. The first download
needs the worker online. See [generated images](cli-agents.md#generated-images-in-a-thread).

## Share an image or video

Tap **Share** below the attachment or at the top right of its viewer.
Choose the destination in the Android share sheet. Compatible apps and
attachment limits depend on the device, messaging service and media type.

Pictures use the cached original when available. Watching a video still
streams on demand. Sharing a video pauses playback and fetches the complete
file in bounded ranges into private cache. Cancel or leave the app during
preparation to discard the partial copy. An offline worker can prevent sharing.

AndroidX `FileProvider` grants temporary read access to one `content://` URI.
Only `cacheDir/shared-media/` is configured. The intent carries the file,
its display name and media type. No worker URL, token or chat text is attached.
The app removes staged files older than 24 hours at launch and before another
share. Android may reclaim cache earlier. The destination app controls any
copy it saves or sends.

## Per-agent settings

Tap an online agent’s name or avatar to open voice, then tap Chat for text.
The model and thinking level selectors use the connected CLI’s catalog.
Tap the gear beside an agent to edit its [CLI profile](cli-agents.md#agent-settings).
Long-press still opens voice selection. Saving changes only that agent’s CLI
preferences. Both voice and text show a usage strip. Tap it for details.
Kimi can show `5h`, `Weekly` and `Monthly`, plus `Code/mo` when the CLI
reports a separate monthly coding limit. Both strips wrap after two limits
and expand vertically. The details include reset times when supplied.
One-time approvals appear on the roster and in the selected conversation.

## Send, Steer and Stop

The voice page and text overlay share the selected agent's DM. **Send**
queues a message. During a steerable turn, type guidance and tap **Steer**
in text chat, or select **Steer** on the voice page to record a take for
that task. Submit the take with the main button. The server records
accepted guidance on the same thread. Stale guidance is rejected. If a
request times out, check the conversation before trying again.

Steer keeps the current work running. The normal interrupt control during
playback cancels the turn and starts a fresh recording. See the
[steer contract](api.md#steering).

## What it does

- **Roster** — agent info cards: 64 dp creature avatar, large name,
  two-line role, and a live-state pill (ready/busy) on a rounded dark
  card. Avatar resolution is identical to the other clients: the stored `avatar` field when it
  is in the set, else a stable MurmurHash64A of the agent name into the
  20-name list (bit-for-bit parity with the client's
  `std::hash<string>`), else the human portrait. PNGs are 192 px
  rasters of `hive-client/data/avatars/` bundled in assets.
- **Voice session** — the shared voice halo runs in an OpenGL ES 2.0
  surface with a C++/NDK adapter. TALK starts recording, SEND queues a new message and ✕
  cancels. Steer records guidance for a running CLI turn.
  Tap once to talk, tap again to send; while the agent speaks, the big
  button is an interrupt — cut it off and drop straight back to
  recording. ✕ discards the take or cancels the turn
  (`POST /api/threads/:id/cancel`).
- **Continuous recording** — STT is on-device whisper.cpp fed by our own
  AudioRecord pipeline: quantized tiny.en supplies live sliding-window
  partials and base.en performs the final pass on SEND. There is NO
  endpointer: silence never stops a take — only SEND or ✕ does. No
  platform SpeechRecognizer is used (its silence auto-end, restart
  throttling, and start/stop cues are why the app went on-device).
- **Streaming TTS** — the hub's live turn partial (the same task_delta
  stream the desktop client's chunks come from, via
  `GET /api/threads/:id/activity`) is sentence-chunked every 700 ms and
  synthesized on-device by Kokoro-82M/audio.cpp through JNI, with PCM
  playback through AudioTrack. Kokoro's eSpeak-ng phonemizer and data are
  bundled for fully offline speech. Speech waits for the local model
  even on cold start. If a request fails the app reports an error.
  The agent starts speaking from its first sentence. Chunks are cut
  only at safe sentence boundaries (the still-growing tail is never
  read mid-word). When the saved answer arrives, Android matches it
  against speech already queued, including answers that followed a live
  progress update. Only the unheard remainder goes to Kokoro. The hub
  adds voice guidance to the prompt and the app
  sanitizes replies for speech. Text and voice share the same thread.
  Use **Send** for a queued turn or **Steer** for guidance on a live one.
- **Per-agent voices** — long-press an agent card for the 28 English
  Kokoro voices. Tap to preview and long-press to save for that agent.
  Unset or obsolete choices use `af_heart`. The preview, agent activity
  announcements and replies share the same offline audio.cpp queue.
  See the [device test](../hive-android/README.md#on-device-speech-test).
- **Voice animation** — a blue halo rests between turns. Cyan particles
  drift inward while listening, violet folds mark transcription, amber
  waves circulate while thinking and mint particles travel outward during
  playback. The inner ring mirrors about 1.4 seconds of recent mic or
  playback levels. During speech, the ring and particles follow 20 ms
  windows of Kokoro audio at the AudioTrack playback head. The app keeps
  the spoken state until the final frame plays. The animation targets
  20 fps at rest, 30 during
  transcription or thinking and 60 while listening or speaking. Rendering
  pauses in text mode and when the activity pauses. The voice screen holds
  `FLAG_KEEP_SCREEN_ON` for the session.

- **Text chat** — chat icon right of TALK opens the full thread over the
  halo (the voice session stays active underneath). The composer offers Send and Steer alongside message
  history. BACK or the top-left arrow returns to voice. Agent
  attachments render inline: images fitted to the preview, videos as
  a Stream card with ▶, audio as cards (large ▶ + filename + size). Tap for the
  fullscreen viewers.
- **Fullscreen media** — one in-activity overlay hosts the viewers:
  pinch-zoom/pan image viewer (fit-centre on open), a TextureView video
  player (letterboxed fit, tap for controls, BACK stops instantly), and
  an audio player with a 112dp play/pause, seek bar, and an OpenGL ES
  waveform visualizer fed real samples from android.media.audiofx
  Visualizer (pseudo-wave fallback). Audio autoplays; BACK closes any
  viewer and releases its player.

## Notification relay

In Settings, turn on **Share notifications silently**, grant Android
Notification Access and choose a recipient. The agent sees updates from
other apps in its direct thread via `POST /api/notifications`. This can
include sensitive content and existing notifications still in the shade.
Selecting **(not shared)** disables delivery. Ongoing events, group
summaries, empty notifications and HiveMind itself are excluded.

The listener never speaks notification text. Agent state announcements
and voice replies have independent controls. Successful deliveries are
deduplicated using up to 120 saved fingerprints. A failed delivery may
retry if Android presents the notification again.

## Build & install

- Toolchain: JDK 17 (verified locally), Android SDK platform 35 and the side-by-side
  NDK `27.0.12077973` expected by `fetch-deps.sh`; the Gradle wrapper is committed. One-time
  `./fetch-deps.sh` pulls the whisper.cpp/audio.cpp native dependencies,
  on-device STT/TTS models, and Termux's eSpeak-ng build (all large or
  generated files are gitignored). It also builds the tiny local
  `libpcaudio` playback stub and bundles the NDK C++ runtime for both
  ABIs.
- `./gradlew assembleDebug` → `app/build/outputs/apk/debug/app-debug.apk`
  (includes native libraries and models for arm64-v8a and x86_64).
- Run `adb install -r app/build/outputs/apk/debug/app-debug.apk` from
  `hive-android/`. Configure the actual HTTPS hub origin and an agent-scope
  API key. A remote device cannot reach the hub's default loopback listener
  directly. Grant microphone permission for voice use.

## Internals worth knowing

- **Media overlay discipline** — the overlay (mediaOverlay in
  activity_voice.xml) holds at most ONE viewer and always release()s the
  outgoing view BEFORE detach (an orphaned player keeps playing with no
  controls). Attachment opens are guarded against double-tap during the
  download (one in-flight open per attachment). MediaController shows on
  single-tap only — shown controllers eat BACK.
- **Attachment cache** — cacheDir/attachments/<thread>/<pathhash>-<name>;
  image and audio downloads use a temporary file and rename on completion. Video playback
  uses a seekable `MediaDataSource` with four 512 KiB blocks in RAM. Tap
  the card to play, tap the picture for pause and seek controls, and close
  the viewer or leave chat to stop. Only a previously saved file can supply
  a poster before playback. The worker must stay online. Codec support
  depends on the device. See [video playback](api.md#video-playback).

- **Kotlin shell** — framework Views, org.json, kotlin-stdlib and AndroidX
  Core for FileProvider. Native code does the interesting work: `libsphere.so` (GL
  renderer), whisper.cpp STT, and audio.cpp/Kokoro synthesis through
  JNI. Native libraries/models are bundled for arm64-v8a and x86_64.
  `KokoroTts` loads libc++_shared, the no-op pcaudio stub, eSpeak-ng,
  audiocpp, then the JNI bridge; the JNI sets `AUDIOCPP_ESPEAK_DATA` to
  the extracted data directory so eSpeak never falls back to its
  nonexistent build-time path. The zipped data asset is extracted with
  tmp+rename and self-heals if `phontab` is missing or not a file.
- **SttEngine contract** — start/stop/discard/destroy + transcript +
  listening, with level/transcript/stopped callbacks. A session
  generation counter kills the zombie-capture class: a capture start
  queued on the engine worker can never fire after a cancel (that bug
  made TALK a dead button until fixed).
- **Threading** — mic capture on its own thread, model load on a
  HandlerThread, hub I/O on a single-thread executor, every view touch
  on the main Handler.
- **GL lifecycle** — the native renderer rebuilds on every
  `onSurfaceCreated`: GL objects belong to one context, so a second
  VoiceActivity after BACK would otherwise draw with the first
  activity’s dead handles. A preserved EGL context retains its resources across sleep.
- **DM + turn flow** — mirrors the client: `POST /api/threads` with
  `reuse_dm:true`; the turn loop advances a `lastMessageId` cursor over
  `messages?after=`; the idle watch resumes from the same cursor, so a
  message is never spoken twice.
- **Waydroid** — STT and Kokoro TTS (including eSpeak-ng) work
  with the bundled x86_64 libraries and need no GMS/system speech
  service.
- **Accessibility services** — TalkBack (or anything grabbing transient
  audio focus) fights the mic and makes single taps focus-only. adb
  `input tap` bypasses it, so automated taps pass while physical taps
  fail — when tap behaviour diverges between adb and fingers, check
  `settings get secure accessibility_enabled` FIRST.
