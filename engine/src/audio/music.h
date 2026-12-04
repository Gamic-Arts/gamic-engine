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

    // The audio output to play through; without one (headless) only the clock runs.
    void attach(Audio* audio) { audio_ = audio; }

    // Sets the song: interleaved float PCM, referenced (not copied), so it must stay valid until clear() or
    // the next set(). source names it in logs and dumps. Returns false for an empty song.
    bool set(const float* pcm, uint64_t frames, uint32_t channels, uint32_t sample_rate,
             const std::string& source);

    // Stops and forgets the song.
    void clear();
    const std::string& source() const { return source_; }

    // Starts the clock (and playback) at from_seconds into the song, as of tick.
    void play(double from_seconds, uint64_t tick);

    // Stops the clock where it is at tick (dt: the tick length in seconds).
    void pause(uint64_t tick, double dt);

    // Playback volume: 0..4 (1 = as recorded).
    void set_volume(float volume);
    bool playing() const { return playing_; }
    bool loaded() const { return frames_ > 0; }

    // The song's length in seconds (0 with no song).
    double duration() const { return rate_ ? static_cast<double>(frames_) / rate_ : 0; }

    // Song seconds at the start of tick (dt: the tick length).
    double time(uint64_t tick, double dt) const;

    // Song seconds at simulation time sim_seconds (between ticks), given the current play state.
    double time_at(double sim_seconds, double dt) const
    {
        return playing_ ? start_time_ + (sim_seconds - static_cast<double>(start_tick_) * dt) : paused_time_;
    }

    // Call once per rendered frame: keeps the audible output aligned with clock (song seconds now). hold
    // keeps it silent (the engine is paused).
    void sync(double clock, bool hold);

    // The dump's /music object: source, playing, time, duration and, with a device, drift and resyncs.
    nlohmann::json status(uint64_t tick, double dt) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    Audio* audio_ = nullptr;
    std::string source_;
    uint64_t frames_ = 0;
    uint32_t channels_ = 0;
    uint32_t rate_ = 0;
    bool playing_ = false;
    double start_time_ = 0; // song time at start_tick_
    uint64_t start_tick_ = 0;
    double paused_time_ = 0;
    float volume_ = 1;
    double drift_ = 0; // last measured audible-vs-clock error (s), windowed only
    int resyncs_ = 0;  // hard seeks to fix drift (should stay ~1 per play)
};

} // namespace gamic
