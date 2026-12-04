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
    void init(const std::string& game_name, bool headless);
    void open_file_dialog(SDL_Window* window, const std::string& filter_name, const std::string& extensions);
    void push_picked_file(const std::string& path); // dialog result, dropped file, or scenario
    bool take_picked_file(std::string& out);
    bool save(const std::string& name, const void* data, uint32_t bytes);
    uint32_t load(const std::string& name, void* out, uint32_t cap);
    void haptic(uint32_t kind);
    uint32_t haptics() const { return haptics_; }

  private:
    std::string path_for(const std::string& name) const;
    bool headless_ = true;
    std::string save_dir_;
    std::map<std::string, std::vector<uint8_t>> memory_; // headless saves
    std::mutex mutex_;                                   // dialog callbacks may come from another thread
    std::deque<std::string> picked_;
    std::string filter_name_, extensions_;
    uint32_t haptics_ = 0;
};

} // namespace gamic
