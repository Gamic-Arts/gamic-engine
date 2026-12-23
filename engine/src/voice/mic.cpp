// Microphone loudness: the shared part, the browser backend (getUserMedia + AnalyserNode, peak amplitude
// read each tick) and the fallback without a microphone (also builds without GAMIC_WITH_VOICE). Apple:
// mic_apple.mm.
#include "voice/mic.h"

#include "core/log.h"

#if defined(__EMSCRIPTEN__) && GAMIC_WITH_VOICE
#include <emscripten.h>
#endif

namespace gamic {

MicMeter::~MicMeter()
{
    close();
}

bool MicMeter::open()
{
#if !GAMIC_WITH_VOICE
    if (!reported_)
    {
        GAMIC_ERROR("mic",
                    "mic_open: this build has no voice input; add set(GAMIC_WITH_VOICE ON) to the game's "
                    "CMakeLists.txt before add_subdirectory(gamic)");
    }
    reported_ = true;
    return false;
#else
    if (open_)
    {
        return true;
    }
    if (simulated_)
    {
        // keeps the level a scenario set before the game opened the microphone
        open_ = true;
        GAMIC_INFO("mic",
                   "open (simulated: the level comes from scenario \"mic_level\" events / the debug server)");
        return true;
    }
    level_ = 0;
    open_ = mic_backend_open(*this);
    if (!open_)
    {
        GAMIC_WARN("mic", "no microphone to open");
    }
    return open_;
#endif
}

void MicMeter::close()
{
    if (!open_)
    {
        return;
    }
    if (!simulated_)
    {
        mic_backend_close(*this);
        level_ = 0;
    }
    open_ = false;
}

void MicMeter::poll()
{
    if (open_ && !simulated_)
    {
        mic_backend_poll(*this);
    }
}

#if defined(__EMSCRIPTEN__) && GAMIC_WITH_VOICE

// clang-format off
EM_JS(int, gamic_js_mic_open, (), {
    if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) return 0;
    var m = (Module.gamicMic = Module.gamicMic || {});
    m.level = 0; m.state = "opening"; m.gen = (m.gen || 0) + 1;
    var gen = m.gen;
    navigator.mediaDevices.getUserMedia({audio: true}).then(function (stream) {
        if (m.gen !== gen) { stream.getTracks().forEach(function (t) { t.stop(); }); return; }
        var C = window.AudioContext || window.webkitAudioContext;
        var ctx = new C();
        var src = ctx.createMediaStreamSource(stream);
        var an = ctx.createAnalyser();
        an.fftSize = 512; src.connect(an);
        m.stream = stream; m.ctx = ctx; m.an = an; m.buf = new Uint8Array(an.fftSize); m.state = "on";
    }).catch(function () { if (m.gen === gen) m.state = "off"; });
    return 1;
});
// clang-format on
// clang-format off
EM_JS(void, gamic_js_mic_close, (), {
    var m = Module.gamicMic; if (!m) return;
    m.gen = (m.gen || 0) + 1; m.state = null; m.level = 0;
    if (m.stream) m.stream.getTracks().forEach(function (t) { t.stop(); });
    if (m.ctx) try { m.ctx.close(); } catch (e) {}
    m.stream = m.ctx = m.an = null;
});
// clang-format on
// clang-format off
EM_JS(float, gamic_js_mic_level, (), {   // -2 failed, -1 still opening, else the peak 0..1
    var m = Module.gamicMic; if (!m || !m.state) return -2;
    if (m.state === "off") return -2;
    if (m.state !== "on") return -1;
    m.an.getByteTimeDomainData(m.buf); var peak = 0;
    for (var i = 0; i < m.buf.length; i++) { var v = Math.abs(m.buf[i] - 128) / 128; if (v > peak) peak = v; }
    return peak;
});
// clang-format on

bool mic_backend_open(MicMeter&)
{
    return gamic_js_mic_open() != 0;
}
void mic_backend_close(MicMeter&)
{
    gamic_js_mic_close();
}
void mic_backend_poll(MicMeter& meter)
{
    // the JavaScript side answers -2 when it failed, -1 while still opening, else the level
    const float level = gamic_js_mic_level();
    if (level <= -2)
    {
        meter.failed();
    }
    else if (level >= 0)
    {
        meter.set_level(level);
    }
}

#elif !defined(__APPLE__) || !GAMIC_WITH_VOICE

bool mic_backend_open(MicMeter&)
{
    return false;
}
void mic_backend_close(MicMeter&)
{}
void mic_backend_poll(MicMeter&)
{}
#endif

} // namespace gamic
