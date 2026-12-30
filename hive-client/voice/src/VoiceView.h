#pragma once

#include "AgentStateAnnouncer.h"
#include "ApiClient.h"
#include "Prefs.h"
#include "SphereArea.h"

#include <gtkmm.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hv {

class AudioCapture;
class AudioPlayback;
class SoundFx;
class SttEngine;
class TtsEngine;

// Voice session with one agent — the 1:1 port of VoiceActivity.kt.
//
// Big round button: tap once to talk, tap again to send; while the
// agent speaks it becomes an interrupt (cut off → straight back to
// recording). Small side button: cancel / do not send.
//
// IDLE ─tap─▶ LISTENING ─tap─▶ THINKING ─first sentence─▶ STREAMING
//   ─speech done─▶ IDLE; ✕ cancel anywhere → IDLE.
// A page (Gtk::Box, builder root voiceRoot), not a window: MainWindow
// slides it over the roster and destroys it on < Back.
class VoiceView : public Gtk::Box {
 public:
    VoiceView(BaseObjectType* cobject,
                const Glib::RefPtr<Gtk::Builder>& builder, Prefs& prefs,
                AgentInfo agent);
    ~VoiceView() override;

    // < Back pressed — MainWindow pops to the roster and destroys us.
    sigc::signal<void()>& signal_back() { return signal_back_; }

    // Main-client roster snapshots (GUI thread). This is the ONLY source of
    // agent-wide busy/ready state; VoiceView makes no roster activity calls.
    void updateAgents(const std::vector<AgentInfo>& agents);

    // Diagnostic hooks (main-client UiApi and integration tests).
    std::string debugAgentName() const { return agentName_; }
    std::string debugPhaseName() const;
    std::string debugStatusText() const;
    bool debugTurnDone() const { return turnDone_; }
    int debugTtsOutstanding() const;
    bool debugTtsSpeaking() const;
    bool debugAgentBusy() const {
        return haveSharedAgentBusy_ && sharedAgentBusy_;
    }
    bool debugCancelVisible() const {
        return cancel_ && cancel_->get_visible();
    }
    bool debugTalkSensitive() const { return talk_ && talk_->get_sensitive(); }
    std::string debugTalkLabel() const {
        return talk_ ? std::string{talk_->get_label()} : std::string{};
    }
    void debugSay(const std::string& text);  // as if STT produced it

    // What the TALK button does — same debounce + phase switch. Used by
    // the button and the XDG global shortcut (portal Activated signal).
    void toggleTalk();
    void debugSetSphere(SphereState state, float level);
    void debugSetSphereLevel(float level);
    std::string debugSphereStats() const;
    void debugSphereShot(const std::string& path);

 private:
    enum class Phase { Setup, Idle, Listening, Thinking, Streaming };

    struct PendingNote {
        std::string senderId;
        std::string text;
    };

    // -- io plumbing -------------------------------------------------
    void post(std::function<void()> work);  // onto the io thread
    void toUi(std::function<void()> fn);    // back onto the UI thread
    void ioLoop();

    // -- ChimpFlow health (I/O worker -> UI status pill) --------------
    void queueChimpflowHealthCheck();
    void updateChimpflowHealth(bool online);

    // -- setup / phases (UI thread) -----------------------------------
    void openThread();
    void toIdle(const std::string& message);
    void maybeStartListening();
    void sendTranscript();
    void postTranscript(const std::string& text, const std::string& target);
    void sendAndEnterWait(const std::string& text, const std::string& target = "");
    void syncAgentBusyChrome();
    bool reresolveIfThreadGone(const std::exception& e);
    void startIdleNarration();
    void speakNotice(const std::string& text);
    void speakPending();
    void enterStreaming();
    void onEngineStopped(const std::string& msg);
    void interruptAndTalk();
    void cancelCurrent();
    void confirmStopThread();
    void stopAgentAndConfirm();
    void issueCancelAndResync();
    std::string voiceNameFor(const std::string& senderId) const;

    // -- ticks ---------------------------------------------------------
    void scheduleConversationWatch(int ms);
    void schedulePollTick(int ms);
    void scheduleAudioDrainWatch();
    void audioDrainWatchTick();
    void conversationWatchTick();
    void pollTick();
    void handleTick(bool threadBusy, bool agentBusy, bool haveAgentBusy,
                    const std::string& error, const std::string& partial,
                    bool cancelling, int gen, bool grew);

    // -- speech ---------------------------------------------------------
    void drainSpeech(bool flush);
    void speakFinalTail();
    void queueSpeech(const std::string& text);
    void queueSpeechChunk(const std::string& text);
    void startSpeakAnimator();
    void stopSpeakAnimator();
    float ttsLevelNow() const;

    // -- widgets ---------------------------------------------------------
    Prefs& prefs_;
    AgentInfo agent_;
    std::string agentName_;

    Gtk::Image* avatar_ = nullptr;
    Gtk::Label* name_ = nullptr;
    Gtk::Label* status_ = nullptr;
    Gtk::Label* chimpflowStatus_ = nullptr;
    Gtk::Button* talk_ = nullptr;
    Gtk::Button* cancel_ = nullptr;
    Gtk::Button* steer_ = nullptr;
    std::string steer_target_, recording_target_;
    Gtk::Button* back_ = nullptr;
    sigc::signal<void()> signal_back_;
    SphereArea* sphere_ = nullptr;

    // -- engines ---------------------------------------------------------
    std::unique_ptr<AudioCapture> capture_;
    std::shared_ptr<std::atomic<bool>> recording_flag_{
        std::make_shared<std::atomic<bool>>(false)};
    std::unique_ptr<AudioPlayback> playback_;
    std::unique_ptr<SttEngine> stt_;
    std::unique_ptr<TtsEngine> tts_;
    std::unique_ptr<SoundFx> fx_;
    std::unique_ptr<ApiClient> api_;
    std::unique_ptr<AgentStateAnnouncer> announcer_;

    // -- state ------------------------------------------------------------
    Phase phase_ = Phase::Setup;
    std::string thread_id_;
    // Written by HiveWindow roster delivery on the GUI thread; also read by
    // the voice I/O worker when posting a message. No second roster poll.
    std::atomic<bool> sharedAgentBusy_{false};
    std::atomic<bool> haveSharedAgentBusy_{false};
    std::atomic<bool> stopping_{false};
    bool queuedBehindStop_ = false;
    std::string lastMessageId_;
    std::string finalText_;
    std::size_t finalCredit_ = 0;
    std::deque<PendingNote> pendingSpeech_;
    std::string streamText_;
    std::size_t spokenLen_ = 0;
    bool turnDone_ = false;
    long lastProgressMs_ = 0;
    std::size_t lastPartialLen_ = 0;
    std::size_t narrationGiveUpLen_ = 0;
    std::string narratedLive_;  // text already queued from the live partial feed
    std::atomic<long> netFailSince_{0};
    int turnGen_ = 0;
    long lastStatusUpdate_ = 0;
    long lastTalkClick_ = 0;
    sigc::connection speakAnim_;
    sigc::connection conversationConn_;
    sigc::connection pollConn_;
    sigc::connection audioDrainConn_;
    sigc::connection healthConn_;
    // Lifetime guards: the dispatcher drain lambda and the Setup retry
    // timer both capture `this` raw. They must be cancelled in the dtor —
    // VoiceView is destroyed on agent switch / Back, and a callback firing
    // after destruction is a use-after-free (SEGV inside gtkmm).
    sigc::connection uiConn_;
    sigc::connection retryConn_;
    std::atomic<bool> healthQueued_{false};
    long drainSilentSince_ = 0;

    // io worker: a queue of closures drained by one thread; results come
    // back through a Glib::Dispatcher.
    std::mutex ioMutex_;
    std::deque<std::function<void()>> ioQueue_;
    std::condition_variable ioCv_;
    std::atomic<bool> ioRunning_{false};
    std::thread ioThread_;
    Glib::Dispatcher uiDispatch_;
    std::mutex uiMutex_;
    std::deque<std::function<void()>> uiQueue_;

    // TTS speaking-envelope origin.
    std::chrono::steady_clock::time_point speakStart_;
};

}  // namespace hv
