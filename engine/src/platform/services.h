// Platform services for shipping games (game_api.h "Platform services"): ads (AdMob, with Google's consent
// form and Apple's tracking prompt), game services (Game Center / Google Play Games: sign-in, leaderboards,
// achievements), cloud key-value storage (iCloud), local notifications (reminders) and reading files an
// earlier version of the app left in its data folder (save import). Everything is asynchronous and polled per
// tick; a platform without a service reports it unavailable and ignores its calls.
//
// Backends: services_apple.mm (iOS: GameKit, NSUbiquitousKeyValueStore, UserNotifications; ads in
// services_admob.mm when the game supplies the SDK, GAMIC_ADMOB_SDK_DIR), services_android.cpp (JNI into
// GamicActivity), services_none.cpp (desktop, web). Headless runs never touch a backend: they simulate every
// service deterministically (scenario "services", see docs/SCENARIOS.md) and dumps show what the game did.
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
    std::map<std::string, std::string>
        app_files; // files in the app's data folder (an earlier version's saves)
};

// A native backend (one per platform); the Services front keeps the state games poll.
class ServicesBackend
{
  public:
    virtual ~ServicesBackend() = default;
    virtual void start(class Services&) {
    } // at init: the states the platform already knows (a permission given before)
    virtual void ads_start(class Services& s) = 0;
    virtual void ads_request_tracking(Services& s) = 0;
    virtual void ads_privacy_show(Services& s) = 0;
    virtual void ad_load(Services& s, uint32_t kind, const std::string& unit) = 0;
    virtual void ad_show(Services& s, uint32_t kind) = 0;
    virtual void gs_sign_in(Services& s) = 0;
    virtual void gs_submit(const std::string& board, int64_t score) = 0;
    virtual void gs_unlock(const std::string& id) = 0;
    virtual void gs_show(const std::string& board, uint32_t scope) = 0;
    virtual bool cloud_set(const std::string& key, const std::string& value) = 0;
    virtual bool cloud_get(const std::string& key, std::string& out) = 0;
    virtual void notify_request(Services& s) = 0;
    virtual void notify_schedule(const std::string& id, const std::string& title, const std::string& body,
                                 int32_t date, int32_t hhmm) = 0;
    virtual void notify_cancel(const std::string& prefix) = 0;
    virtual bool read_app_file(const std::string& name, std::string& out) = 0;
};
std::unique_ptr<ServicesBackend> make_services_backend(); // the platform's (services_<platform>)

class Services
{
  public:
    Services();
    ~Services();
    void init(bool headless, const ServicesSim& sim);
    void tick(); // headless: the simulation advances (a load finishes, a shown ad closes)

    // ads: kind 0 interstitial, 1 rewarded
    void ads_start();
    AdsState ads_state() const { return ads_state_; }
    void ads_request_tracking();
    bool ads_privacy_required() const { return privacy_required_; }
    void ads_privacy_show();
    void ad_load(uint32_t kind, const std::string& unit);
    AdStatus ad_status(uint32_t kind) const { return kind < 2 ? ad_[kind].status : AdStatus::None; }
    bool ad_show(uint32_t kind);
    AdResult ad_take_result(uint32_t kind);
    bool ad_showing() const
    {
        return ad_[0].status == AdStatus::Showing || ad_[1].status == AdStatus::Showing;
    }

    // game services
    void gs_sign_in();
    GsState gs_state() const { return gs_state_; }
    void gs_submit(const std::string& board, int64_t score);
    void gs_unlock(const std::string& id);
    void gs_show(const std::string& board, uint32_t scope);

    // cloud key-value
    bool cloud_set(const std::string& key, const void* data, uint32_t bytes);
    uint32_t cloud_get(const std::string& key, void* out, uint32_t cap);
    uint32_t cloud_changes() const { return cloud_changes_; }

    // notifications: date yyyymmdd, hhmm in local time
    void notify_request();
    NotifyPermission notify_permission() const { return notify_; }
    void notify_schedule(const std::string& id, const std::string& title, const std::string& body,
                         int32_t date, int32_t hhmm);
    void notify_cancel(const std::string& prefix);

    uint32_t read_app_file(const std::string& name, void* out, uint32_t cap);

    nlohmann::json dump() const;

    // backend callbacks (any thread; the state is read on the main thread a tick later at worst)
    void set_ads_state(AdsState s) { ads_state_ = s; }
    void set_privacy_required(bool r) { privacy_required_ = r; }
    void set_ad_status(uint32_t kind, AdStatus s)
    {
        if (kind < 2)
        {
            ad_[kind].status = s;
        }
    }
    void set_ad_result(uint32_t kind, AdResult r)
    {
        if (kind < 2)
        {
            ad_[kind].result = r;
        }
    }
    void set_gs_state(GsState s) { gs_state_ = s; }
    void set_notify(NotifyPermission n) { notify_ = n; }
    void cloud_changed() { ++cloud_changes_; }

  private:
    struct Ad
    {
        AdStatus status = AdStatus::None;
        AdResult result = AdResult::None;
        std::string unit;
        int ticks = 0; // headless: ticks until the load / the show finishes
    };
    bool headless_ = true;
    ServicesSim sim_;
    std::unique_ptr<ServicesBackend> backend_;
    AdsState ads_state_ = AdsState::Idle;
    bool privacy_required_ = false;
    Ad ad_[2];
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
