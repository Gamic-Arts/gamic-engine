// Fire-and-forget sound playback (miniaudio). Disabled in headless runs: plays are counted and
// logged but nothing is opened, so tests stay silent and deterministic.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace gamic {

class Audio
{
  public:
    Audio();
    ~Audio();
    bool init(bool enabled);
    void shutdown();
    void play(const std::string& full_path, float volume);
    // Generated sound: interleaved float samples (copied), at their own rate; pan -1 left .. 1 right.
    void play_samples(const float* samples, uint32_t frames, uint32_t channels, uint32_t rate, float volume,
                      float pan);
    // Background music: loops interleaved float samples (copied) and crossfades from the track playing over
    // fade_seconds (the old one fades out, the new one in). The same name again only sets the volume;
    // samples == nullptr fades out and stops. Headless: only the state is kept (bgm_name / bgm_volume).
    void bgm_play(const std::string& name, const float* samples, uint32_t frames, uint32_t channels,
                  uint32_t rate, float volume, float fade_seconds);
    void bgm_set_volume(float volume);
    const std::string& bgm_name() const { return bgm_name_; }
    float bgm_volume() const { return bgm_volume_; }
    void update();              // releases finished voices
    void set_muted(bool muted); // everything silent (a full-screen ad is up), positions kept
    uint32_t plays() const { return plays_; }
    std::string device_name() const; // "" when disabled
    uint32_t active_voices() const;  // voices currently playing
    void* engine_handle() const;     // ma_engine* when enabled, else null (used by Music)
    double output_latency() const;   // seconds from writing a sample to hearing it (device buffer)

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint32_t plays_ = 0;
    std::string bgm_name_;
    float bgm_volume_ = 0;
};

} // namespace gamic
