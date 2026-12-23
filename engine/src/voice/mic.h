// Microphone loudness for games (GamicEngineAPI mic_*): how loud the player is right now (karaoke, a shout),
// as the peak amplitude 0..1 of the latest input, -1 while the microphone is closed or unavailable.
// Backends: an AVAudioEngine input tap on Apple platforms (mic_apple.mm), getUserMedia + an AnalyserNode in
// the browser (mic.cpp). Headless runs simulate it: open succeeds and the level comes from scenario
// {"mic_level": x} events and the debug server ({"cmd": "mic", "level": x}).
#pragma once

#include <atomic>

namespace gamic {

class MicMeter
{
public:
    MicMeter() = default;
    ~MicMeter();
    MicMeter(const MicMeter&) = delete;
    MicMeter& operator=(const MicMeter&) = delete;

    // Headless: no microphone; the level comes only from set_level (scenarios, the debug server).
    void set_simulated(bool simulated) { simulated_ = simulated; }

    // Starts measuring (the first time, the platform may ask the player for permission). Returns false when
    // there is no microphone, or permission was refused before.
    bool open();
    void close();

    // The latest peak amplitude 0..1; -1 while closed or unavailable.
    float level() const { return open_ ? level_.load() : -1.0f; }
    bool is_open() const { return open_; }

    // Call on the main thread every tick (the browser backend reads its analyser here).
    void poll();

    // Backends (any thread) and the simulated meter: the latest peak amplitude, 0..1.
    void set_level(float level) { level_ = level; }

    // Backends: the microphone could not be opened (permission refused, no device).
    void failed()
    {
        open_ = false;
        level_ = -1;
    }
    void* backend = nullptr; // the platform's handle, owned by the backend

private:
    bool simulated_ = false;
    bool open_ = false;
    [[maybe_unused]] bool reported_ = false; // a build without voice: said so once
    std::atomic<float> level_{0};
};

// Backend hooks: mic_apple.mm, or mic.cpp (Emscripten; the fallback has no microphone).
bool mic_backend_open(MicMeter& meter);
void mic_backend_close(MicMeter& meter);
void mic_backend_poll(MicMeter& meter);

} // namespace gamic
