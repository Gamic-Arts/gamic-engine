// Game library loading, hot reload and the crash guard (see game_module.h).
#include "host/game_module.h"

#include "core/log.h"

#include <dlfcn.h>
#include <setjmp.h>
#include <signal.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

namespace gamic {
namespace fs = std::filesystem;

// ---- Crash guard ------------------------------------------------------------------------------
// siglongjmp out of a SIGSEGV handler is not strictly portable, but it is the standard dev-build
// trick (used by Handmade-style hot reload setups) and works reliably on macOS. Release builds
// should not rely on it. Disabled under sanitizers, which install their own handlers.
namespace {
sigjmp_buf* g_guard_jump = nullptr;       // where a crash inside a guarded call jumps back to
volatile sig_atomic_t g_guard_signal = 0; // the signal that caused it

[[maybe_unused]] void crash_handler(int signal_number)
{
    if (g_guard_jump)
    {
        g_guard_signal = signal_number;
        siglongjmp(*g_guard_jump, 1);
    }
    signal(signal_number, SIG_DFL);
    raise(signal_number);
}
} // namespace

void install_crash_guard()
{
#ifndef GAMIC_SANITIZE
    static bool installed = false;
    if (installed)
    {
        return;
    }
    installed = true;

    // Alternate stack so stack overflows in game code can still be caught.
    static char alt_stack[64 * 1024];
    stack_t stack{};
    stack.ss_sp = alt_stack;
    stack.ss_size = sizeof(alt_stack);
    sigaltstack(&stack, nullptr);

    struct sigaction action{};
    action.sa_handler = crash_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_ONSTACK | SA_NODEFER;
    for (int signal_number : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGABRT})
    {
        sigaction(signal_number, &action, nullptr);
    }
#endif
}

bool GameModule::guarded(const char* what, const std::function<void()>& call)
{
    if (faulted_ || !exports_)
    {
        return false;
    }
#ifdef GAMIC_SHIPPING
    (void)what; // shipping builds have no crash guard: a crash is a crash
    call();
    return true;
#endif
    sigjmp_buf jump;
    if (sigsetjmp(jump, 1) == 0)
    {
        g_guard_jump = &jump;
        call();
        g_guard_jump = nullptr;
        return true;
    }
    g_guard_jump = nullptr;
    faulted_ = true;
    fault_message_ = std::string("game crashed in ") + what + " (signal " + std::to_string(g_guard_signal) +
                     ": " + strsignal(g_guard_signal) + ")";
    GAMIC_ERROR("host", "%s — fix the code and rebuild the game target; the engine will hot reload",
                fault_message_.c_str());
    return false;
}

// ---- Loading ----------------------------------------------------------------------------------
GameModule::~GameModule()
{
    close_current();
}

namespace {
// Whether a game library's export table is usable: present, built for this API version, complete.
bool check_exports(const GamicGameExports* exports, const std::string& where, std::string* error)
{
    if (!exports)
    {
        if (error)
        {
            *error = std::string("missing entry point ") + GAMIC_GAME_ENTRY_SYMBOL + " in " + where;
        }
        return false;
    }
    if (exports->api_version != GAMIC_ENGINE_API_VERSION)
    {
        if (error)
        {
            *error = "game built against engine API v" + std::to_string(exports->api_version) +
                     ", engine is v" + std::to_string(GAMIC_ENGINE_API_VERSION) + " — rebuild everything";
        }
        return false;
    }
    if (!exports->init || !exports->update || !exports->render || !exports->on_reload ||
        !exports->state_type || (exports->component_count && !exports->components))
    {
        if (error)
        {
            *error = "game exports table is incomplete (null function pointer or missing state_type)";
        }
        return false;
    }
    return true;
}
} // namespace

bool GameModule::load_static(GamicGetGameExportsFn get_exports, std::string* error)
{
    path_ = "(linked in)";
    const GamicGameExports* exports = get_exports ? get_exports() : nullptr;
    if (!check_exports(exports, path_, error))
    {
        return false;
    }
    exports_ = exports;
    generation_ = 1;
    return true;
}

bool GameModule::open_copy(void** handle, const GamicGameExports** exports, std::string* copy_path,
                           std::string* error)
{
    // dlopen a uniquely-named copy: avoids dyld caching the old image and lets the linker
    // overwrite the original while we run.
    std::error_code fs_error;
    fs::path dir = fs::temp_directory_path(fs_error) / "gamic-hot-reload";
    fs::create_directories(dir, fs_error);
    fs::path copy = dir / (fs::path(path_).stem().string() + "_" + std::to_string(getpid()) + "_" +
                           std::to_string(generation_ + 1) + ".dylib");
    fs::copy_file(path_, copy, fs::copy_options::overwrite_existing, fs_error);
    if (fs_error)
    {
        if (error)
        {
            *error = "copy " + path_ + " -> " + copy.string() + " failed: " + fs_error.message();
        }
        return false;
    }
    void* library = dlopen(copy.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library)
    {
        if (error)
        {
            *error = std::string("dlopen failed: ") + dlerror();
        }
        fs::remove(copy, fs_error);
        return false;
    }
    auto get_exports = reinterpret_cast<GamicGetGameExportsFn>(dlsym(library, GAMIC_GAME_ENTRY_SYMBOL));
    const GamicGameExports* loaded = get_exports ? get_exports() : nullptr;
    if (!check_exports(loaded, path_, error))
    {
        dlclose(library);
        fs::remove(copy, fs_error);
        return false;
    }
    *handle = library;
    *exports = loaded;
    *copy_path = copy.string();
    return true;
}

void GameModule::close_current()
{
    if (handle_)
    {
        dlclose(handle_);
    }
    handle_ = nullptr;
    exports_ = nullptr;
    std::error_code ignored;
    if (!loaded_copy_.empty())
    {
        fs::remove(loaded_copy_, ignored);
    }
    loaded_copy_.clear();
}

bool GameModule::load(const std::string& dylib_path, std::string* error)
{
    path_ = dylib_path;
    std::error_code ignored;
    if (!fs::exists(path_, ignored))
    {
        if (error)
        {
            *error = "game library not found: " + path_ + " (build the 'game' target)";
        }
        return false;
    }
    return reload(error);
}

bool GameModule::reload(std::string* error)
{
    std::error_code ignored;
    auto mtime = fs::last_write_time(path_, ignored);
    void* library = nullptr;
    const GamicGameExports* exports = nullptr;
    std::string copy;
    if (!open_copy(&library, &exports, &copy, error))
    {
        loaded_mtime_ = mtime; // don't retry the same broken file every poll
        return false;
    }
    close_current();
    handle_ = library;
    exports_ = exports;
    loaded_copy_ = copy;
    loaded_mtime_ = mtime;
    ++generation_;
    clear_fault();
    return true;
}

bool GameModule::poll_reload(std::string* error)
{
    if (!handle_)
    {
        return false; // linked-in game
    }
    auto now = std::chrono::steady_clock::now();
    if (now - last_poll_ < std::chrono::milliseconds(200))
    {
        return false;
    }
    last_poll_ = now;

    std::error_code fs_error;
    auto mtime = fs::last_write_time(path_, fs_error);
    if (fs_error || mtime == loaded_mtime_)
    {
        return false;
    }
    // Wait until the linker has finished writing (file untouched for ~300ms).
    auto age = fs::file_time_type::clock::now() - mtime;
    if (age < std::chrono::milliseconds(300))
    {
        return false;
    }
    return reload(error);
}

} // namespace gamic
