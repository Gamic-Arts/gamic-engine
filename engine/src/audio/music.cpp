// The music clock: song time from ticks, kept audible-in-sync with the device (see music.h).
#include "audio/music.h"

#include "audio/audio.h"
#include "core/log.h"

#include <miniaudio.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace gamic {

namespace {
constexpr float kMaxVolume = 4.0f;
constexpr double kSeekDrift = 0.08;     // seconds off at which playback seeks instead of nudging the pitch
constexpr double kMaxPitchNudge = 0.02; // the most the pitch changes to close a small drift (2%)
} // namespace

struct Music::Impl
{
    ma_audio_buffer buffer{};
    ma_sound sound{};
    bool has_buffer = false;
    bool has_sound = false;
    bool started = false; // the device-side sound is playing
};

Music::Music() : impl_(std::make_unique<Impl>())
{}
Music::~Music()
{
    clear();
}

bool Music::set(const float* pcm, uint64_t frames, uint32_t channels, uint32_t sample_rate,
                const std::string& source)
{
    clear();
    if (!pcm || frames == 0 || channels == 0 || sample_rate == 0)
    {
        GAMIC_ERROR("music", "music_set(\"%s\"): empty song (%llu frames, %u channels, %u Hz)",
                    source.c_str(), static_cast<unsigned long long>(frames), channels, sample_rate);
        return false;
    }
    source_ = source;
    frames_ = frames;
    channels_ = channels;
    rate_ = sample_rate;
    if (auto* engine = static_cast<ma_engine*>(audio_ ? audio_->engine_handle() : nullptr))
    {
        ma_audio_buffer_config config =
            ma_audio_buffer_config_init(ma_format_f32, channels, frames, pcm, nullptr);
        config.sampleRate = sample_rate;
        if (ma_audio_buffer_init(&config, &impl_->buffer) == MA_SUCCESS)
        {
            impl_->has_buffer = true;
            if (ma_sound_init_from_data_source(engine, &impl_->buffer, MA_SOUND_FLAG_NO_SPATIALIZATION,
                                               nullptr, &impl_->sound) == MA_SUCCESS)
            {
                impl_->has_sound = true;
                ma_sound_set_volume(&impl_->sound, volume_);
            }
        }
        if (!impl_->has_sound)
        {
            GAMIC_ERROR("music", "cannot open \"%s\" for playback (it will be silent)", source.c_str());
        }
    }
    GAMIC_INFO("music", "song \"%s\": %.2f s, %u ch, %u Hz", source.c_str(), duration(), channels,
               sample_rate);
    return true;
}

void Music::clear()
{
    if (impl_->has_sound)
    {
        ma_sound_uninit(&impl_->sound);
    }
    if (impl_->has_buffer)
    {
        ma_audio_buffer_uninit(&impl_->buffer);
    }
    impl_->has_sound = false;
    impl_->has_buffer = false;
    impl_->started = false;
    source_.clear();
    frames_ = 0;
    playing_ = false;
    paused_time_ = 0;
    start_time_ = 0;
}

void Music::play(double from_seconds, uint64_t tick)
{
    if (!loaded())
    {
        GAMIC_WARN("music", "music_play: no song set (call music_set first)");
        return;
    }
    playing_ = true;
    start_time_ = from_seconds;
    start_tick_ = tick;
    impl_->started = false; // sync() seeks and starts the device-side sound
}

void Music::pause(uint64_t tick, double dt)
{
    if (!playing_)
    {
        return;
    }
    paused_time_ = time(tick, dt);
    playing_ = false;
    if (impl_->has_sound)
    {
        ma_sound_stop(&impl_->sound);
    }
    impl_->started = false;
}

void Music::set_volume(float volume)
{
    volume_ = std::clamp(volume, 0.0f, kMaxVolume);
    if (impl_->has_sound)
    {
        ma_sound_set_volume(&impl_->sound, volume_);
    }
}

double Music::time(uint64_t tick, double dt) const
{
    if (!playing_)
    {
        return paused_time_;
    }
    return start_time_ + static_cast<double>(static_cast<int64_t>(tick - start_tick_)) * dt;
}

void Music::sync(double clock, bool hold)
{
    if (!impl_->has_sound)
    {
        return;
    }
    ma_sound* sound = &impl_->sound;
    if (!playing_ || hold || clock < 0 || clock >= duration())
    {
        if (impl_->started)
        {
            ma_sound_stop(sound);
        }
        impl_->started = false;
        return;
    }
    // Samples written now are heard `latency` later, so the write cursor should run ahead by it.
    const double latency = audio_ ? audio_->output_latency() : 0;
    const double target = clock + latency;
    const auto rate = static_cast<double>(rate_);
    ma_uint64 cursor = 0;
    ma_sound_get_cursor_in_pcm_frames(sound, &cursor);
    const double drift = static_cast<double>(cursor) / rate - target;
    drift_ = impl_->started ? drift : 0;
    if (!impl_->started || std::fabs(drift) > kSeekDrift)
    {
        resyncs_ += impl_->started ? 1 : 0;
        ma_sound_seek_to_pcm_frame(sound, static_cast<ma_uint64>(std::max(0.0, target) * rate));
        ma_sound_set_pitch(sound, 1.0f);
        if (!impl_->started)
        {
            ma_sound_start(sound);
        }
        impl_->started = true;
        return;
    }
    // Small drift: speed up or slow down a little until aligned.
    const double nudge = std::clamp(drift * 2.0, -kMaxPitchNudge, kMaxPitchNudge);
    ma_sound_set_pitch(sound, static_cast<float>(1.0 - nudge));
}

nlohmann::json Music::status(uint64_t tick, double dt) const
{
    if (!loaded())
    {
        return nullptr;
    }
    nlohmann::json json = {
        {"source", source_}, {"playing", playing_}, {"time", time(tick, dt)}, {"duration", duration()}};
    if (impl_->has_sound)
    {
        json["drift_ms"] = drift_ * 1000.0;
        json["resyncs"] = resyncs_;
        json["latency_ms"] = audio_ ? audio_->output_latency() * 1000.0 : 0.0;
    }
    return json;
}

} // namespace gamic
