#include "audio/audio.h"

#include "core/log.h"

#include <miniaudio.h>

#include <algorithm>
#include <list>

namespace gamic {

struct Audio::Impl
{
    ma_context context{};
    ma_engine engine{};
    bool context_ready = false;
    bool ready = false;
    std::list<ma_sound> voices;
    struct Generated
    { // a sound made from samples: the buffer it reads and the sound that plays it
        ma_audio_buffer buffer{};
        ma_sound sound{};
    };
    std::list<Generated> generated;
    struct Bgm
    { // a looping music track; old ones fade out and are released once stopped
        Generated g;
        bool fading = false;
    };
    std::list<Bgm> bgm;
};

Audio::Audio() : impl_(std::make_unique<Impl>())
{}
Audio::~Audio()
{
    shutdown();
}

bool Audio::init(bool enabled)
{
    if (!enabled)
    {
        return true;
    }
    // iOS: the Playback session category plays with the silent switch on (games are mostly music) and
    // ignores other apps' audio routing quirks; other platforms ignore it.
    ma_context_config cc = ma_context_config_init();
    cc.coreaudio.sessionCategory = ma_ios_session_category_playback;
    cc.coreaudio.sessionCategoryOptions = ma_ios_session_category_option_mix_with_others;
    impl_->context_ready = ma_context_init(nullptr, 0, &cc, &impl_->context) == MA_SUCCESS;
    ma_engine_config ec = ma_engine_config_init();
    ec.pContext = impl_->context_ready ? &impl_->context : nullptr;
    if (ma_engine_init(&ec, &impl_->engine) != MA_SUCCESS)
    {
        GAMIC_WARN("audio", "no audio device; sounds disabled");
        if (impl_->context_ready)
        {
            ma_context_uninit(&impl_->context);
        }
        impl_->context_ready = false;
        return false;
    }
    impl_->ready = true;
    GAMIC_INFO("audio", "audio device: %s (%u Hz)", device_name().c_str(),
               ma_engine_get_sample_rate(&impl_->engine));
    return true;
}

void Audio::shutdown()
{
    if (!impl_ || !impl_->ready)
    {
        return;
    }
    for (auto& v : impl_->voices)
    {
        ma_sound_uninit(&v);
    }
    for (auto& g : impl_->generated)
    {
        ma_sound_uninit(&g.sound), ma_audio_buffer_uninit(&g.buffer);
    }
    impl_->generated.clear();
    for (auto& b : impl_->bgm)
    {
        ma_sound_uninit(&b.g.sound), ma_audio_buffer_uninit(&b.g.buffer);
    }
    impl_->bgm.clear();
    impl_->voices.clear();
    ma_engine_uninit(&impl_->engine);
    if (impl_->context_ready)
    {
        ma_context_uninit(&impl_->context);
    }
    impl_->context_ready = false;
    impl_->ready = false;
}

void Audio::play(const std::string& full_path, float volume)
{
    ++plays_;
    GAMIC_DEBUG("audio", "play %s (volume %.2f)", full_path.c_str(), static_cast<double>(volume));
    if (!impl_->ready || full_path.empty())
    {
        return;
    }
    impl_->voices.emplace_back();
    ma_sound& s = impl_->voices.back();
    if (ma_sound_init_from_file(&impl_->engine, full_path.c_str(), MA_SOUND_FLAG_DECODE, nullptr, nullptr,
                                &s) != MA_SUCCESS)
    {
        GAMIC_ERROR("audio", "cannot play %s", full_path.c_str());
        impl_->voices.pop_back();
        return;
    }
    ma_sound_set_volume(&s, std::clamp(volume, 0.0f, 4.0f));
    ma_sound_start(&s);
}

void Audio::play_samples(const float* samples, uint32_t frames, uint32_t channels, uint32_t rate,
                         float volume, float pan)
{
    ++plays_;
    if (!impl_->ready || !samples || frames == 0 || channels == 0 || channels > 2 || rate == 0)
    {
        return;
    }
    impl_->generated.emplace_back();
    auto& g = impl_->generated.back();
    ma_audio_buffer_config bc =
        ma_audio_buffer_config_init(ma_format_f32, channels, frames, samples, nullptr);
    bc.sampleRate = rate;
    if (ma_audio_buffer_init_copy(&bc, &g.buffer) != MA_SUCCESS)
    {
        impl_->generated.pop_back();
        return;
    }
    if (ma_sound_init_from_data_source(&impl_->engine, &g.buffer, 0, nullptr, &g.sound) != MA_SUCCESS)
    {
        ma_audio_buffer_uninit(&g.buffer);
        impl_->generated.pop_back();
        return;
    }
    ma_sound_set_volume(&g.sound, std::clamp(volume, 0.0f, 4.0f));
    ma_sound_set_pan(&g.sound, std::clamp(pan, -1.0f, 1.0f));
    ma_sound_start(&g.sound);
}

void Audio::bgm_play(const std::string& name, const float* samples, uint32_t frames, uint32_t channels,
                     uint32_t rate, float volume, float fade_seconds)
{
    volume = std::clamp(volume, 0.0f, 4.0f);
    const auto fade_ms = static_cast<ma_uint64>(std::max(0.0f, fade_seconds) * 1000.0f);
    const bool stop = !samples || frames == 0 || channels == 0 || channels > 2 || rate == 0;
    if (!stop && name == bgm_name_)
    { // already playing: just the volume
        bgm_set_volume(volume);
        return;
    }
    bgm_name_ = stop ? "" : name;
    bgm_volume_ = stop ? 0 : volume;
    if (!impl_->ready)
    {
        return;
    }
    for (auto& b : impl_->bgm)
    {
        if (!b.fading)
        {
            b.fading = true, ma_sound_stop_with_fade_in_milliseconds(&b.g.sound, fade_ms);
        }
    }
    if (stop)
    {
        return;
    }
    impl_->bgm.emplace_back();
    Impl::Bgm& b = impl_->bgm.back();
    ma_audio_buffer_config bc =
        ma_audio_buffer_config_init(ma_format_f32, channels, frames, samples, nullptr);
    bc.sampleRate = rate;
    if (ma_audio_buffer_init_copy(&bc, &b.g.buffer) != MA_SUCCESS)
    {
        impl_->bgm.pop_back();
        return;
    }
    if (ma_sound_init_from_data_source(&impl_->engine, &b.g.buffer, 0, nullptr, &b.g.sound) != MA_SUCCESS)
    {
        ma_audio_buffer_uninit(&b.g.buffer);
        impl_->bgm.pop_back();
        return;
    }
    ma_sound_set_looping(&b.g.sound, MA_TRUE);
    ma_sound_set_volume(&b.g.sound, volume);
    ma_sound_set_fade_in_milliseconds(&b.g.sound, 0, 1, fade_ms);
    ma_sound_start(&b.g.sound);
}

void Audio::bgm_set_volume(float volume)
{
    if (bgm_name_.empty())
    {
        return;
    }
    bgm_volume_ = std::clamp(volume, 0.0f, 4.0f);
    for (auto& b : impl_->bgm)
    {
        if (!b.fading)
        {
            ma_sound_set_volume(&b.g.sound, bgm_volume_);
        }
    }
}

std::string Audio::device_name() const
{
    if (!impl_->ready)
    {
        return "";
    }
    ma_device* dev = ma_engine_get_device(&impl_->engine);
    char name[256] = {};
    if (dev && ma_device_get_name(dev, ma_device_type_playback, name, sizeof(name), nullptr) == MA_SUCCESS)
    {
        return name;
    }
    return "default";
}

void* Audio::engine_handle() const
{
    return impl_->ready ? &impl_->engine : nullptr;
}

double Audio::output_latency() const
{
    if (!impl_->ready)
    {
        return 0;
    }
    ma_device* dev = ma_engine_get_device(&impl_->engine);
    if (!dev || dev->playback.internalSampleRate == 0)
    {
        return 0;
    }
    return static_cast<double>(dev->playback.internalPeriodSizeInFrames) * dev->playback.internalPeriods /
           dev->playback.internalSampleRate;
}

uint32_t Audio::active_voices() const
{
    uint32_t n = 0;
    for (auto& v : impl_->voices)
    {
        n += ma_sound_is_playing(&v) ? 1u : 0u;
    }
    return n;
}

void Audio::update()
{
    if (!impl_->ready)
    {
        return;
    }
    for (auto it = impl_->generated.begin(); it != impl_->generated.end();)
    {
        if (ma_sound_at_end(&it->sound))
        {
            ma_sound_uninit(&it->sound);
            ma_audio_buffer_uninit(&it->buffer);
            it = impl_->generated.erase(it);
        }
        else
        {
            ++it;
        }
    }
    for (auto it = impl_->bgm.begin(); it != impl_->bgm.end();)
    {
        if (it->fading && !ma_sound_is_playing(&it->g.sound))
        {
            ma_sound_uninit(&it->g.sound);
            ma_audio_buffer_uninit(&it->g.buffer);
            it = impl_->bgm.erase(it);
        }
        else
        {
            ++it;
        }
    }
    for (auto it = impl_->voices.begin(); it != impl_->voices.end();)
    {
        if (ma_sound_at_end(&*it))
        {
            ma_sound_uninit(&*it);
            it = impl_->voices.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void Audio::set_muted(bool muted)
{
    if (impl_)
    {
        ma_engine_set_volume(&impl_->engine, muted ? 0.0f : 1.0f);
    }
}

} // namespace gamic
