#include "platform/services.h"

#include <nlohmann/json.hpp>

#include <cstring>

namespace gamic {

Services::Services() = default;
Services::~Services() = default;

void Services::init(bool headless, const ServicesSim& sim)
{
    headless_ = headless;
    sim_ = sim;
    cloud_ = sim.cloud;
    if (!headless_)
    {
        backend_ = make_services_backend();
        backend_->start(*this);
    }
}

void Services::tick()
{
    if (!headless_)
    {
        return;
    }
    for (uint32_t k = 0; k < 2; ++k)
    {
        Ad& a = ad_[k];
        if (a.ticks > 0 && --a.ticks == 0)
        {
            if (a.status == AdStatus::Loading)
            {
                a.status = sim_.fill ? AdStatus::Loaded : AdStatus::Failed;
            }
            else if (a.status == AdStatus::Showing)
            {
                a.status = AdStatus::None; // used up: load the next one
                a.result = k == 1 && sim_.reward ? AdResult::Rewarded : AdResult::Closed;
            }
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
    if (ads_state_ != AdsState::Idle)
    {
        return;
    }
    if (headless_)
    {
        ads_state_ = !sim_.ads              ? AdsState::Unavailable
                     : sim_.tracking_prompt ? AdsState::NeedsTracking
                                            : AdsState::Ready;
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
    Ad& a = ad_[kind];
    if (a.status == AdStatus::Loading || a.status == AdStatus::Loaded || a.status == AdStatus::Showing)
    {
        return;
    }
    a.status = AdStatus::Loading, a.unit = unit;
    if (headless_)
    {
        a.ticks = 2;
    }
    else
    {
        backend_->ad_load(*this, kind, unit);
    }
}

bool Services::ad_show(uint32_t kind)
{
    if (kind > 1 || ad_[kind].status != AdStatus::Loaded)
    {
        return false;
    }
    Ad& a = ad_[kind];
    a.status = AdStatus::Showing, a.result = AdResult::None;
    ++ads_shown_;
    if (headless_)
    {
        a.ticks = 3;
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
    const AdResult r = ad_[kind].result;
    ad_[kind].result = AdResult::None;
    return r;
}

// ---- game services ---------------------------------------------------------------------------------
void Services::gs_sign_in()
{
    if (gs_state_ == GsState::SignedIn || gs_state_ == GsState::SigningIn ||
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
    if (key.empty())
    {
        return false;
    }
    std::string v(static_cast<const char*>(data), bytes);
    if (headless_)
    {
        cloud_[key] = std::move(v);
        return true;
    }
    return backend_->cloud_set(key, v);
}

uint32_t Services::cloud_get(const std::string& key, void* out, uint32_t cap)
{
    std::string v;
    if (headless_)
    {
        auto it = cloud_.find(key);
        if (it == cloud_.end())
        {
            return 0;
        }
        v = it->second;
    }
    else if (!backend_->cloud_get(key, v))
    {
        return 0;
    }
    if (out && cap)
    {
        std::memcpy(out, v.data(), std::min<size_t>(cap, v.size()));
    }
    return static_cast<uint32_t>(v.size());
}

// ---- notifications ---------------------------------------------------------------------------------
void Services::notify_request()
{
    if (notify_ == NotifyPermission::Granted || notify_ == NotifyPermission::Asking ||
        notify_ == NotifyPermission::Unavailable)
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

uint32_t Services::read_app_file(const std::string& name, void* out, uint32_t cap)
{
    if (name.empty() || name.find("..") != std::string::npos)
    {
        return 0;
    }
    std::string v;
    if (headless_)
    {
        auto it = sim_.app_files.find(name);
        if (it == sim_.app_files.end())
        {
            return 0;
        }
        v = it->second;
    }
    else if (!backend_->read_app_file(name, v))
    {
        return 0;
    }
    if (out && cap)
    {
        std::memcpy(out, v.data(), std::min<size_t>(cap, v.size()));
    }
    return static_cast<uint32_t>(v.size());
}

nlohmann::json Services::dump() const
{
    static const char* kAds[] = {"idle", "consent", "needs_tracking", "ready", "unavailable"};
    static const char* kAd[] = {"none", "loading", "loaded", "showing", "failed"};
    static const char* kGs[] = {"signed_out", "signing_in", "signed_in", "unavailable"};
    static const char* kNotify[] = {"not_asked", "asking", "granted", "denied", "unavailable"};
    nlohmann::json j;
    j["ads"] = kAds[static_cast<uint32_t>(ads_state_)];
    j["interstitial"] = kAd[static_cast<uint32_t>(ad_[0].status)];
    j["rewarded"] = kAd[static_cast<uint32_t>(ad_[1].status)];
    j["ads_shown"] = ads_shown_;
    j["game_services"] = kGs[static_cast<uint32_t>(gs_state_)];
    j["scores"] = scores_;
    j["achievements"] = achievements_;
    j["shown"] = shown_;
    nlohmann::json c = nlohmann::json::object();
    for (const auto& [k, v] : cloud_)
    {
        c[k] = v.size(); // sizes (values may be binary)
    }
    j["cloud"] = c;
    j["cloud_changes"] = cloud_changes_;
    j["notify"] = kNotify[static_cast<uint32_t>(notify_)];
    j["notifications"] = notifications_;
    return j;
}

} // namespace gamic
