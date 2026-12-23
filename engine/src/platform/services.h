// Platform services for shipping games (game_api.h "Platform services"): ads (AdMob, with Google's consent
// form and Apple's tracking prompt), game services (Game Center / Google Play Games: sign-in, leaderboards,
// achievements), cloud key-value storage (iCloud), local notifications (reminders) and reading files an
// earlier version of the app left in its data folder (save import). Everything is asynchronous and polled per
// tick; a platform without a service reports it unavailable and ignores its calls.
//
// Backends: services_apple.mm (iOS: GameKit, NSUbiquitousKeyValueStore, UserNotifications; ads in
// services_admob.mm when the game supplies the SDK, GAMIC_ADMOB_SDK_DIR), services_android.cpp (JNI into
// GamicActivity), services_none.cpp (desktop, web, and
// builds without GAMIC_WITH_SERVICES, where every service is unavailable, headless too). Headless runs never
// touch a backend: they simulate every service deterministically (scenario "services", see docs/SCENARIOS.md)
// and dumps show what the game did.
#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace gamic {

enum class AdsState : uint32_t
{
    Idle = 0,
    Consent = 1,
    NeedsTracking = 2,
    Ready = 3,
    Unavailable = 4
};
enum class AdStatus : uint32_t
{
    None = 0,
    Loading = 1,
    Loaded = 2,
    Showing = 3,
    Failed = 4
};
enum class AdResult : uint32_t
{
    None = 0,
    Closed = 1,
    Rewarded = 2
};
enum class GsState : uint32_t
{
    SignedOut = 0,
    SigningIn = 1,
    SignedIn = 2,
    Unavailable = 3
};
enum class NotifyPermission : uint32_t
{
    NotAsked = 0,
    Asking = 1,
    Granted = 2,
    Denied = 3,
    Unavailable = 4
};

// What a headless run's services do (scenario "services")
struct ServicesSim
{
    bool ads = true;                          // the SDK starts (consent given)
    bool tracking_prompt = false;             // iOS: ads wait for ads_request_tracking
    bool fill = true;                         // ads load
    bool reward = true;                       // a rewarded ad is watched to the end
    bool signed_in = true;                    // game services sign in
    std::string notify = "granted";           // the notification permission's answer: granted | denied
    std::map<std::string, std::string> cloud; // the cloud store's values at start
    // files in the app's data folder (an earlier version's saves)
    std::map<std::string, std::string> app_files;
};

class Services;

// A platform's native implementation (services_<platform>). It does the work and reports back through the
// Services setters; Services keeps the state games poll. Ad kinds: 0 interstitial, 1 rewarded.
class ServicesBackend
{
public:
    virtual ~ServicesBackend() = default;

    // At init: report what the platform already knows (a permission given in an earlier session).
    virtual void start(Services& /*services*/) {}

    // Starts the ads SDK: consent form first (where required), then the SDK.
    virtual void ads_start(Services& services) = 0;
    // iOS: shows Apple's tracking prompt, then finishes starting the ads SDK.
    virtual void ads_request_tracking(Services& services) = 0;
    // Shows the consent form again (the game's privacy settings button).
    virtual void ads_privacy_show(Services& services) = 0;
    virtual void ad_load(Services& services, uint32_t kind, const std::string& unit) = 0;
    virtual void ad_show(Services& services, uint32_t kind) = 0;

    virtual void gs_sign_in(Services& services) = 0;
    virtual void gs_submit(const std::string& board, int64_t score) = 0;
    virtual void gs_unlock(const std::string& id) = 0;
    // Shows the platform's leaderboard UI (scope: 0 all time, 1 this week, 2 today).
    virtual void gs_show(const std::string& board, uint32_t scope) = 0;

    virtual bool cloud_set(const std::string& key, const std::string& value) = 0;
    virtual bool cloud_get(const std::string& key, std::string& out) = 0;

    virtual void notify_request(Services& services) = 0;
    virtual void notify_schedule(const std::string& id, const std::string& title, const std::string& body,
                                 int32_t date, int32_t hhmm) = 0;
    virtual void notify_cancel(const std::string& prefix) = 0;

    virtual bool read_app_file(const std::string& name, std::string& out) = 0;
};

// The current platform's backend (services_apple.mm, services_android.cpp or services_none.cpp).
std::unique_ptr<ServicesBackend> make_services_backend();

// The platform services games use (GamicEngineAPI ads_*, ad_*, gs_*, cloud_*, notify_*, read_app_file).
// Everything is asynchronous: a call starts something, and the state functions show how it is going.
class Services
{
public:
    Services();
    ~Services();

    // headless: simulate every service from sim instead of using the platform's backend.
    void init(bool headless, const ServicesSim& sim);

    // Call once per tick. Headless: the simulation advances (a load finishes, a shown ad closes).
    void tick();

    // ---- ads (kind 0 interstitial, 1 rewarded)

    // Starts the ads SDK (consent form first where the law requires one). Watch ads_state().
    void ads_start();
    AdsState ads_state() const { return ads_state_; }
    // iOS, in state NeedsTracking: shows Apple's tracking prompt.
    void ads_request_tracking();
    // Whether the game must offer a privacy settings button (the consent form said so).
    bool ads_privacy_required() const { return privacy_required_; }
    // Shows the consent form again.
    void ads_privacy_show();
    // Starts loading an ad of a kind from an ad unit id. Watch ad_status(kind).
    void ad_load(uint32_t kind, const std::string& unit);
    AdStatus ad_status(uint32_t kind) const { return kind < 2 ? ads_[kind].status : AdStatus::None; }
    // Shows a loaded ad. Returns false when none is loaded. Sound is muted while it shows.
    bool ad_show(uint32_t kind);
    // How the last shown ad ended (Closed, or Rewarded when watched to the end); reading it clears it.
    AdResult ad_take_result(uint32_t kind);
    // Whether an ad is on screen.
    bool ad_showing() const
    {
        return ads_[0].status == AdStatus::Showing || ads_[1].status == AdStatus::Showing;
    }

    // ---- game services (Game Center / Google Play Games)

    void gs_sign_in();
    GsState gs_state() const { return gs_state_; }
    // Submits a score to a leaderboard (ignored unless signed in).
    void gs_submit(const std::string& board, int64_t score);
    // Unlocks an achievement.
    void gs_unlock(const std::string& id);
    // Opens the platform's leaderboard UI (scope: 0 all time, 1 this week, 2 today).
    void gs_show(const std::string& board, uint32_t scope);

    // ---- cloud key-value store (iCloud)

    // Stores bytes under a key. Returns false when the store isn't available.
    bool cloud_set(const std::string& key, const void* data, uint32_t bytes);
    // Copies a key's value into out (when it fits in capacity) and returns its size; 0 if missing.
    uint32_t cloud_get(const std::string& key, void* out, uint32_t capacity);
    // Counts changes pushed from other devices: a different value means re-read.
    uint32_t cloud_changes() const { return cloud_changes_; }

    // ---- local notifications (reminders)

    // Asks the player for permission to notify. Watch notify_permission().
    void notify_request();
    NotifyPermission notify_permission() const { return notify_; }
    // Schedules a notification at a local date (yyyymmdd) and time (hhmm); the same id replaces it.
    void notify_schedule(const std::string& id, const std::string& title, const std::string& body,
                         int32_t date, int32_t hhmm);
    // Cancels every scheduled notification whose id starts with prefix.
    void notify_cancel(const std::string& prefix);

    // Copies a file an earlier version of the app left in its data folder into out (when it fits in
    // capacity) and returns its size; 0 if there is none.
    uint32_t read_app_file(const std::string& name, void* out, uint32_t capacity);

    // The dump's /services object: every state, and headless, what the game asked for.
    nlohmann::json dump() const;

    // ---- backend callbacks (any thread; the main thread reads the state a tick later at worst)

    void set_ads_state(AdsState state) { ads_state_ = state; }
    void set_privacy_required(bool required) { privacy_required_ = required; }
    void set_ad_status(uint32_t kind, AdStatus status)
    {
        if (kind < 2)
        {
            ads_[kind].status = status;
        }
    }
    void set_ad_result(uint32_t kind, AdResult result)
    {
        if (kind < 2)
        {
            ads_[kind].result = result;
        }
    }
    void set_gs_state(GsState state) { gs_state_ = state; }
    void set_notify(NotifyPermission permission) { notify_ = permission; }
    void cloud_changed() { ++cloud_changes_; }

private:
    struct Ad
    {
        AdStatus status = AdStatus::None;
        AdResult result = AdResult::None;
        std::string unit;
        int ticks = 0; // headless: ticks until the load / the show finishes
    };
    // Whether this build was made without the services (GAMIC_WITH_SERVICES off): then logs, once per call,
    // how to turn them on.
    bool missing(const char* call);

    std::set<std::string> reported_; // the calls missing() has logged
    bool headless_ = true;
    ServicesSim sim_;
    std::unique_ptr<ServicesBackend> backend_;
    AdsState ads_state_ = AdsState::Idle;
    bool privacy_required_ = false;
    Ad ads_[2]; // by kind
    GsState gs_state_ = GsState::SignedOut;
    NotifyPermission notify_ = NotifyPermission::NotAsked;
    uint32_t cloud_changes_ = 0;
    // headless records (dumps): what the game asked for
    std::map<std::string, int64_t> scores_;
    std::set<std::string> achievements_;
    std::vector<std::string> shown_;
    std::map<std::string, std::string> cloud_;
    std::map<std::string, std::string> notifications_; // id -> "yyyymmdd hhmm title: body"
    uint32_t ads_shown_ = 0;
};

} // namespace gamic
