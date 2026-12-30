# hive-android — HiveMind Voice

Select a teammate, speak or type in the same DM and review the reply
there later. The app uses the [hub API](../docs/api.md) independently of
the teammate's CLI engine. See the [Android guide](../docs/android.md).

- **STT** uses on-device whisper.cpp. AudioRecord feeds tiny.en for live
  partials and base.en for the final pass. Silence does not end recording.
  The [dependency script](fetch-deps.sh) stages the native sources and models.
- **TTS**: on-device Kokoro-82M (audio.cpp through JNI) is primary,
  synthesizing streamed sentence chunks to PCM/AudioTrack with per-agent
  voices. eSpeak-ng phonemization and its data are bundled with the app;
  there is no system eSpeak dependency. Android platform `TextToSpeech`
  remains the fallback when the Kokoro model cannot load or an individual
  synthesis fails. This is fully on-device; the app does not call
  ChimpFlow over the network.
- **Voice halo** — `app/src/main/cpp/sphere_renderer.cpp` connects Android
  OpenGL ES 2.0 to [the shared renderer](../hive-common/include/hivemind/VoiceHalo.h).
  The inner ring follows mic and playback levels. See [voice animation](../docs/android.md)
  for state colours, timing and the system TTS fallback.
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

Long-press an agent card → voice picker: single tap samples a voice
("Hi, I'm PA — this is my voice."), long-press selects it for that
agent (Prefs `voice_<agentId>`) — same gesture idiom as the roster.
Kokoro's preset voices are listed once the on-device model is ready;
system-TTS voices remain available as fallback. Selections are per-agent —
every agent can sound different. Sampling sets the voice, then speaks
after a 250 ms beat: setVoice() races an immediately-queued speak()
and the engine can drop the utterance silently.

State announcements use the sender's configured voice. Replies stay in
the originating conversation. Read marks are shared across clients.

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

- **Waydroid**: STT and primary Kokoro TTS (including eSpeak-ng) are
  self-contained for the bundled x86_64 ABI, so neither requires GMS or a
  system speech service.
  Only the platform-TTS fallback needs an installed system TTS engine.
- cleartext HTTP is permitted in the manifest for LAN hubs; the default
  URL is TLS.
- Third-party code: whisper.cpp and audio.cpp/Kokoro native sources,
  eSpeak-ng, and models are fetched/vendored for the app; retain their
  respective upstream licenses. The app shell otherwise uses framework Views,
  org.json, and kotlin-stdlib.
