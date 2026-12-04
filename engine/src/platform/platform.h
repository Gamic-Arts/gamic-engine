// Platform services for games: a native file picker (and files dropped on the window), small save
// data, haptics. Headless runs are deterministic: saves go to an in-memory store that starts empty,
// "picked" files come only from scenarios (`{"frame": N, "pick_file": "path"}`), haptics are counted.
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

struct SDL_Window;

namespace gamic {

class Platform
{
public:
    // Picks where saves go (the OS's per-user app data folder for game_name) unless headless.
    void init(const std::string& game_name, bool headless);

    // Opens the OS file picker; the chosen file arrives later through take_picked_file. filter_name: the
    // label shown ("Audio"); extensions: "mp3;wav;flac" (empty: any file). Headless: logs and does nothing.
    void open_file_dialog(SDL_Window* window, const std::string& filter_name, const std::string& extensions);

    // Queues a file for the game: a dialog result, a file dropped on the window, or a scenario's pick_file.
    // Safe to call from any thread.
    void push_picked_file(const std::string& path);

    // Takes the oldest queued file into out. False when none is waiting.
    bool take_picked_file(std::string& out);

    // Stores bytes under name (a file in the save folder; headless: memory). False when writing failed.
    bool save(const std::string& name, const void* data, uint32_t bytes);

    // Copies the save called name into out (up to capacity bytes; out may be null) and returns its full size,
    // or 0 when there is none.
    uint32_t load(const std::string& name, void* out, uint32_t capacity);

    // Plays a device haptic (0 light, 1 medium, 2 heavy) where there is one, and counts it.
    void haptic(uint32_t kind);
    uint32_t haptics() const { return haptics_; }

private:
    // The save file for name, with anything but letters, digits, '-', '_' and '.' replaced by '_'.
    std::string path_for(const std::string& name) const;
    bool headless_ = true;
    std::string save_dir_;
    std::map<std::string, std::vector<uint8_t>> memory_; // headless saves
    std::mutex mutex_;                                   // dialog callbacks may come from another thread
    std::deque<std::string> picked_;
    std::string filter_name_; // kept alive while the dialog is open
    std::string extensions_;
    uint32_t haptics_ = 0;
};

} // namespace gamic
