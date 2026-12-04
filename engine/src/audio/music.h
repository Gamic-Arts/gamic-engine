// Music: one song whose playback position is the game's clock (rhythm games).
//
// The game reads `time(tick)`: the song position defined by the tick count since `play`, so
// simulation stays deterministic (headless runs, replays, scenarios). When there is an audio device,
// `sync` keeps what the player HEARS aligned with that clock: playback is started ahead by the output
// latency, small drift is corrected by nudging pitch, large drift by seeking.
#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <memory>
#include <string>

namespace gamic {

class Audio;

class Music
{
  public:
    Music();
    ~Music();
    void attach(Audio* audio) { audio_ = audio; }

    // PCM is interleaved float, referenced (not copied): it must stay valid until clear()/set().
    bool set(const float* pcm, uint64_t frames, uint32_t channels, uint32_t sample_rate,
             const std::string& source);
    void clear(); // stops and forgets the song
    const std::string& source() const { return source_; }

    void play(double from_seconds, uint64_t tick);
    void pause(uint64_t tick, double dt);
    void set_volume(float v);
    bool playing() const { return playing_; }
    bool loaded() const { return frames_ > 0; }
    double duration() const { return rate_ ? static_cast<double>(frames_) / rate_ : 0; }
    // Song seconds at the start of `tick` (fixed step `dt`).
    double time(uint64_t tick, double dt) const;
    // Song seconds at simulation time `sim_seconds` (sub-tick), given the current play state.
    double time_at(double sim_seconds, double dt) const
    {
        return playing_ ? start_time_ + (sim_seconds - static_cast<double>(start_tick_) * dt) : paused_time_;
    }

    // Once per rendered frame: keep the audible output aligned with `clock` (song seconds now).
    void sync(double clock, bool hold);
    nlohmann::json status(uint64_t tick, double dt) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    Audio* audio_ = nullptr;
    std::string source_;
    uint64_t frames_ = 0;
    uint32_t channels_ = 0, rate_ = 0;
    bool playing_ = false;
    double start_time_ = 0; // song time at start_tick_
    uint64_t start_tick_ = 0;
    double paused_time_ = 0;
    float volume_ = 1;
    double drift_ = 0; // last measured audible-vs-clock error (s), windowed only
    int resyncs_ = 0;  // hard seeks to fix drift (should stay ~1 per play)
};

} // namespace gamic
