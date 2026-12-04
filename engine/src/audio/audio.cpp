// Sound playback through miniaudio: sound files, generated samples and looping background music.
#include "audio/audio.h"

#include "core/log.h"

#include <miniaudio.h>

#include <algorithm>
#include <list>

namespace gamic {

namespace {
constexpr float kMaxVolume = 4.0f; // volumes above 1 amplify; this caps them before they clip badly

bool valid_samples(const float* samples, uint32_t frames, uint32_t channels, uint32_t rate)
{
    return samples && frames > 0 && channels > 0 && channels <= 2 && rate > 0;
}
} // namespace

struct Audio::Impl
{
    // a sound made from samples: the buffer it reads (a copy of the samples) and the sound that plays it
    struct Generated
    {
        ma_audio_buffer buffer{};
        ma_sound sound{};
    };
    // a looping music track; old ones fade out and are released once stopped
    struct Track
    {
        Generated audio;
        bool fading = false;
    };

    ma_context context{};
    ma_engine engine{};
    bool context_ready = false;
    bool ready = false;
    std::list<ma_sound> voices; // sound files playing
    std::list<Generated> generated;
    std::list<Track> tracks;

    // Copies the samples into generated and makes a sound that plays them. False (nothing to release) on
    // failure.
    bool create(Generated& generated_sound, const float* samples, uint32_t frames, uint32_t channels,
                uint32_t rate)
    {
        ma_audio_buffer_config config =
            ma_audio_buffer_config_init(ma_format_f32, channels, frames, samples, nullptr);
        config.sampleRate = rate;
        if (ma_audio_buffer_init_copy(&config, &generated_sound.buffer) != MA_SUCCESS)
        {
            return false;
        }
        if (ma_sound_init_from_data_source(&engine, &generated_sound.buffer, 0, nullptr,
                                           &generated_sound.sound) != MA_SUCCESS)
        {
            ma_audio_buffer_uninit(&generated_sound.buffer);
            return false;
        }
        return true;
    }

    static void release(Generated& generated_sound)
    {
        ma_sound_uninit(&generated_sound.sound);
        ma_audio_buffer_uninit(&generated_sound.buffer);
    }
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
    ma_context_config context_config = ma_context_config_init();
    context_config.coreaudio.sessionCategory = ma_ios_session_category_playback;
    context_config.coreaudio.sessionCategoryOptions = ma_ios_session_category_option_mix_with_others;
    impl_->context_ready = ma_context_init(nullptr, 0, &context_config, &impl_->context) == MA_SUCCESS;
    ma_engine_config engine_config = ma_engine_config_init();
    engine_config.pContext = impl_->context_ready ? &impl_->context : nullptr;
    if (ma_engine_init(&engine_config, &impl_->engine) != MA_SUCCESS)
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
    for (ma_sound& voice : impl_->voices)
    {
        ma_sound_uninit(&voice);
    }
    impl_->voices.clear();
    for (Impl::Generated& generated : impl_->generated)
    {
        Impl::release(generated);
    }
    impl_->generated.clear();
    for (Impl::Track& track : impl_->tracks)
    {
        Impl::release(track.audio);
    }
    impl_->tracks.clear();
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
    ma_sound& voice = impl_->voices.back();
    if (ma_sound_init_from_file(&impl_->engine, full_path.c_str(), MA_SOUND_FLAG_DECODE, nullptr, nullptr,
                                &voice) != MA_SUCCESS)
    {
        GAMIC_ERROR("audio", "cannot play %s", full_path.c_str());
        impl_->voices.pop_back();
        return;
    }
    ma_sound_set_volume(&voice, std::clamp(volume, 0.0f, kMaxVolume));
    ma_sound_start(&voice);
}

void Audio::play_samples(const float* samples, uint32_t frames, uint32_t channels, uint32_t rate,
                         float volume, float pan)
{
    ++plays_;
    if (!impl_->ready || !valid_samples(samples, frames, channels, rate))
    {
        return;
    }
    impl_->generated.emplace_back();
    Impl::Generated& generated = impl_->generated.back();
    if (!impl_->create(generated, samples, frames, channels, rate))
    {
        impl_->generated.pop_back();
        return;
    }
    ma_sound_set_volume(&generated.sound, std::clamp(volume, 0.0f, kMaxVolume));
    ma_sound_set_pan(&generated.sound, std::clamp(pan, -1.0f, 1.0f));
    ma_sound_start(&generated.sound);
}

void Audio::bgm_play(const std::string& name, const float* samples, uint32_t frames, uint32_t channels,
                     uint32_t rate, float volume, float fade_seconds)
{
    volume = std::clamp(volume, 0.0f, kMaxVolume);
    const auto fade_ms = static_cast<ma_uint64>(std::max(0.0f, fade_seconds) * 1000.0f);
    const bool stop = !valid_samples(samples, frames, channels, rate);
    if (!stop && name == bgm_name_)
    {
        bgm_set_volume(volume); // already playing: only the volume changes
        return;
    }
    bgm_name_ = stop ? "" : name;
    bgm_volume_ = stop ? 0 : volume;
    if (!impl_->ready)
    {
        return;
    }
    for (Impl::Track& track : impl_->tracks)
    {
        if (!track.fading)
        {
            track.fading = true;
            ma_sound_stop_with_fade_in_milliseconds(&track.audio.sound, fade_ms);
        }
    }
    if (stop)
    {
        return;
    }
    impl_->tracks.emplace_back();
    Impl::Track& track = impl_->tracks.back();
    if (!impl_->create(track.audio, samples, frames, channels, rate))
    {
        impl_->tracks.pop_back();
        return;
    }
    ma_sound_set_looping(&track.audio.sound, MA_TRUE);
    ma_sound_set_volume(&track.audio.sound, volume);
    ma_sound_set_fade_in_milliseconds(&track.audio.sound, 0, 1, fade_ms);
    ma_sound_start(&track.audio.sound);
}

void Audio::bgm_set_volume(float volume)
{
    if (bgm_name_.empty())
    {
        return;
    }
    bgm_volume_ = std::clamp(volume, 0.0f, kMaxVolume);
    for (Impl::Track& track : impl_->tracks)
    {
        if (!track.fading)
        {
            ma_sound_set_volume(&track.audio.sound, bgm_volume_);
        }
    }
}

std::string Audio::device_name() const
{
    if (!impl_->ready)
    {
        return "";
    }
    ma_device* device = ma_engine_get_device(&impl_->engine);
    char name[256] = {};
    if (device &&
        ma_device_get_name(device, ma_device_type_playback, name, sizeof(name), nullptr) == MA_SUCCESS)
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
    ma_device* device = ma_engine_get_device(&impl_->engine);
    if (!device || device->playback.internalSampleRate == 0)
    {
        return 0;
    }
    return static_cast<double>(device->playback.internalPeriodSizeInFrames) *
           device->playback.internalPeriods / device->playback.internalSampleRate;
}

uint32_t Audio::active_voices() const
{
    uint32_t playing = 0;
    for (ma_sound& voice : impl_->voices)
    {
        playing += ma_sound_is_playing(&voice) ? 1u : 0u;
    }
    return playing;
}

void Audio::update()
{
    if (!impl_->ready)
    {
        return;
    }
    std::erase_if(impl_->generated, [](Impl::Generated& generated)
    {
        if (!ma_sound_at_end(&generated.sound))
        {
            return false;
        }
        Impl::release(generated);
        return true;
    });
    std::erase_if(impl_->tracks, [](Impl::Track& track)
    {
        if (!track.fading || ma_sound_is_playing(&track.audio.sound))
        {
            return false;
        }
        Impl::release(track.audio);
        return true;
    });
    std::erase_if(impl_->voices, [](ma_sound& voice)
    {
        if (!ma_sound_at_end(&voice))
        {
            return false;
        }
        ma_sound_uninit(&voice);
        return true;
    });
}

void Audio::set_muted(bool muted)
{
    if (impl_)
    {
        ma_engine_set_volume(&impl_->engine, muted ? 0.0f : 1.0f);
    }
}

} // namespace gamic
