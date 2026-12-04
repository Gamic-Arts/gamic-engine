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

    // Headless: no microphone; results come only from inject (scenarios, the debug server).
    void set_simulated(bool simulated) { simulated_ = simulated; }
    bool simulated() const { return simulated_; }

    // Starts listening for one utterance in `lang` (BCP 47, e.g. "ja-JP"; "" = the system's). False when it
    // cannot (no recogniser on this platform, permission denied): state() is Unavailable and reason() says
    // why.
    bool start(const std::string& lang);

    // Stops listening; the state becomes Idle with reason "stopped".
    void stop();
    SpeechState state() const { return static_cast<SpeechState>(state_.load()); }

    // Why the last session ended or couldn't start ("end", "stopped", "not-allowed (...)", ...).
    std::string reason() const;

    // Call once per tick on the main thread: collects this tick's results and ends an utterance that has
    // gone quiet.
    void begin_tick(double now_seconds);

    // This tick's results, oldest first.
    const std::vector<SpeechResult>& results() const { return tick_; }

    // Scenarios and the debug server: delivers a result as if heard (in any state).
    void inject(SpeechResult result);

    // Backends (any thread): a result heard.
    void push(SpeechResult result);

    // Backends: the session is over; unavailable marks it as unable to run at all (no permission, no
    // recognizer).
    void ended(const std::string& reason, bool unavailable = false);

    // Backends: something was heard at this time (keeps the utterance from timing out as quiet).
    void heard_at(double now_seconds) { last_heard_ = now_seconds; }
    void* backend = nullptr; // the platform's handle, owned by the backend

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
bool speech_backend_start(Speech& speech, const std::string& lang, std::string& why);
void speech_backend_stop(Speech& speech);
// The speaker went quiet: finish the utterance (a final result follows).
void speech_backend_finish(Speech& speech);
// Main thread, every tick (the browser backend drains its queue here).
void speech_backend_poll(Speech& speech);

} // namespace gamic
