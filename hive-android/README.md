# hive-android — HiveMind Voice

Tap a teammate to talk. Tap the chat bubble for the default DM.
Open **Threads** on the roster or inside chat for the full conversation
list, including groups, routines and additional chats with the same agent. The app uses the [hub API](../docs/api.md) independently of
the teammate's CLI engine. See the [Android guide](../docs/android.md).

- **STT** uses on-device whisper.cpp. AudioRecord feeds tiny.en for live
  partials and base.en for the final pass. Silence does not end recording.
  The [dependency script](fetch-deps.sh) stages the native sources and models.
- **TTS** uses the bundled Kokoro-82M model through audio.cpp and JNI.
  The app streams sentence audio to AudioTrack and includes eSpeak-ng
  for phonemization. It requires no Android speech service or network.
  The app reports a playback error if local synthesis fails.
- **Voice halo** — `app/src/main/cpp/sphere_renderer.cpp` connects Android
  OpenGL ES 2.0 to [the shared renderer](../hive-common/include/hivemind/VoiceHalo.h).
  The inner ring follows mic and playback levels. See [voice animation](../docs/android.md)
  for state colours, timing and playback levels.
- **Roster**: agents are grouped by their hive-worker; online workers
  sort first and expand, offline workers collapse to a greyed-out
  header (tap to peek — their agents are inert while the worker is down).
- **Hub**: plain REST (same as hive-client) — `GET /api/agents`,
  `GET /api/workers` (online flags drive the grouping above),
  `POST /api/threads` (`reuse_dm:true` reopens the 1:1),
  `POST/GET …/messages`, `GET …/activity`, `POST …/steer`, `POST …/cancel`.
  Auth: `Authorization: Bearer <key>` (mint one via the hub's
  `/api/keys` — `agent` scope is enough).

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

## Per-agent voices

Long-press an agent card to open the 28 English Kokoro voices. Tap to
sample and long-press to save a voice for that agent. Missing or retired
voice IDs use `af_heart`. Each sentence keeps the voice chosen when queued.

### On-device speech test

On a connected test phone with the matching debug APK installed, run
the following from `hive-android`. The test restarts the app and plays two
short fixed phrases. It does not use a microphone, hub or user messages.

```sh
./gradlew :app:assembleDebugAndroidTest
adb install -r app/build/outputs/apk/androidTest/debug/app-debug-androidTest.apk
adb shell am instrument -w com.hivemind.voice.test/com.hivemind.voice.KokoroSmokeTest
```

Expect `Kokoro playback passed`. Check the `HiveTts` log for `af_heart`
then `bm_george` and two successful playback completions.

For a silent layout check, substitute this last command. It measures both
Android usage strips with three and four sample Kimi limits at 100%.

```sh
adb shell am instrument -w -e check usage com.hivemind.voice.test/com.hivemind.voice.KokoroSmokeTest
```

Use `-e check playback` in place of `-e check usage` for a silent
AudioTrack check covering holds, queued playback, interruption and restart.

For the duplicate narration regression, set `AGENT_ID` to an idle test
agent's UUID. The test opens the DM and marks it read. It injects local
progress and a complete reply, holds the speech queue and then supplies
the saved reply. Expect `queued live=1 after final=1`. It sends no chat
message and discards the test audio before playback.

```sh
adb shell am instrument -w -e narrationAgent "$AGENT_ID" com.hivemind.voice.test/com.hivemind.voice.KokoroSmokeTest
```

For an audible animation check on an idle, configured test account, set
`AGENT_ID` to the target agent UUID. This opens and marks the DM read,
speaks a fixed local phrase and measures the rendered ring on the GL
surface. It does not send a chat message or record from the microphone.

```sh
adb shell am instrument -w -e haloAgent "$AGENT_ID" com.hivemind.voice.test/com.hivemind.voice.KokoroSmokeTest
```

Expect a return to idle, at least 13 measured frames, a peak above 0.65
and a ring radius change above 10 on a scale with half-width 120.

## Speech loudness and volume

Kokoro chunks are RMS-normalized for consistent voices, with a peak-safe
gain cap rather than hard per-sample clipping. `PcmPlayer` also reads the
assistant-stream volume and applies a square-root playback-gain curve:
`sqrt(current / maximum)`. Maximum device volume therefore permits full
normalized output, while low settings add extra headroom reduction. The
`android.media.VOLUME_CHANGED_ACTION` receiver updates the active `AudioTrack`
immediately when a volume key changes; speech does not need re-synthesis.

Run the dependency-free native loudness regression tests with:

```bash
c++ -std=c++17 -Wall -Wextra -Wpedantic -Werror \
  tests/test_loudness.cpp -o /tmp/hive-test-loudness
/tmp/hive-test-loudness
```

## Avatars

Roster rows and the voice screen show the same creature avatars as the
GTK client / web UI. Resolution mirrors hive-client exactly: the stored
`avatar` field when it's in the set, else a stable MurmurHash64A of the
agent name (bit-for-bit parity with the client's std::hash<string>),
else the user silhouette. PNGs are 192px rasters of the client's SVGs
in `assets/avatars/` (regenerate:
`for f in ../hive-client/data/avatars/*.svg; do rsvg-convert -w 192 -h 192 -o app/src/main/assets/avatars/$(basename $f .svg).png $f; done`).

## UI flow

```
agent list → tap agent → voice screen
IDLE ──tap TALK──▶ LISTENING ──tap SEND──▶ THINKING ──first sentence──▶ STREAMING ──▶ IDLE
                     │                   │                    │ tap: cut off → LISTENING
                     └────────── ✕ cancel anywhere ───────────┴──▶ IDLE
```

- LISTENING: one continuous capture with no silence detection at all —
  pause to think as long as you like; it ends only when YOU tap SEND
  (send it) or ✕ (discard it). Live transcript tail in the status line.
- THINKING → STREAMING: the hub's live turn partial (same task_delta
  stream the desktop client's live chunks come from) is sentence-chunked
  and queued for speech every 700 ms, so the agent starts speaking
  from its first sentence; the remainder is flushed at turn end.
- The hub adds a spoken-reply hint to voice input. Replies pass a
  speech sanitizer (SpeechText.forSpeech) as a safety net before TTS.
- STREAMING: big button = interrupt — cuts the reply, cancels the turn,
  and drops straight back into recording; ✕ stops to idle.
- The voice screen holds FLAG_KEEP_SCREEN_ON for the whole session, so
  the phone can't lock mid-rant, mid-think, or mid-reply.
- **Steer** in text chat sends guidance to the current eligible task.
  In voice mode, tap **Steer**, record, then submit with the main button.
  **Send** queues a new message. Accepted guidance and replies stay in the
  DM. Check the thread before retrying a timeout. [API details](../docs/api.md#steering)

## Build

The deployment build used JDK 17, Android SDK platform 35 and NDK
`27.0.12077973` (side-by-side). On this rig the SDK is in `~/Android/Sdk`.

```bash
./fetch-deps.sh   # one-time: whisper.cpp/audio.cpp sources + on-device models
export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
export ANDROID_HOME=~/Android/Sdk
./gradlew assembleDebug
# → app/build/outputs/apk/debug/app-debug.apk  (~114 MB)
```

ABIs: `arm64-v8a` (phones), `x86_64` (emulator/Waydroid).

## Install & run

```bash
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

Enter your HTTPS hub origin and API key in Settings. Grant microphone
permission for voice input. Use a reachable proxy for an off-device hub.
The server's default bind address is loopback.

## Notes / caveats

- **Waydroid**: STT and Kokoro TTS (including eSpeak-ng) are
  self-contained for the bundled x86_64 ABI, so neither requires GMS or a
  system speech service.
- cleartext HTTP is permitted in the manifest for LAN hubs; the default
  URL is TLS.
- Third-party code: whisper.cpp and audio.cpp/Kokoro native sources,
  eSpeak-ng, and models are fetched/vendored for the app; retain their
  respective upstream licenses. The app shell otherwise uses framework Views,
  org.json, and kotlin-stdlib.

### Selected-thread image check

With the test APK installed, set `THREAD_ID` to an approved test conversation
whose newest messages include an image. This silent test opens that thread,
marks it read, checks history after a live poll, and waits for an inline
drawable. It sends no messages. Expect `Thread history and inline image passed`.

```sh
adb shell am instrument -w -e imageThread "$THREAD_ID" com.hivemind.voice.test/com.hivemind.voice.KokoroSmokeTest
```

### Streaming video check

Use a fresh, silent, 36-second H.264 MP4 test pattern with changing colours,
keyframes every second, and several MiB of data. Put it on the selected worker
as `attachments/<test-id>/seek-test.mp4`. Use that full relative path as
`VIDEO_PATH` and the registered worker name as `WORKER`. With both debug
APKs installed, the instrumentation displays a temporary chat row, taps it,
checks the rendered frame and partial transfer, seeks to 25 seconds and
closes the player. No message is posted. Expect `Video passed`. Remove the
fixture on the worker afterwards.

```sh
adb shell am instrument -w -e videoPath "$VIDEO_PATH" -e videoWorker "$WORKER" com.hivemind.voice.test/com.hivemind.voice.KokoroSmokeTest
```

### Android share sheet check

Use the test APK with a disposable PNG and MP4, each in the worker's
attachment directory. Set `MEDIA_PATH` to the selected fixture and `WORKER`
to the worker name. This opens the real Android share sheet. Dismiss it
without selecting a recipient. Compare the printed SHA-256 with the original.
For a video large enough to cancel, add `-e cancelShare true` on Android 10+
to check that cancelling discards the partial file and skips the chooser.

```sh
adb shell am instrument -w -e sharePath "$MEDIA_PATH" -e videoWorker "$WORKER" com.hivemind.voice.test/com.hivemind.voice.KokoroSmokeTest
```
