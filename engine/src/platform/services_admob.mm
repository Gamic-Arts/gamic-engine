// AdMob on iOS (services_admob.h): Google's consent form (UMP) where the law needs it, then Apple's tracking
// prompt when the game asks for it (ads_request_tracking, after its own explanation), then the SDK; rewarded
// and interstitial ads, one of each loaded at a time. Built only when the game supplies the SDK
// (GAMIC_ADMOB_SDK_DIR); the app ID goes in Info.plist (GAMIC_ADMOB_APP_ID_IOS).
#include "platform/services_admob.h"
#include "platform/services.h"

#import <AppTrackingTransparency/AppTrackingTransparency.h>
#import <Foundation/Foundation.h>
#import <GoogleMobileAds/GoogleMobileAds.h>
#import <UIKit/UIKit.h>
#import <UserMessagingPlatform/UserMessagingPlatform.h>

namespace gamic {
UIViewController* services_top_view_controller();
}

// One per format: the loaded ad and its full-screen callbacks
@interface GamicAdSlot : NSObject <GADFullScreenContentDelegate>
@property(nonatomic, assign) gamic::Services* services;
@property(nonatomic, assign) uint32_t kind;
@property(nonatomic, strong) id ad; // GADInterstitialAd or GADRewardedAd
@property(nonatomic, assign) BOOL earned;
@end

@implementation GamicAdSlot
- (void)adDidDismissFullScreenContent:(id<GADFullScreenPresentingAd>)ad
{
    self.ad = nil;
    self.services->set_ad_result(self.kind,
                                 self.earned ? gamic::AdResult::Rewarded : gamic::AdResult::Closed);
    self.services->set_ad_status(self.kind, gamic::AdStatus::None);
}
- (void)ad:(id<GADFullScreenPresentingAd>)ad didFailToPresentFullScreenContentWithError:(NSError*)error
{
    NSLog(@"[gamic] ad failed to show: %@", error.localizedDescription);
    self.ad = nil;
    self.services->set_ad_result(self.kind, gamic::AdResult::Closed);
    self.services->set_ad_status(self.kind, gamic::AdStatus::None);
}
@end

namespace gamic {

namespace {
GamicAdSlot* g_slots[2] = {nil, nil};
bool g_started = false;

GamicAdSlot* slot(Services& services, uint32_t kind)
{
    if (!g_slots[kind])
    {
        g_slots[kind] = [[GamicAdSlot alloc] init];
        g_slots[kind].kind = kind;
    }
    g_slots[kind].services = &services;
    return g_slots[kind];
}

void start_sdk(Services& services)
{
    if (g_started)
    {
        services.set_ads_state(AdsState::Ready);
        return;
    }
    g_started = true;
    Services* services_pointer = &services;
    [GADMobileAds.sharedInstance startWithCompletionHandler:^(GADInitializationStatus*) {
      NSLog(@"[gamic] ads: the SDK started");
      dispatch_async(dispatch_get_main_queue(), ^{
        services_pointer->set_ads_state(AdsState::Ready);
      });
    }];
}

// After consent: wait for the game to ask for the tracking prompt, or start the SDK if it was answered
// before.
void after_consent(Services& services)
{
    UMPConsentInformation* consent = UMPConsentInformation.sharedInstance;
    services.set_privacy_required(consent.privacyOptionsRequirementStatus ==
                                  UMPPrivacyOptionsRequirementStatusRequired);
    NSLog(@"[gamic] ads: consent status %ld, can request ads: %@", (long)consent.consentStatus,
          consent.canRequestAds ? @"yes" : @"no");
    if (!consent.canRequestAds)
    {
        // An AdMob app with no consent message published (Privacy & messaging) always ends up here.
        services.set_ads_state(AdsState::Unavailable);
        return;
    }
    if (ATTrackingManager.trackingAuthorizationStatus == ATTrackingManagerAuthorizationStatusNotDetermined)
    {
        services.set_ads_state(AdsState::NeedsTracking);
    }
    else
    {
        start_sdk(services);
    }
}

// Shows the consent form if this user needs one, then continues with after_consent.
void present_consent_form(Services* services_pointer)
{
    [UMPConsentForm
        loadAndPresentIfRequiredFromViewController:services_top_view_controller()
                                 completionHandler:^(NSError* form_error) {
                                   if (form_error)
                                   {
                                       NSLog(@"[gamic] consent form: %@", form_error.localizedDescription);
                                   }
                                   dispatch_async(dispatch_get_main_queue(), ^{
                                     after_consent(*services_pointer);
                                   });
                                 }];
}
} // namespace

void admob_start(Services& services)
{
    Services* services_pointer = &services;
    UMPConsentInformation* consent = UMPConsentInformation.sharedInstance;
    [consent requestConsentInfoUpdateWithParameters:[[UMPRequestParameters alloc] init]
                                  completionHandler:^(NSError* error) {
                                    if (error)
                                    {
                                        NSLog(@"[gamic] consent: %@", error.localizedDescription);
                                    }
                                    dispatch_async(dispatch_get_main_queue(), ^{
                                      present_consent_form(services_pointer);
                                    });
                                  }];
}

void admob_request_tracking(Services& services)
{
    Services* services_pointer = &services;
    [ATTrackingManager
        requestTrackingAuthorizationWithCompletionHandler:^(ATTrackingManagerAuthorizationStatus) {
          dispatch_async(dispatch_get_main_queue(), ^{
            if (UMPConsentInformation.sharedInstance.canRequestAds)
            {
                start_sdk(*services_pointer);
            }
            else
            {
                services_pointer->set_ads_state(AdsState::Unavailable);
            }
          });
        }];
}

void admob_privacy_show(Services& services)
{
    Services* services_pointer = &services;
    [UMPConsentForm
        presentPrivacyOptionsFormFromViewController:services_top_view_controller()
                                  completionHandler:^(NSError* error) {
                                    if (error)
                                    {
                                        NSLog(@"[gamic] privacy options: %@", error.localizedDescription);
                                    }
                                    dispatch_async(dispatch_get_main_queue(), ^{
                                      after_consent(*services_pointer);
                                    });
                                  }];
}

void admob_load(Services& services, uint32_t kind, const std::string& unit)
{
    GamicAdSlot* ad_slot = slot(services, kind);
    NSString* unit_id = [NSString stringWithUTF8String:unit.c_str()] ?: @"";
    Services* services_pointer = &services;
    auto done = ^(id ad, NSError* error) {
      dispatch_async(dispatch_get_main_queue(), ^{
        if (error || !ad)
        {
            NSLog(@"[gamic] ad load (%@): %@", unit_id, error.localizedDescription);
            services_pointer->set_ad_status(kind, AdStatus::Failed);
            return;
        }
        NSLog(@"[gamic] ads: loaded (%@)", unit_id);
        ad_slot.ad = ad;
        ((GADInterstitialAd*)ad).fullScreenContentDelegate = ad_slot; // both formats have the property
        services_pointer->set_ad_status(kind, AdStatus::Loaded);
      });
    };
    if (kind == 1)
    {
        [GADRewardedAd loadWithAdUnitID:unit_id
                                request:[GADRequest request]
                      completionHandler:^(GADRewardedAd* ad, NSError* error) {
                        done(ad, error);
                      }];
    }
    else
    {
        [GADInterstitialAd loadWithAdUnitID:unit_id
                                    request:[GADRequest request]
                          completionHandler:^(GADInterstitialAd* ad, NSError* error) {
                            done(ad, error);
                          }];
    }
}

void admob_show(Services& services, uint32_t kind)
{
    GamicAdSlot* ad_slot = slot(services, kind);
    UIViewController* top = services_top_view_controller();
    ad_slot.earned = NO;
    if (!ad_slot.ad)
    {
        services.set_ad_status(kind, AdStatus::None);
        services.set_ad_result(kind, AdResult::Closed);
        return;
    }
    if (kind == 1)
    {
        [(GADRewardedAd*)ad_slot.ad presentFromRootViewController:top
                                         userDidEarnRewardHandler:^{
                                           ad_slot.earned = YES;
                                         }];
    }
    else
    {
        [(GADInterstitialAd*)ad_slot.ad presentFromRootViewController:top];
    }
}

} // namespace gamic
