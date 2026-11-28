#include "audio/audio.h"

#include "core/log.h"

#include <miniaudio.h>

#include <algorithm>
#include <list>

namespace gamic {

struct Audio::Impl {
    ma_context context{};
    ma_engine engine{};
    bool context_ready = false;
    bool ready = false;
    std::list<ma_sound> voices;
};

Audio::Audio() : impl_(std::make_unique<Impl>()) {}
Audio::~Audio() { shutdown(); }

bool Audio::init(bool enabled) {
    if (!enabled) return true;
    // iOS: the Playback session category plays with the silent switch on (games are mostly music) and
    // ignores other apps' audio routing quirks; other platforms ignore it.
    ma_context_config cc = ma_context_config_init();
    cc.coreaudio.sessionCategory = ma_ios_session_category_playback;
    cc.coreaudio.sessionCategoryOptions = ma_ios_session_category_option_mix_with_others;
    impl_->context_ready = ma_context_init(nullptr, 0, &cc, &impl_->context) == MA_SUCCESS;
    ma_engine_config ec = ma_engine_config_init();
    ec.pContext = impl_->context_ready ? &impl_->context : nullptr;
    if (ma_engine_init(&ec, &impl_->engine) != MA_SUCCESS) {
        GAMIC_WARN("audio", "no audio device; sounds disabled");
        if (impl_->context_ready) ma_context_uninit(&impl_->context);
        impl_->context_ready = false;
        return false;
    }
    impl_->ready = true;
    GAMIC_INFO("audio", "audio device: %s (%u Hz)", device_name().c_str(), ma_engine_get_sample_rate(&impl_->engine));
    return true;
}

void Audio::shutdown() {
    if (!impl_ || !impl_->ready) return;
    for (auto& v : impl_->voices) ma_sound_uninit(&v);
    impl_->voices.clear();
    ma_engine_uninit(&impl_->engine);
    if (impl_->context_ready) ma_context_uninit(&impl_->context);
    impl_->context_ready = false;
    impl_->ready = false;
}

void Audio::play(const std::string& full_path, float volume) {
    ++plays_;
    GAMIC_DEBUG("audio", "play %s (volume %.2f)", full_path.c_str(), static_cast<double>(volume));
    if (!impl_->ready || full_path.empty()) return;
    impl_->voices.emplace_back();
    ma_sound& s = impl_->voices.back();
    if (ma_sound_init_from_file(&impl_->engine, full_path.c_str(), MA_SOUND_FLAG_DECODE, nullptr, nullptr, &s) != MA_SUCCESS) {
        GAMIC_ERROR("audio", "cannot play %s", full_path.c_str());
        impl_->voices.pop_back();
        return;
    }
    ma_sound_set_volume(&s, std::clamp(volume, 0.0f, 4.0f));
    ma_sound_start(&s);
}

std::string Audio::device_name() const {
    if (!impl_->ready) return "";
    ma_device* dev = ma_engine_get_device(&impl_->engine);
    char name[256] = {};
    if (dev && ma_device_get_name(dev, ma_device_type_playback, name, sizeof(name), nullptr) == MA_SUCCESS) return name;
    return "default";
}

void* Audio::engine_handle() const { return impl_->ready ? &impl_->engine : nullptr; }

double Audio::output_latency() const {
    if (!impl_->ready) return 0;
    ma_device* dev = ma_engine_get_device(&impl_->engine);
    if (!dev || dev->playback.internalSampleRate == 0) return 0;
    return static_cast<double>(dev->playback.internalPeriodSizeInFrames) * dev->playback.internalPeriods /
           dev->playback.internalSampleRate;
}

uint32_t Audio::active_voices() const {
    uint32_t n = 0;
    for (auto& v : impl_->voices) n += ma_sound_is_playing(&v) ? 1u : 0u;
    return n;
}

void Audio::update() {
    if (!impl_->ready) return;
    for (auto it = impl_->voices.begin(); it != impl_->voices.end();) {
        if (ma_sound_at_end(&*it)) {
            ma_sound_uninit(&*it);
            it = impl_->voices.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace gamic
