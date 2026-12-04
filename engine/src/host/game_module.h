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

    // Loads the game library at dylib_path (a copy of it, so the build can overwrite the original).
    // Returns false with the reason in *error: missing file, missing entry point, or an API version mismatch.
    bool load(const std::string& dylib_path, std::string* error);

    // Shipping builds: uses a game linked into the executable (no library file, no hot reload).
    bool load_static(GamicGetGameExportsFn get_exports, std::string* error);

    // Call every frame: reloads the library when it changed on disk and has been untouched for a moment (the
    // linker is done). Returns true when a new version was loaded; false otherwise, with *error set if the
    // new version failed to load (the old one keeps running).
    bool poll_reload(std::string* error);

    // Loads the library again now. False, with the old version still loaded, if that fails.
    bool reload(std::string* error);

    const GamicGameExports* exports() const { return exports_; }
    const std::string& path() const { return path_; }
    // How many times the library has been loaded (1 after the first load).
    int generation() const { return generation_; }

    // Runs call under the crash guard. On a fatal signal inside it, returns false and records the fault
    // (`what` names the callback in the message); further guarded calls are refused until the next
    // successful reload.
    bool guarded(const char* what, const std::function<void()>& call);
    bool faulted() const { return faulted_; }
    const std::string& fault_message() const { return fault_message_; }
    void clear_fault()
    {
        faulted_ = false;
        fault_message_.clear();
    }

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

// Installs the signal handlers the crash guard needs (once; a no-op under sanitizers). Call at startup.
void install_crash_guard();

} // namespace gamic
