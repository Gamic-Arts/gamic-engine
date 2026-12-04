// Speech recognition for games (GamicEngineAPI speech_*): one utterance at a time, interim and final results
// with up to kMaxAlternatives transcriptions each, best first. Backends: SFSpeechRecognizer + AVAudioEngine
// on Apple platforms (speech_apple.mm), the browser's SpeechRecognition under Emscripten (speech.cpp).
// Headless runs (scenarios, --serve) simulate a session: start succeeds and results come only from
// scenario events ({"speech": [...]}) and the debug server ({"cmd": "speech"}), so games are testable.
// Results arrive on backend threads and are handed to the game once per tick (begin_tick).
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace gamic {

constexpr uint32_t kMaxSpeechAlternatives = 5;

struct SpeechResult
{
    bool final = false;
    std::vector<std::string> alternatives; // best first
};

enum class SpeechState : uint32_t
{
    Idle = 0,
    Listening = 1,
    Unavailable = 2
};

class Speech
{
  public:
    Speech() = default;
    ~Speech();
    Speech(const Speech&) = delete;
    Speech& operator=(const Speech&) = delete;

    void set_simulated(bool on) { simulated_ = on; } // headless: no microphone, injected results only
    bool simulated() const { return simulated_; }

    // Starts listening for one utterance in `lang` (BCP 47, e.g. "ja-JP"; "" = the system's). False when it
    // cannot (no recogniser on this platform, permission denied): state() is Unavailable and reason() says
    // why.
    bool start(const std::string& lang);
    void stop();
    SpeechState state() const { return static_cast<SpeechState>(state_.load()); }
    std::string reason() const;

    // Called once per tick on the main thread: this tick's results, and the end of an utterance that went
    // quiet.
    void begin_tick(double now_seconds);
    const std::vector<SpeechResult>& results() const { return tick_; }

    void inject(SpeechResult r); // scenarios / debug server: as if heard (any state)

    // backend side (any thread)
    void push(SpeechResult r);
    void ended(const std::string& reason, bool unavailable = false);
    void heard_at(double now_seconds) { last_heard_ = now_seconds; }
    void* backend = nullptr; // platform handle (owned by the backend)

  private:
    bool simulated_ = false;
    std::atomic<uint32_t> state_{static_cast<uint32_t>(SpeechState::Idle)};
    mutable std::mutex mutex_;
    std::vector<SpeechResult> inbox_; // guarded
    std::string reason_;              // guarded
    std::vector<SpeechResult> tick_;
    double started_ = -1; // main-thread clock when listening began
    std::atomic<double> last_heard_{-1};
    bool start_pending_ = false; // start() before the first begin_tick: stamp the clock there
};

// Backend hooks: speech_apple.mm, or speech.cpp (Emscripten; the fallback says "unsupported").
bool speech_backend_start(Speech& s, const std::string& lang, std::string& why);
void speech_backend_stop(Speech& s);
void speech_backend_finish(
    Speech& s);                      // the speaker went quiet: finish the utterance (a final result follows)
void speech_backend_poll(Speech& s); // main thread, every tick (the browser backend drains its queue here)

} // namespace gamic
