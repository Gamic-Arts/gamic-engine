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

    // Opens the audio device. enabled false (headless): nothing is opened and plays are only counted.
    // Returns false when there is no device; sounds are then silent but the game runs on.
    bool init(bool enabled);

    // Stops everything and closes the device.
    void shutdown();

    // Plays a sound file once. full_path: an absolute file path. volume: 0..4 (1 = as recorded).
    void play(const std::string& full_path, float volume);

    // Plays generated sound once: interleaved float samples (copied), 1 or 2 channels, at their own sample
    // rate. volume: 0..4. pan: -1 left .. 1 right.
    void play_samples(const float* samples, uint32_t frames, uint32_t channels, uint32_t rate, float volume,
                      float pan);
    // Background music: loops interleaved float samples (copied) and crossfades from the track playing over
    // fade_seconds (the old one fades out, the new one in). The same name again only sets the volume;
    // samples == nullptr fades out and stops. Headless: only the state is kept (bgm_name / bgm_volume).
    void bgm_play(const std::string& name, const float* samples, uint32_t frames, uint32_t channels,
                  uint32_t rate, float volume, float fade_seconds);

    // Changes the background music's volume (0..4) without restarting it.
    void bgm_set_volume(float volume);
    const std::string& bgm_name() const { return bgm_name_; }
    float bgm_volume() const { return bgm_volume_; }

    // Releases sounds that have finished. Call once per frame.
    void update();

    // Silences everything (a full-screen ad is up) without stopping it; false restores the volume.
    void set_muted(bool muted);

    // How many sounds have been played since start (headless runs count them too).
    uint32_t plays() const { return plays_; }

    // The output device's name; "" when audio is disabled.
    std::string device_name() const;

    // How many sound files are playing right now.
    uint32_t active_voices() const;

    // The miniaudio engine (ma_engine*) when audio is enabled, else null. Used by Music.
    void* engine_handle() const;

    // Seconds from writing a sample to hearing it (the device's buffer).
    double output_latency() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint32_t plays_ = 0;
    std::string bgm_name_;
    float bgm_volume_ = 0;
};

} // namespace gamic
