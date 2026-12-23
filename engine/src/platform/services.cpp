// Platform services (ads, game services, cloud store, reminders): the shared state machine games poll,
// simulated in headless runs and forwarded to the platform's backend otherwise.
#include "platform/services.h"

#include "core/log.h"

#include <nlohmann/json.hpp>

#include <cstring>

namespace gamic {

namespace {
// Copies as much of value as fits into out (capacity bytes; out may be null to ask for the size) and returns
// the value's full size.
uint32_t copy_out(const std::string& value, void* out, uint32_t capacity)
{
    if (out && capacity)
    {
        std::memcpy(out, value.data(), std::min<size_t>(capacity, value.size()));
    }
    return static_cast<uint32_t>(value.size());
}
constexpr bool kBuiltIn = GAMIC_WITH_SERVICES;
} // namespace

Services::Services() = default;
Services::~Services() = default;

void Services::init(bool headless, const ServicesSim& sim)
{
    headless_ = headless;
    sim_ = sim;
    cloud_ = sim.cloud;
    if constexpr (!kBuiltIn)
    {
        ads_state_ = AdsState::Unavailable;
        gs_state_ = GsState::Unavailable;
        notify_ = NotifyPermission::Unavailable;
    }
    if (!headless_)
    {
        backend_ = make_services_backend();
        backend_->start(*this);
    }
}

bool Services::missing(const char* call)
{
    if constexpr (kBuiltIn)
    {
        return false;
    }
    if (reported_.insert(call).second)
    {
        GAMIC_ERROR("services",
                    "%s: this build has no platform services; add set(GAMIC_WITH_SERVICES ON) to the game's "
                    "CMakeLists.txt before add_subdirectory(gamic)",
                    call);
    }
    return true;
}

void Services::tick()
{
    if (!headless_)
    {
        return;
    }
    for (uint32_t kind = 0; kind < 2; ++kind)
    {
        Ad& ad = ads_[kind];
        if (ad.ticks == 0 || --ad.ticks > 0)
        {
            continue;
        }
        if (ad.status == AdStatus::Loading)
        {
            ad.status = sim_.fill ? AdStatus::Loaded : AdStatus::Failed;
        }
        else if (ad.status == AdStatus::Showing)
        {
            ad.status = AdStatus::None; // used up: the game loads the next one
            ad.result = kind == 1 && sim_.reward ? AdResult::Rewarded : AdResult::Closed;
        }
    }
    if (gs_state_ == GsState::SigningIn)
    {
        gs_state_ = sim_.signed_in ? GsState::SignedIn : GsState::SignedOut;
    }
    if (notify_ == NotifyPermission::Asking)
    {
        notify_ = sim_.notify == "granted" ? NotifyPermission::Granted : NotifyPermission::Denied;
    }
}

// ---- ads ----------------------------------------------------------------------------------------
void Services::ads_start()
{
    if (missing("ads_start") || ads_state_ != AdsState::Idle)
    {
        return;
    }
    if (headless_)
    {
        if (!sim_.ads)
        {
            ads_state_ = AdsState::Unavailable;
        }
        else
        {
            ads_state_ = sim_.tracking_prompt ? AdsState::NeedsTracking : AdsState::Ready;
        }
        return;
    }
    ads_state_ = AdsState::Consent;
    backend_->ads_start(*this);
}

void Services::ads_request_tracking()
{
    if (ads_state_ != AdsState::NeedsTracking)
    {
        return;
    }
    if (headless_)
    {
        ads_state_ = AdsState::Ready;
    }
    else
    {
        backend_->ads_request_tracking(*this);
    }
}

void Services::ads_privacy_show()
{
    if (!headless_ && privacy_required_)
    {
        backend_->ads_privacy_show(*this);
    }
}

void Services::ad_load(uint32_t kind, const std::string& unit)
{
    if (kind > 1 || ads_state_ != AdsState::Ready)
    {
        return;
    }
    Ad& ad = ads_[kind];
    if (ad.status == AdStatus::Loading || ad.status == AdStatus::Loaded || ad.status == AdStatus::Showing)
    {
        return;
    }
    ad.status = AdStatus::Loading;
    ad.unit = unit;
    if (headless_)
    {
        ad.ticks = 2; // the simulated network: loaded two ticks later
    }
    else
    {
        backend_->ad_load(*this, kind, unit);
    }
}

bool Services::ad_show(uint32_t kind)
{
    if (kind > 1 || ads_[kind].status != AdStatus::Loaded)
    {
        return false;
    }
    Ad& ad = ads_[kind];
    ad.status = AdStatus::Showing;
    ad.result = AdResult::None;
    ++ads_shown_;
    if (headless_)
    {
        ad.ticks = 3; // the simulated ad closes three ticks later
    }
    else
    {
        backend_->ad_show(*this, kind);
    }
    return true;
}

AdResult Services::ad_take_result(uint32_t kind)
{
    if (kind > 1)
    {
        return AdResult::None;
    }
    const AdResult result = ads_[kind].result;
    ads_[kind].result = AdResult::None;
    return result;
}

// ---- game services ---------------------------------------------------------------------------------
void Services::gs_sign_in()
{
    if (missing("gs_sign_in") || gs_state_ == GsState::SignedIn || gs_state_ == GsState::SigningIn ||
        gs_state_ == GsState::Unavailable)
    {
        return;
    }
    gs_state_ = GsState::SigningIn;
    if (!headless_)
    {
        backend_->gs_sign_in(*this);
    }
}

void Services::gs_submit(const std::string& board, int64_t score)
{
    if (gs_state_ != GsState::SignedIn || board.empty())
    {
        return;
    }
    if (headless_)
    {
        auto [it, fresh] = scores_.try_emplace(board, score);
        if (!fresh && score > it->second)
        {
            it->second = score;
        }
        return;
    }
    backend_->gs_submit(board, score);
}

void Services::gs_unlock(const std::string& id)
{
    if (gs_state_ != GsState::SignedIn || id.empty())
    {
        return;
    }
    if (!achievements_.insert(id).second)
    {
        return; // once a session (the platforms keep it for good)
    }
    if (!headless_)
    {
        backend_->gs_unlock(id);
    }
}

void Services::gs_show(const std::string& board, uint32_t scope)
{
    if (gs_state_ != GsState::SignedIn)
    {
        return;
    }
    if (headless_)
    {
        shown_.push_back(board.empty() ? "(dashboard)" : board + (scope == 1 ? " (today)" : ""));
    }
    else
    {
        backend_->gs_show(board, scope);
    }
}

// ---- cloud -----------------------------------------------------------------------------------------
bool Services::cloud_set(const std::string& key, const void* data, uint32_t bytes)
{
    if (missing("cloud_set") || key.empty())
    {
        return false;
    }
    std::string value(static_cast<const char*>(data), bytes);
    if (headless_)
    {
        cloud_[key] = std::move(value);
        return true;
    }
    return backend_->cloud_set(key, value);
}

uint32_t Services::cloud_get(const std::string& key, void* out, uint32_t capacity)
{
    if (missing("cloud_get"))
    {
        return 0;
    }
    std::string value;
    if (headless_)
    {
        auto it = cloud_.find(key);
        if (it == cloud_.end())
        {
            return 0;
        }
        value = it->second;
    }
    else if (!backend_->cloud_get(key, value))
    {
        return 0;
    }
    return copy_out(value, out, capacity);
}

// ---- notifications ---------------------------------------------------------------------------------
void Services::notify_request()
{
    if (missing("notify_request") || notify_ == NotifyPermission::Granted ||
        notify_ == NotifyPermission::Asking || notify_ == NotifyPermission::Unavailable)
    {
        return;
    }
    notify_ = NotifyPermission::Asking;
    if (!headless_)
    {
        backend_->notify_request(*this);
    }
}

void Services::notify_schedule(const std::string& id, const std::string& title, const std::string& body,
                               int32_t date, int32_t hhmm)
{
    if (notify_ != NotifyPermission::Granted || id.empty())
    {
        return;
    }
    if (headless_)
    {
        char when[24];
        std::snprintf(when, sizeof when, "%08d %04d ", date, hhmm);
        notifications_[id] = when + title + ": " + body;
        return;
    }
    backend_->notify_schedule(id, title, body, date, hhmm);
}

void Services::notify_cancel(const std::string& prefix)
{
    if (headless_)
    {
        for (auto it = notifications_.begin(); it != notifications_.end();)
        {
            it = it->first.rfind(prefix, 0) == 0 ? notifications_.erase(it) : std::next(it);
        }
        return;
    }
    backend_->notify_cancel(prefix);
}

uint32_t Services::read_app_file(const std::string& name, void* out, uint32_t capacity)
{
    if (missing("read_app_file") || name.empty() || name.find("..") != std::string::npos)
    {
        return 0;
    }
    std::string value;
    if (headless_)
    {
        auto it = sim_.app_files.find(name);
        if (it == sim_.app_files.end())
        {
            return 0;
        }
        value = it->second;
    }
    else if (!backend_->read_app_file(name, value))
    {
        return 0;
    }
    return copy_out(value, out, capacity);
}

nlohmann::json Services::dump() const
{
    static constexpr const char* kAdsStates[] = {"idle", "consent", "needs_tracking", "ready", "unavailable"};
    static constexpr const char* kAdStatuses[] = {"none", "loading", "loaded", "showing", "failed"};
    static constexpr const char* kGsStates[] = {"signed_out", "signing_in", "signed_in", "unavailable"};
    static constexpr const char* kPermissions[] = {"not_asked", "asking", "granted", "denied", "unavailable"};
    nlohmann::json out;
    out["ads"] = kAdsStates[static_cast<uint32_t>(ads_state_)];
    out["interstitial"] = kAdStatuses[static_cast<uint32_t>(ads_[0].status)];
    out["rewarded"] = kAdStatuses[static_cast<uint32_t>(ads_[1].status)];
    out["ads_shown"] = ads_shown_;
    out["game_services"] = kGsStates[static_cast<uint32_t>(gs_state_)];
    out["scores"] = scores_;
    out["achievements"] = achievements_;
    out["shown"] = shown_;
    nlohmann::json cloud_sizes = nlohmann::json::object();
    for (const auto& [key, value] : cloud_)
    {
        cloud_sizes[key] = value.size(); // sizes only: values may be binary
    }
    out["cloud"] = cloud_sizes;
    out["cloud_changes"] = cloud_changes_;
    out["notify"] = kPermissions[static_cast<uint32_t>(notify_)];
    out["notifications"] = notifications_;
    return out;
}

} // namespace gamic
