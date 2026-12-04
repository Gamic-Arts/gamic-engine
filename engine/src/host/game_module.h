// Loads the game dylib, hot-reloads it when the file changes, and runs game callbacks inside a
// crash guard so a bad edit pauses the game instead of killing the engine.
#pragma once

#include <gamic/game_api.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>

namespace gamic {

class GameModule
{
  public:
    ~GameModule();

    bool load(const std::string& dylib_path, std::string* error);
    // Shipping builds: the game is linked into the executable; no dylib, no hot reload.
    bool load_static(GamicGetGameExportsFn get, std::string* error);
    // Call periodically; reloads if the dylib changed on disk and has been stable briefly.
    // Returns true when a new version was loaded.
    bool poll_reload(std::string* error);
    bool reload(std::string* error);

    const GamicGameExports* exports() const { return exports_; }
    const std::string& path() const { return path_; }
    int generation() const { return generation_; }

    // Runs fn under the crash guard. On a fatal signal inside fn, returns false and records the
    // fault; further guarded calls are refused until the next successful reload.
    bool guarded(const char* what, const std::function<void()>& fn);
    bool faulted() const { return faulted_; }
    const std::string& fault_message() const { return fault_message_; }
    void clear_fault() { faulted_ = false, fault_message_.clear(); }

  private:
    bool open_copy(void** handle, const GamicGameExports** exports, std::string* copy_path,
                   std::string* error);
    void close_current();

    std::string path_;
    void* handle_ = nullptr;
    const GamicGameExports* exports_ = nullptr;
    std::string loaded_copy_;
    std::filesystem::file_time_type loaded_mtime_{};
    std::chrono::steady_clock::time_point last_poll_{};
    int generation_ = 0;
    bool faulted_ = false;
    std::string fault_message_;
};

void install_crash_guard();

} // namespace gamic
