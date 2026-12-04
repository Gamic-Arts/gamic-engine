// The platform part of the GamicEngineAPI table: speech, the microphone, websockets, file picking, saves,
// haptics, and platform services (ads, game services, the cloud store, reminders; platform/services.h).
#include "app/app.h"
#include "app/app_api.h"
#include "core/log.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace gamic {
namespace {
App* g_app = nullptr;

bool api_speech_start(const char* lang)
{
    return g_app->speech().start(lang ? lang : "");
}
void api_speech_stop()
{
    g_app->speech().stop();
}
uint32_t api_speech_status(char* reason, uint32_t cap)
{
    if (reason && cap)
    {
        std::snprintf(reason, cap, "%s", g_app->speech().reason().c_str());
    }
    return static_cast<uint32_t>(g_app->speech().state());
}
uint32_t api_speech_results(GamicSpeechResult* out, uint32_t max)
{
    const auto& results = g_app->speech().results();
    if (!out)
    {
        return static_cast<uint32_t>(results.size());
    }
    uint32_t count = 0;
    for (; count < max && count < results.size(); ++count)
    {
        GamicSpeechResult& result = out[count];
        result = {};
        result.final = results[count].final;
        for (const auto& a : results[count].alternatives)
        {
            if (result.count >= 5)
            {
                break;
            }
            std::snprintf(result.alternatives[result.count++], sizeof result.alternatives[0], "%s",
                          a.c_str());
        }
    }
    return count;
}

bool api_mic_open()
{
    return g_app->mic().open();
}
void api_mic_close()
{
    g_app->mic().close();
}
float api_mic_level()
{
    return g_app->mic().level();
}
uint32_t api_ws_open(const char* url)
{
    return url ? g_app->websockets().open(url) : 0;
}
uint32_t api_ws_status(uint32_t socket)
{
    return static_cast<uint32_t>(g_app->websockets().status(socket));
}
bool api_ws_send(uint32_t socket, const char* text, uint32_t bytes)
{
    return text && g_app->websockets().send(socket, std::string_view(text, bytes));
}
uint32_t api_ws_receive(uint32_t socket, char* out, uint32_t cap)
{
    return g_app->websockets().receive(socket, out, cap);
}
void api_ws_close(uint32_t socket)
{
    g_app->websockets().close(socket);
}

void api_open_file_dialog(const char* name, const char* ext)
{
    g_app->platform().open_file_dialog(g_app->window(), name ? name : "Files", ext ? ext : "");
}
bool api_take_picked_file(char* out, uint32_t cap)
{
    std::string path_text;
    if (!out || cap == 0 || !g_app->platform().take_picked_file(path_text))
    {
        return false;
    }
    std::strncpy(out, path_text.c_str(), cap - 1);
    out[cap - 1] = '\0';
    if (path_text.size() >= cap)
    {
        GAMIC_WARN("platform", "picked path truncated to %u bytes: %s", cap - 1, path_text.c_str());
    }
    return true;
}
bool api_save_data(const char* name, const void* data, uint32_t bytes)
{
    return name && (data || bytes == 0) && g_app->platform().save(name, data, bytes);
}
uint32_t api_load_data(const char* name, void* out, uint32_t cap)
{
    return name ? g_app->platform().load(name, out, cap) : 0;
}
void api_haptic(uint32_t kind)
{
    g_app->platform().haptic(kind);
}

// platform services (platform/services.h)
std::string str_or_empty(const char* text)
{
    return text ? std::string(text) : std::string();
}
void api_ads_start()
{
    g_app->services().ads_start();
}
uint32_t api_ads_state()
{
    return static_cast<uint32_t>(g_app->services().ads_state());
}
void api_ads_request_tracking()
{
    g_app->services().ads_request_tracking();
}
bool api_ads_privacy_required()
{
    return g_app->services().ads_privacy_required();
}
void api_ads_privacy_show()
{
    g_app->services().ads_privacy_show();
}
void api_ad_load(uint32_t kind, const char* unit)
{
    g_app->services().ad_load(kind, str_or_empty(unit));
}
uint32_t api_ad_status(uint32_t kind)
{
    return static_cast<uint32_t>(g_app->services().ad_status(kind));
}
bool api_ad_show(uint32_t kind)
{
    return g_app->services().ad_show(kind);
}
uint32_t api_ad_take_result(uint32_t kind)
{
    return static_cast<uint32_t>(g_app->services().ad_take_result(kind));
}
void api_gs_sign_in()
{
    g_app->services().gs_sign_in();
}
uint32_t api_gs_state()
{
    return static_cast<uint32_t>(g_app->services().gs_state());
}
void api_gs_submit(const char* board, int64_t score)
{
    g_app->services().gs_submit(str_or_empty(board), score);
}
void api_gs_unlock(const char* id)
{
    g_app->services().gs_unlock(str_or_empty(id));
}
void api_gs_show(const char* board, uint32_t scope)
{
    g_app->services().gs_show(str_or_empty(board), scope);
}
bool api_cloud_set(const char* key, const void* data, uint32_t bytes)
{
    return data && g_app->services().cloud_set(str_or_empty(key), data, bytes);
}
uint32_t api_cloud_get(const char* key, void* out, uint32_t cap)
{
    return g_app->services().cloud_get(str_or_empty(key), out, cap);
}
uint32_t api_cloud_changes()
{
    return g_app->services().cloud_changes();
}
void api_notify_request()
{
    g_app->services().notify_request();
}
uint32_t api_notify_permission()
{
    return static_cast<uint32_t>(g_app->services().notify_permission());
}
void api_notify_schedule(const char* id, const char* title, const char* body, int32_t date, int32_t hhmm)
{
    g_app->services().notify_schedule(str_or_empty(id), str_or_empty(title), str_or_empty(body), date, hhmm);
}
void api_notify_cancel(const char* prefix)
{
    g_app->services().notify_cancel(str_or_empty(prefix));
}
uint32_t api_read_app_file(const char* name, void* out, uint32_t cap)
{
    return g_app->services().read_app_file(str_or_empty(name), out, cap);
}
} // namespace

void fill_platform_api(GamicEngineAPI& api, App* app)
{
    g_app = app;
    api.ws_open = api_ws_open;
    api.ws_status = api_ws_status;
    api.ws_send = api_ws_send;
    api.ws_receive = api_ws_receive;
    api.ws_close = api_ws_close;
    api.speech_start = api_speech_start;
    api.speech_stop = api_speech_stop;
    api.speech_status = api_speech_status;
    api.speech_results = api_speech_results;
    api.mic_open = api_mic_open;
    api.mic_close = api_mic_close;
    api.mic_level = api_mic_level;
    api.open_file_dialog = api_open_file_dialog;
    api.take_picked_file = api_take_picked_file;
    api.save_data = api_save_data;
    api.load_data = api_load_data;
    api.haptic = api_haptic;
    api.ads_start = api_ads_start;
    api.ads_state = api_ads_state;
    api.ads_request_tracking = api_ads_request_tracking;
    api.ads_privacy_required = api_ads_privacy_required;
    api.ads_privacy_show = api_ads_privacy_show;
    api.ad_load = api_ad_load;
    api.ad_status = api_ad_status;
    api.ad_show = api_ad_show;
    api.ad_take_result = api_ad_take_result;
    api.gs_sign_in = api_gs_sign_in;
    api.gs_state = api_gs_state;
    api.gs_submit = api_gs_submit;
    api.gs_unlock = api_gs_unlock;
    api.gs_show = api_gs_show;
    api.cloud_set = api_cloud_set;
    api.cloud_get = api_cloud_get;
    api.cloud_changes = api_cloud_changes;
    api.notify_request = api_notify_request;
    api.notify_permission = api_notify_permission;
    api.notify_schedule = api_notify_schedule;
    api.notify_cancel = api_notify_cancel;
    api.read_app_file = api_read_app_file;
}

} // namespace gamic
