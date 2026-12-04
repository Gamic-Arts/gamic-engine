// The AdMob part of the iOS services backend (services_admob.mm, built when the game supplies Google's SDK:
// GAMIC_ADMOB_SDK_DIR). Without it ads report unavailable.
#pragma once

#include <cstdint>
#include <string>

namespace gamic {
class Services;

// Asks for consent where the law needs it (Google's UMP form), then moves the ads state on: NeedsTracking,
// Ready (the SDK started) or Unavailable. The ServicesBackend methods of the same names forward here.
void admob_start(Services& services);

// Shows Apple's tracking prompt, then starts the SDK (Ready) or reports Unavailable.
void admob_request_tracking(Services& services);

// Shows Google's privacy options form, then re-checks consent as admob_start does.
void admob_privacy_show(Services& services);

// Loads an ad of kind (0 interstitial, 1 rewarded) from the ad unit id; the status becomes Loaded or Failed.
void admob_load(Services& services, uint32_t kind, const std::string& unit);

// Shows the loaded ad of kind; when it closes the result is Rewarded (rewarded ad watched) or Closed.
void admob_show(Services& services, uint32_t kind);
} // namespace gamic
