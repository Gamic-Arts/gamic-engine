// Speech sessions: the shared bookkeeping, the browser backend (Emscripten: SpeechRecognition through a JS
// queue drained every tick) and the fallback for platforms without a recogniser and builds without
// GAMIC_WITH_VOICE. Apple: speech_apple.mm.
#include "voice/speech.h"

#include "core/log.h"

#if defined(__EMSCRIPTEN__) && GAMIC_WITH_VOICE
#include <emscripten.h>
#include <nlohmann/json.hpp>
#endif

namespace gamic {

namespace {
constexpr double kQuietSeconds = 1.1;    // after the last words, the utterance is over
constexpr double kNoSpeechSeconds = 9.0; // listening this long without a word: give up ("no-speech")
} // namespace

Speech::~Speech()
{
    if (backend)
    {
        speech_backend_stop(*this);
    }
}

std::string Speech::reason() const
{
    std::lock_guard lock(mutex_);
    return reason_;
}

bool Speech::start([[maybe_unused]] const std::string& lang)
{
#if !GAMIC_WITH_VOICE
    if (state() != SpeechState::Unavailable) // (a game may try again every tick)
    {
        GAMIC_ERROR("speech",
                    "speech_start: this build has no voice input; add set(GAMIC_WITH_VOICE ON) to the "
                    "game's CMakeLists.txt before add_subdirectory(gamic)");
    }
    ended("not in this build (GAMIC_WITH_VOICE)", true);
    return false;
#else
    if (state() == SpeechState::Listening)
    {
        stop();
    }
    {
        std::lock_guard lock(mutex_);
        reason_.clear();
    }
    last_heard_ = -1;
    start_pending_ = true;
    if (simulated_)
    {
        state_ = static_cast<uint32_t>(SpeechState::Listening);
        GAMIC_INFO("speech",
                   "listening (simulated: results come from scenario \"speech\" events / the debug server)");
        return true;
    }
    std::string why;
    state_ = static_cast<uint32_t>(SpeechState::Listening);
    if (!speech_backend_start(*this, lang, why))
    {
        ended(why.empty() ? "unsupported" : why, true);
        GAMIC_WARN("speech", "cannot listen: %s", why.c_str());
        return false;
    }
    GAMIC_INFO("speech", "listening (%s)", lang.empty() ? "system language" : lang.c_str());
    return true;
#endif
}

void Speech::stop()
{
    if (!simulated_ && backend)
    {
        speech_backend_stop(*this);
    }
    if (state() == SpeechState::Listening)
    {
        ended("stopped");
    }
}

void Speech::push(SpeechResult result)
{
    if (result.alternatives.size() > kMaxSpeechAlternatives)
    {
        result.alternatives.resize(kMaxSpeechAlternatives);
    }
    std::lock_guard lock(mutex_);
    inbox_.push_back(std::move(result));
}

void Speech::inject([[maybe_unused]] SpeechResult result)
{
#if GAMIC_WITH_VOICE
    push(std::move(result));
#else
    GAMIC_ERROR("speech", "speech result ignored: this build has no voice input (GAMIC_WITH_VOICE is off)");
#endif
}

void Speech::ended(const std::string& why, bool unavailable)
{
    {
        std::lock_guard lock(mutex_);
        reason_ = why;
    }
    state_ = static_cast<uint32_t>(unavailable ? SpeechState::Unavailable : SpeechState::Idle);
}

void Speech::begin_tick(double now)
{
    if (!simulated_)
    {
        speech_backend_poll(*this);
    }
    tick_.clear();
    {
        std::lock_guard lock(mutex_);
        tick_.swap(inbox_);
    }
    if (start_pending_)
    {
        started_ = now;
        start_pending_ = false;
    }
    bool final = false;
    for (const auto& result : tick_)
    {
        if (!result.alternatives.empty())
        {
            last_heard_ = now;
        }
        final = final || result.final;
    }
    if (final && state() == SpeechState::Listening)
    {
        // the utterance is over
        if (!simulated_ && backend)
        {
            speech_backend_stop(*this);
        }
        ended("end");
        return;
    }
    if (simulated_ || state() != SpeechState::Listening)
    {
        return;
    }
    const double heard = last_heard_;
    if (heard >= 0 && now - heard > kQuietSeconds)
    {
        last_heard_ = -1;
        speech_backend_finish(*this); // its final result ends the session
    }
    else if (heard < 0 && started_ >= 0 && now - started_ > kNoSpeechSeconds)
    {
        speech_backend_stop(*this);
        ended("no-speech");
    }
}

#if defined(__EMSCRIPTEN__) && GAMIC_WITH_VOICE
// ---- the browser's SpeechRecognition (Chrome, Edge, Safari): continuous = false ends the utterance itself

// clang-format off
EM_JS(int, gamic_js_speech_start, (const char* lang), {
    var R = window.SpeechRecognition || window.webkitSpeechRecognition;
    if (!R) return 0;
    var g = (Module.gamicSpeech = Module.gamicSpeech || {q: [], r: null});
    if (g.r) { try { g.r.onresult = g.r.onerror = g.r.onend = null; g.r.abort(); } catch (e) {} }
    var r = new R();
    r.lang = UTF8ToString(lang); r.interimResults = true; r.continuous = false; r.maxAlternatives = 5;
    r.onresult = function (ev) {
        var res = ev.results[ev.results.length - 1];
        var alts = [];
        for (var i = 0; i < res.length; i++) alts.push(res[i].transcript);
        g.q.push(JSON.stringify({final: !!res.isFinal, alternatives: alts}));
    };
    r.onerror = function (ev) { g.q.push(JSON.stringify({end: String(ev.error || "error")})); };
    r.onend = function () { if (g.r === r) { g.r = null; g.q.push(JSON.stringify({end: "end"})); } };
    g.r = r;
    try { r.start(); } catch (e) { g.r = null; return 0; }
    return 1;
});
// clang-format on
// clang-format off
EM_JS(void, gamic_js_speech_stop, (int finish), {
    var g = Module.gamicSpeech; if (!g || !g.r) return;
    try { if (finish) g.r.stop(); else { g.r.onresult = g.r.onerror = g.r.onend = null; g.r.abort(); g.r = null; } } catch (e) {}
});
// clang-format on
// clang-format off
EM_JS(int, gamic_js_speech_take, (char* out, int cap), {
    var g = Module.gamicSpeech; if (!g || !g.q.length) return 0;
    var s = g.q[0];
    var n = lengthBytesUTF8(s) + 1;
    if (n > cap) { g.q.shift(); return -1; }
    g.q.shift(); stringToUTF8(s, out, cap); return n;
});
// clang-format on

bool speech_backend_start(Speech& speech, const std::string& lang, std::string& why)
{
    if (!gamic_js_speech_start(lang.c_str()))
    {
        why = "this browser has no SpeechRecognition (try Chrome, Edge or Safari)";
        return false;
    }
    speech.backend = &speech;
    return true;
}
void speech_backend_stop(Speech& speech)
{
    gamic_js_speech_stop(0);
    speech.backend = nullptr;
}
void speech_backend_finish(Speech&)
{
    // the browser ends the utterance itself
}
void speech_backend_poll(Speech& speech)
{
    char json_text[4096];
    for (int length = 0; (length = gamic_js_speech_take(json_text, sizeof json_text)) != 0;)
    {
        if (length < 0)
        {
            continue;
        }
        auto message = nlohmann::json::parse(json_text, nullptr, false);
        if (message.is_discarded())
        {
            continue;
        }
        if (message.contains("end"))
        {
            const std::string why = message["end"].get<std::string>();
            speech.backend = nullptr;
            speech.ended(why, why == "not-allowed" || why == "service-not-allowed" || why == "audio-capture");
            continue;
        }
        SpeechResult result;
        result.final = message.value("final", false);
        for (const auto& alternative : message["alternatives"])
        {
            result.alternatives.push_back(alternative.get<std::string>());
        }
        speech.push(std::move(result));
    }
}

#elif !defined(__APPLE__) || !GAMIC_WITH_VOICE
// ---- no recogniser on this platform, or a build without voice (start() never gets here then)

bool speech_backend_start(Speech&, const std::string&, std::string& why)
{
    why = "speech recognition is not available on this platform";
    return false;
}
void speech_backend_stop(Speech&)
{}
void speech_backend_finish(Speech&)
{}
void speech_backend_poll(Speech&)
{}
#endif

} // namespace gamic
