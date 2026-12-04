// gamic_platform.h — part of gamic.h (include that): what Game offers beyond the world. WebSockets, file
// picking, save data, haptics, platform services (ads, Game Center / Play Games, the cloud store,
// reminders), speech recognition and the microphone. All are simulated in headless runs (scenarios).
#pragma once

#include <gamic/game.h>

#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace gamic::detail {

// The platform part of Game (Game derives from it; use it through Game).
class Platform
{
public:
    explicit Platform(const GamicEngineAPI* api) : platform_api_(api) {}

    // ---- WebSocket clients (text messages). Connect in the background; read with ws_receive each tick.
    // Connections survive hot reload; reset closes them. Network timing makes such runs non-deterministic.
    enum class WsStatus : uint32_t
    {
        Connecting = 0,
        Open = 1,
        Closed = 2
    };
    // Opens a connection to a ws:// or wss:// URL; returns its id (0 for a bad URL, logged).
    uint32_t ws_open(const char* url) const { return platform_api_->ws_open(url); }
    // Connecting, open, or closed (also after a failure).
    WsStatus ws_status(uint32_t socket) const
    {
        return static_cast<WsStatus>(platform_api_->ws_status(socket));
    }
    // Queues a text message; false unless the connection is open.
    bool ws_send(uint32_t socket, std::string_view text) const
    {
        return platform_api_->ws_send(socket, text.data(), static_cast<uint32_t>(text.size()));
    }
    // The oldest waiting message, if any.
    std::optional<std::string> ws_receive(uint32_t socket) const
    {
        char small[1024];
        uint32_t size = platform_api_->ws_receive(socket, small, sizeof small);
        if (size == 0)
        {
            return std::nullopt;
        }
        if (size < sizeof small)
        {
            return std::string(small, std::strlen(small) == 0 ? 0 : size);
        }
        // Too big for the small buffer: the message stays queued, read it again into one that fits.
        std::string big(size + 1, '\0');
        size = platform_api_->ws_receive(socket, big.data(), size + 1);
        big.resize(size);
        return big;
    }
    // Closes the connection.
    void ws_close(uint32_t socket) const { platform_api_->ws_close(socket); }

    // ---- file picking (asynchronous), save data, haptics
    // Shows the native file picker (windowed): extensions "mp3;wav;flac". The choice arrives through
    // take_picked_file. Headless: scenarios supply files ({"frame": N, "pick_file": path}).
    void open_file_dialog(const char* filter_name, const char* extensions) const
    {
        platform_api_->open_file_dialog(filter_name, extensions);
    }
    // A picked file, or one dropped on the window, once; nullopt when there is none.
    std::optional<std::string> take_picked_file() const
    {
        char path[1024];
        if (platform_api_->take_picked_file(path, sizeof(path)))
        {
            return std::string(path);
        }
        return std::nullopt;
    }
    // Stores a POD value under a name (settings, best scores). Headless runs use a fresh in-memory store.
    template <class T> bool save(const char* name, const T& value) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "save() stores raw bytes: use a POD struct");
        return platform_api_->save_data(name, &value, sizeof(T));
    }
    // Reads a value saved under a name; false (value unchanged) if missing or of a different size.
    template <class T> bool load(const char* name, T& value) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "load() reads raw bytes: use a POD struct");
        T stored;
        if (platform_api_->load_data(name, &stored, sizeof(T)) != sizeof(T))
        {
            return false;
        }
        value = stored;
        return true;
    }
    enum class Haptic : uint32_t
    {
        Light = 0,
        Medium = 1,
        Heavy = 2
    };
    // A haptic tap (nothing without a haptic device).
    void haptic(Haptic kind) const { platform_api_->haptic(static_cast<uint32_t>(kind)); }

    // ---- platform services (game_api.h): all asynchronous, so poll their states each tick. Unavailable on
    // desktop and web.
    enum class AdsState : uint32_t
    {
        Idle,
        Consent,
        NeedsTracking,
        Ready,
        Unavailable
    };
    enum class Ad : uint32_t
    {
        Interstitial = 0,
        Rewarded = 1
    };
    enum class AdStatus : uint32_t
    {
        None,
        Loading,
        Loaded,
        Showing,
        Failed
    };
    enum class AdResult : uint32_t
    {
        None,
        Closed,
        Rewarded
    };
    // Gathers ad consent (Google's form where the law needs it) and starts the ads SDK.
    void ads_start() const { platform_api_->ads_start(); }
    AdsState ads_state() const { return static_cast<AdsState>(platform_api_->ads_state()); }
    // iOS: shows Apple's tracking prompt (ads_state NeedsTracking waits for it, so the game can explain
    // first).
    void ads_request_tracking() const { platform_api_->ads_request_tracking(); }
    // Whether a settings screen must offer the privacy options (ads_privacy_show).
    bool ads_privacy_required() const { return platform_api_->ads_privacy_required(); }
    void ads_privacy_show() const { platform_api_->ads_privacy_show(); }
    // Preloads an ad. unit: the AdMob ad unit id (Google's test units in development).
    void ad_load(Ad kind, const char* unit) const
    {
        platform_api_->ad_load(static_cast<uint32_t>(kind), unit);
    }
    AdStatus ad_status(Ad kind) const
    {
        return static_cast<AdStatus>(platform_api_->ad_status(static_cast<uint32_t>(kind)));
    }
    // Shows a loaded ad (false if none is loaded); the game's audio pauses meanwhile.
    bool ad_show(Ad kind) const { return platform_api_->ad_show(static_cast<uint32_t>(kind)); }
    // How the last shown ad ended (Rewarded: watched to the end), once; None until it closes.
    AdResult ad_take_result(Ad kind) const
    {
        return static_cast<AdResult>(platform_api_->ad_take_result(static_cast<uint32_t>(kind)));
    }

    enum class GsState : uint32_t
    {
        SignedOut,
        SigningIn,
        SignedIn,
        Unavailable
    };
    // Signs in to Game Center / Play Games (the platform's banner or sheet).
    void gs_sign_in() const { platform_api_->gs_sign_in(); }
    GsState gs_state() const { return static_cast<GsState>(platform_api_->gs_state()); }
    // Submits a score to a leaderboard (signed in only).
    void gs_submit(const char* board, int64_t score) const { platform_api_->gs_submit(board, score); }
    // Unlocks an achievement fully (signed in only; sent once a session).
    void gs_unlock(const char* achievement) const { platform_api_->gs_unlock(achievement); }
    // Shows a leaderboard (today: today's scores), or with "" the platform's dashboard.
    void gs_show(const char* board = "", bool today = false) const
    {
        platform_api_->gs_show(board, today ? 1u : 0u);
    }

    // Stores bytes in the cloud key-value store (iCloud; small data such as a profile).
    bool cloud_set(const char* key, const void* data, uint32_t bytes) const
    {
        return platform_api_->cloud_set(key, data, bytes);
    }
    // A cloud value as bytes in a string; "" if there is none.
    std::string cloud_get(const char* key) const
    {
        std::string value(platform_api_->cloud_get(key, nullptr, 0), '\0');
        if (!value.empty())
        {
            platform_api_->cloud_get(key, value.data(), static_cast<uint32_t>(value.size()));
        }
        return value;
    }
    // How many values changed from another device since launch: when it moves, read them again.
    uint32_t cloud_changes() const { return platform_api_->cloud_changes(); }

    enum class Notify : uint32_t
    {
        NotAsked,
        Asking,
        Granted,
        Denied,
        Unavailable
    };
    // Asks permission for reminders (the first time).
    void notify_request() const { platform_api_->notify_request(); }
    Notify notify_permission() const { return static_cast<Notify>(platform_api_->notify_permission()); }
    // A reminder once at a local date (yyyymmdd) and time (hhmm); the same id replaces an earlier one.
    void notify_schedule(const char* id, const char* title, const char* body, int32_t date,
                         int32_t hhmm) const
    {
        platform_api_->notify_schedule(id, title, body, date, hhmm);
    }
    // Drops pending reminders whose id starts with the prefix.
    void notify_cancel(const char* id_prefix) const { platform_api_->notify_cancel(id_prefix); }
    // A file an earlier version of the app left in its data folder (save import); "" if none.
    std::string read_app_file(const char* name) const
    {
        std::string contents(platform_api_->read_app_file(name, nullptr, 0), '\0');
        if (!contents.empty())
        {
            platform_api_->read_app_file(name, contents.data(), static_cast<uint32_t>(contents.size()));
        }
        return contents;
    }

    // ---- speech recognition: one utterance at a time; read speech_results() every tick while listening.
    // Starts listening (lang: BCP 47 such as "ja-JP", "" for the system's); false when it can't.
    bool speech_start(const char* lang = "") const { return platform_api_->speech_start(lang); }
    void speech_stop() const { platform_api_->speech_stop(); }
    // 0 idle, 1 listening, 2 unavailable; reason: why it last stopped ("end", "no-speech", "not-allowed
    // ...").
    uint32_t speech_status(std::string* reason = nullptr) const
    {
        char last_reason[256] = {};
        const uint32_t status = platform_api_->speech_status(last_reason, sizeof last_reason);
        if (reason)
        {
            *reason = last_reason;
        }
        return status;
    }
    // This tick's results: interim ones, then one final, each with up to 5 alternatives.
    std::vector<GamicSpeechResult> speech_results() const
    {
        std::vector<GamicSpeechResult> out(platform_api_->speech_results(nullptr, 0));
        if (!out.empty())
        {
            platform_api_->speech_results(out.data(), static_cast<uint32_t>(out.size()));
        }
        return out;
    }

    // ---- microphone loudness: open it, then read mic_level() every tick.
    // Starts metering (the first time asks for the microphone); false without one.
    bool mic_open() const { return platform_api_->mic_open(); }
    void mic_close() const { platform_api_->mic_close(); }
    // The peak amplitude 0..1 of the latest input; -1 while closed or refused.
    float mic_level() const { return platform_api_->mic_level(); }

private:
    const GamicEngineAPI* platform_api_;
};

} // namespace gamic::detail
