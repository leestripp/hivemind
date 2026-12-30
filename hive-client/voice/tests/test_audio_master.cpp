#include "AudioCommon.h"
#include "AudioPlayback.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

using namespace std::chrono_literals;

TEST_CASE("mute does not stop playback or completion tags", "[audio]") {
    hv::setMasterVolume(1.0f);
    hv::setMasterMuted(true);

    hv::AudioPlayback playback;
    playback.start();
    std::mutex mutex;
    std::condition_variable done;
    std::uint64_t completed = 0;
    playback.setOnTagDone([&](std::uint64_t tag) {
        {
            std::lock_guard lock{mutex};
            completed = tag;
        }
        done.notify_one();
    });

    playback.submit(41, hv::Pcm16(1600, 1000), 16000);
    {
        std::unique_lock lock{mutex};
        REQUIRE(done.wait_for(lock, 2s, [&] { return completed == 41; }));
    }
    REQUIRE(hv::masterMuted());
    REQUIRE(hv::masterGain() == 0.0f);

    // Unmute is equally independent of playback lifecycle: the same queue
    // accepts and completes the next utterance without restart or resume.
    hv::setMasterMuted(false);
    playback.submit(42, hv::Pcm16(1600, 1000), 16000);
    {
        std::unique_lock lock{mutex};
        REQUIRE(done.wait_for(lock, 2s, [&] { return completed == 42; }));
    }
    playback.stop();
}

TEST_CASE("speech meter tracks playback and pauses across real output buffers", "[audio]") {
    // Meter before the master gain. Keep the fixture inaudible on a real rig.
    hv::setMasterMuted(true);
    std::atomic<bool> held{true};
    hv::AudioPlayback playback;
    playback.setHoldProbe([&] { return held.load(); });
    playback.start();
    hv::Pcm16 phrase(24000, 0);
    std::fill_n(phrase.begin(), 7200, 4800);
    std::fill_n(phrase.begin() + 14400, 7200, -4800);
    playback.submit(50, std::move(phrase), 24000);
    std::this_thread::sleep_for(100ms);
    CHECK(playback.level() == 0.f);
    held = false;
    int transitions = 0;
    const auto end = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < end && transitions < 4) {
        const float value = playback.level();
        if (transitions % 2 == 0 ? value > .6f : value < .1f) ++transitions;
        std::this_thread::sleep_for(5ms);
    }
    playback.stop();
    hv::setMasterMuted(false);
    REQUIRE(transitions == 4);
    REQUIRE(playback.level() == 0.f);
}
