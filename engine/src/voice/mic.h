// Microphone loudness for games (GamicEngineAPI mic_*): how loud the player is right now (karaoke, a shout),
// as the peak amplitude 0..1 of the latest input, -1 while the microphone is closed or unavailable.
// Backends: an AVAudioEngine input tap on Apple platforms (mic_apple.mm), getUserMedia + an AnalyserNode in
// the browser (mic.cpp). Headless runs simulate it: open succeeds and the level comes from scenario
// {"mic_level": x} events and the debug server ({"cmd": "mic", "level": x}).
#pragma once

#include <atomic>

namespace gamic {

class MicMeter {
public:
    MicMeter() = default;
    ~MicMeter();
    MicMeter(const MicMeter&) = delete;
    MicMeter& operator=(const MicMeter&) = delete;

    void set_simulated(bool on) { simulated_ = on; }
    bool open();    // false when there is no microphone (or permission was refused before)
    void close();
    float level() const { return open_ ? level_.load() : -1.0f; }
    bool is_open() const { return open_; }
    void poll();    // main thread, every tick (the browser backend reads its analyser here)

    void set_level(float v) { level_ = v; }        // backends (any thread), and the simulated meter
    void failed() { open_ = false, level_ = -1; }  // a backend that could not get the microphone
    void* backend = nullptr;

private:
    bool simulated_ = false;
    bool open_ = false;
    std::atomic<float> level_{0};
};

// Backend hooks: mic_apple.mm, or mic.cpp (Emscripten; the fallback has no microphone).
bool mic_backend_open(MicMeter& m);
void mic_backend_close(MicMeter& m);
void mic_backend_poll(MicMeter& m);

} // namespace gamic
