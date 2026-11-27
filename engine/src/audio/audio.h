// Fire-and-forget sound playback (miniaudio). Disabled in headless runs: plays are counted and
// logged but nothing is opened, so tests stay silent and deterministic.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace gamic {

class Audio {
public:
    Audio();
    ~Audio();
    bool init(bool enabled);
    void shutdown();
    void play(const std::string& full_path, float volume);
    void update(); // releases finished voices
    uint32_t plays() const { return plays_; }
    std::string device_name() const;   // "" when disabled
    uint32_t active_voices() const;    // voices currently playing

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint32_t plays_ = 0;
};

} // namespace gamic
