// The AdMob part of the iOS services backend (services_admob.mm, built when the game supplies Google's SDK:
// GAMIC_ADMOB_SDK_DIR). Without it ads report unavailable.
#pragma once

#include <cstdint>
#include <string>

namespace gamic {
class Services;
void admob_start(Services& s);
void admob_request_tracking(Services& s);
void admob_privacy_show(Services& s);
void admob_load(Services& s, uint32_t kind, const std::string& unit);
void admob_show(Services& s, uint32_t kind);
} // namespace gamic
