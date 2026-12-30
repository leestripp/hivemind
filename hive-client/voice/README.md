# Integrated voice module

ChimpFlow voice for the single native `hive-client` desktop app. The
`hive_voice_ui` library lives here and is linked directly into the main
client; there is no separate voice executable, application ID, desktop
launcher, roster, or debug shell.

Tap **Talk**, speak, then **Send** to queue a message. The entire
transcript is sent as one input. TTS narration splits replies into sentences.

While a CLI turn accepts guidance, **Steer** pauses narration and starts
a recording bound to that task. Submit the take with the main button.
The hub records accepted guidance in the DM without scheduling another
turn. An expired target cannot redirect the take to a newer turn. Check
the conversation after a timeout. **Back** closes the voice page while
the agent continues in the same DM. See [steering](../../docs/api.md#steering).

## Voice animation

Left-click an agent to open voice when ChimpFlow is available. Right-click
opens the context menu. Moving the selection alone leaves voice closed.

[VoiceHalo.h](../../hive-common/include/hivemind/VoiceHalo.h) holds the
shared shaders, palette, level history and animation timing. The two
clients upload the geometry once per GL context. Each frame draws the
honeycomb field, woven ribbons and swarm in three passes. The inner
ring mirrors recent level samples. The renderer retains no audio.

The targets are 20 fps at rest, 30 during transcription or thinking and
60 while listening or speaking. The GTK frame clock skips hidden pages.
With EGL and GLES development packages, `test_voice_halo` exercises the
Android shader variant on a headless surface. See
[the pointer test](../tests/voice_back_ui_regression.py) for Xvfb checks.

## Build

Built as part of the top-level HiveMind CMake tree with
`-DHIVEMIND_BUILD_CLIENT=ON`:

```sh
cmake -S . -B build
cmake --build build --target hive-client -j$(nproc)
```

## Runtime dependencies

1. **Audio I/O** — `libpipewire-0.3-dev` (Debian/Ubuntu). Without it the
   module compiles a null backend and reports unavailable mic/speaker I/O.
2. **ChimpFlow voice service** — local TTS+STT gateway at
   `http://127.0.0.1:8090` (audio.cpp Kokoro-82M + whisper.cpp behind an
   OpenAI-compatible API by default. The transcript still goes to the hub).
   - URL: `CHIMPFLOW_URL` env var (default `http://127.0.0.1:8090`)
   - API key: `CHIMPFLOW_KEY` env var, or the existing
     `~/.config/hive-client-voice/chimpflow.key` file (mode 600)
   - Models: `GET /v1/models`; the persisted `tts_model` preference is
     sent per utterance. An empty selection uses the gateway default
     (Kokoro-82M) rather than a hardcoded legacy engine id.
   - Voices: `GET /v1/voices?model=<model-id>`; speaker ids are
     model-scoped. Settings offers a TTS model dropdown and refreshes
     each agent's voice choices when the model changes. **Reconnect**
     tests the currently typed address/port/key and reloads both catalogs
     without saving first.

The old configuration directory name is retained deliberately so existing
voice preferences and per-agent speaker choices continue to work.

## Integrated behavior

Selecting an agent opens or reuses its DM and, when ChimpFlow is healthy,
opens `VoiceView` in the left panel while keeping the DM visible. Back
restores Agents/Threads without losing the DM. Hub connection settings come
from the main client. Voice inherits the main GNOME dark/light/high-contrast
appearance. The page shows the scoped shortcut and live ChimpFlow health.

Automatic voice narration is scoped STRICTLY to the selected agent's DM
(`thread_id_`). Steer records guidance for the current live turn.
The hub persists accepted guidance in that same conversation.
Optional agent-state announcements contain no message
bodies and are disabled by default.

Readable agent chat bubbles also have a Play button. It uses an independent
narration engine owned by `HiveWindow`, reads the exact stored message with
the sender's configured voice, and interrupts previous bubble narration when
another Play button is clicked. It runs independently of `VoiceView`'s sink.

**Super+Alt+Backspace** invokes the exact Talk button action through the XDG
GlobalShortcuts portal. The session exists only while voice is open: Back,
thread changes, and window close explicitly unbind it. Ordinary chat never
owns this global shortcut.

## Layout

| file | role |
|------|------|
| `src/VoiceView.*` | the voice session — desktop voice controls (poll ticks, cancel-confirm, steer, interrupt-and-talk) |
| `src/SttEngine.*` | mic capture + SEND-time transcription via ChimpFlow |
| `src/TtsEngine.*` | ChimpFlow sentence queue, epoch stop model |
| `src/ChimpFlowClient.*` | ChimpFlow gateway HTTP client (TTS WAV, STT multipart) |
| `src/WavCodec.h` | WAV decode/encode + resample to the 16 kHz mono contract |
| `src/SphereArea.*` | GTK frame scheduling and GL context lifecycle (GLSL 330, epoxy) |
| `src/Audio*.*` | PipeWire 16 kHz mono capture/playback + null fallback |
| `src/ApiClient.*` | hub REST (`/api/agents`, threads, activity, cancel) |
| `src/SpeechText.*` | TTS hygiene (clause split, fillers, CJK punctuation) |
| `src/AgentStateAnnouncer.*` | roster edge announcements ("Scout is online") |
| `data/voice.ui` | GTK builder UI for the embedded voice page (gresource) |

## Tests

`test_speech_text`, `test_transcript_text`, `test_announcer`,
`test_voice_turn_logic`, `test_api_client_activity`, `test_tts_tag_ledger`,
`test_prefs`, `test_avatars`, `test_wav_codec`, and `test_audio_common`
(run via ctest from the top-level build). `test_speech_text` also covers
full-message chunking, UTF-8-safe splitting for bubble narration, and
live/final narration credit after progress commentary.


## Turn activity scopes

A voice session streams reply text from the selected agent's DM, but its
lifetime follows the main HiveWindow roster snapshots (`GET /api/agents`),
delivered through `VoiceView::updateAgents`. The voice view makes no separate
roster or `/api/agents/activity` requests. During agent-to-agent relays the
DM can be idle while the agent is still working in another thread; the shared
roster keeps the voice turn active until that agent is ready across all
threads. `test_voice_turn_logic` covers shared busy/ready, stale-DM and
first-snapshot fallback transitions.

A stored final DM message can arrive after the roster is already ready. That
idle-start narration is marked complete before playback, and each shared
ready snapshot kicks a final poll only if a streaming narration still needs
one. It must never poll Thinking: that phase includes STT transcription and
the HTTP post, so an early ready transition there would discard the user's
voice message. `test_voice_turn_logic` covers that send regression. Normal
`toIdle("")` also clears stale status text instead of preserving "Replying…".

### Live/final narration de-duplication

The live activity partial can contain progress commentary that is not part
of the stored final message. Therefore final-message credit is NOT a common
prefix of the two complete strings: the stored final may begin later in the
live text. `speech::finalNarrationCredit` finds the final message's already
narrated prefix at the end of the live feed (including a fully narrated
final after progress text). Only the unheard suffix is queued. This avoids
re-reading long reports at turn completion while preserving a genuinely
unheard final tail. Regression coverage includes ordinary prefix alignment,
progress-before-final, partial final text, repeated prefixes, and no match.

TTS completion is tracked by exact utterance tag, so late playback callbacks
from a stopped turn cannot consume a newer turn's outstanding count. Once
the hub is idle, a silent audio drain is bounded to 75 seconds (longer than
the 60-second TTS request timeout); an orphaned drain logs and returns to
idle instead of leaving the Stop control up forever. The main client's UiApi
(`GET /ui/state`) exposes the current `voice_phase`, `voice_status` and
related voice-page state for diagnostics; there is no separate debug shell.

PipeWire playback uses each WAV's native sample rate. When the next
utterance has a different rate, old-rate audio now drains before the stream
is reopened; closing early used to discard queued PCM and its completion
tags. Queued items also carry a stop/clear generation so cancelled audio
cannot reappear while a rate change waits. A 24 kHz to 16 kHz null-sink
regression test verifies that both utterance-completion tags arrive.
