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
sigjmp_buf* g_guard_jmp = nullptr;
volatile sig_atomic_t g_guard_signal = 0;

[[maybe_unused]] void crash_handler(int sig)
{
    if (g_guard_jmp)
    {
        g_guard_signal = sig;
        siglongjmp(*g_guard_jmp, 1);
    }
    signal(sig, SIG_DFL);
    raise(sig);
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
    stack_t ss{};
    ss.ss_sp = alt_stack;
    ss.ss_size = sizeof(alt_stack);
    sigaltstack(&ss, nullptr);

    struct sigaction sa{};
    sa.sa_handler = crash_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_ONSTACK | SA_NODEFER;
    for (int sig : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGABRT})
    {
        sigaction(sig, &sa, nullptr);
    }
#endif
}

bool GameModule::guarded(const char* what, const std::function<void()>& fn)
{
    if (faulted_ || !exports_)
    {
        return false;
    }
#ifdef GAMIC_SHIPPING
    (void)what; // shipping builds have no crash guard: a crash is a crash
    fn();
    return true;
#endif
    sigjmp_buf jmp;
    if (sigsetjmp(jmp, 1) == 0)
    {
        g_guard_jmp = &jmp;
        fn();
        g_guard_jmp = nullptr;
        return true;
    }
    g_guard_jmp = nullptr;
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
bool check_exports(const GamicGameExports* ex, const std::string& where, std::string* error)
{
    if (!ex)
    {
        if (error)
        {
            *error = std::string("missing entry point ") + GAMIC_GAME_ENTRY_SYMBOL + " in " + where;
        }
        return false;
    }
    if (ex->api_version != GAMIC_ENGINE_API_VERSION)
    {
        if (error)
        {
            *error = "game built against engine API v" + std::to_string(ex->api_version) + ", engine is v" +
                     std::to_string(GAMIC_ENGINE_API_VERSION) + " — rebuild everything";
        }
        return false;
    }
    if (!ex->init || !ex->update || !ex->render || !ex->on_reload || !ex->state_type ||
        (ex->component_count && !ex->components))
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

bool GameModule::load_static(GamicGetGameExportsFn get, std::string* error)
{
    path_ = "(linked in)";
    const GamicGameExports* ex = get ? get() : nullptr;
    if (!check_exports(ex, path_, error))
    {
        return false;
    }
    exports_ = ex;
    generation_ = 1;
    return true;
}

bool GameModule::open_copy(void** handle, const GamicGameExports** exports, std::string* copy_path,
                           std::string* error)
{
    // dlopen a uniquely-named copy: avoids dyld caching the old image and lets the linker
    // overwrite the original while we run.
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec) / "gamic-hot-reload";
    fs::create_directories(dir, ec);
    fs::path copy = dir / (fs::path(path_).stem().string() + "_" + std::to_string(getpid()) + "_" +
                           std::to_string(generation_ + 1) + ".dylib");
    fs::copy_file(path_, copy, fs::copy_options::overwrite_existing, ec);
    if (ec)
    {
        if (error)
        {
            *error = "copy " + path_ + " -> " + copy.string() + " failed: " + ec.message();
        }
        return false;
    }
    void* h = dlopen(copy.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h)
    {
        if (error)
        {
            *error = std::string("dlopen failed: ") + dlerror();
        }
        fs::remove(copy, ec);
        return false;
    }
    auto get = reinterpret_cast<GamicGetGameExportsFn>(dlsym(h, GAMIC_GAME_ENTRY_SYMBOL));
    const GamicGameExports* ex = get ? get() : nullptr;
    if (!check_exports(ex, path_, error))
    {
        dlclose(h);
        fs::remove(copy, ec);
        return false;
    }
    *handle = h;
    *exports = ex;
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
    std::error_code ec;
    if (!loaded_copy_.empty())
    {
        fs::remove(loaded_copy_, ec);
    }
    loaded_copy_.clear();
}

bool GameModule::load(const std::string& dylib_path, std::string* error)
{
    path_ = dylib_path;
    std::error_code ec;
    if (!fs::exists(path_, ec))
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
    std::error_code ec;
    auto mtime = fs::last_write_time(path_, ec);
    void* h = nullptr;
    const GamicGameExports* ex = nullptr;
    std::string copy;
    if (!open_copy(&h, &ex, &copy, error))
    {
        loaded_mtime_ = mtime; // don't retry the same broken file every poll
        return false;
    }
    close_current();
    handle_ = h;
    exports_ = ex;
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

    std::error_code ec;
    auto mtime = fs::last_write_time(path_, ec);
    if (ec || mtime == loaded_mtime_)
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
