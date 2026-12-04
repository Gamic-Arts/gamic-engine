// Android platform services: not wired yet (JNI into GamicActivity comes with the Android SDKs); each reports
// unavailable.
#include "platform/services.h"

namespace gamic {

namespace {
class NoServices final : public ServicesBackend
{
  public:
    void ads_start(Services& s) override { s.set_ads_state(AdsState::Unavailable); }
    void ads_request_tracking(Services&) override {}
    void ads_privacy_show(Services&) override {}
    void ad_load(Services& s, uint32_t kind, const std::string&) override
    {
        s.set_ad_status(kind, AdStatus::Failed);
    }
    void ad_show(Services& s, uint32_t kind) override { s.set_ad_status(kind, AdStatus::None); }
    void gs_sign_in(Services& s) override { s.set_gs_state(GsState::Unavailable); }
    void gs_submit(const std::string&, int64_t) override {}
    void gs_unlock(const std::string&) override {}
    void gs_show(const std::string&, uint32_t) override {}
    bool cloud_set(const std::string&, const std::string&) override { return false; }
    bool cloud_get(const std::string&, std::string&) override { return false; }
    void notify_request(Services& s) override { s.set_notify(NotifyPermission::Unavailable); }
    void notify_schedule(const std::string&, const std::string&, const std::string&, int32_t,
                         int32_t) override
    {}
    void notify_cancel(const std::string&) override {}
    bool read_app_file(const std::string&, std::string&) override { return false; }
};
} // namespace

std::unique_ptr<ServicesBackend> make_services_backend()
{
    return std::make_unique<NoServices>();
}

} // namespace gamic
