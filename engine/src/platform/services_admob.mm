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

GamicAdSlot* slot(Services& s, uint32_t kind)
{
    if (!g_slots[kind])
    {
        g_slots[kind] = [[GamicAdSlot alloc] init];
        g_slots[kind].kind = kind;
    }
    g_slots[kind].services = &s;
    return g_slots[kind];
}

void start_sdk(Services& s)
{
    if (g_started)
    {
        s.set_ads_state(AdsState::Ready);
        return;
    }
    g_started = true;
    Services* sp = &s;
    [GADMobileAds.sharedInstance startWithCompletionHandler:^(GADInitializationStatus*) {
      NSLog(@"[gamic] ads: the SDK started");
      dispatch_async(dispatch_get_main_queue(), ^{
        sp->set_ads_state(AdsState::Ready);
      });
    }];
}

// after consent: the tracking prompt (once the game asks), else the SDK
void after_consent(Services& s)
{
    UMPConsentInformation* ci = UMPConsentInformation.sharedInstance;
    s.set_privacy_required(ci.privacyOptionsRequirementStatus == UMPPrivacyOptionsRequirementStatusRequired);
    NSLog(@"[gamic] ads: consent status %ld, can request ads: %@", (long)ci.consentStatus,
          ci.canRequestAds ? @"yes" : @"no");
    if (!ci.canRequestAds)
    {
        // (an AdMob app with no consent message published (Privacy & messaging) never gets here with yes)
        s.set_ads_state(AdsState::Unavailable);
        return;
    }
    if (ATTrackingManager.trackingAuthorizationStatus == ATTrackingManagerAuthorizationStatusNotDetermined)
    {
        s.set_ads_state(AdsState::NeedsTracking);
    }
    else
    {
        start_sdk(s);
    }
}
} // namespace

void admob_start(Services& s)
{
    Services* sp = &s;
    UMPConsentInformation* ci = UMPConsentInformation.sharedInstance;
    [ci requestConsentInfoUpdateWithParameters:[[UMPRequestParameters alloc] init]
                             completionHandler:^(NSError* e) {
                               if (e)
                               {
                                   NSLog(@"[gamic] consent: %@", e.localizedDescription);
                               }
                               dispatch_async(dispatch_get_main_queue(), ^{
                                 [UMPConsentForm
                                     loadAndPresentIfRequiredFromViewController:services_top_view_controller()
                                                              completionHandler:^(NSError* fe) {
                                                                if (fe)
                                                                {
                                                                    NSLog(@"[gamic] consent form: %@",
                                                                          fe.localizedDescription);
                                                                }
                                                                dispatch_async(dispatch_get_main_queue(), ^{
                                                                  after_consent(*sp);
                                                                });
                                                              }];
                               });
                             }];
}

void admob_request_tracking(Services& s)
{
    Services* sp = &s;
    [ATTrackingManager
        requestTrackingAuthorizationWithCompletionHandler:^(ATTrackingManagerAuthorizationStatus) {
          dispatch_async(dispatch_get_main_queue(), ^{
            if (UMPConsentInformation.sharedInstance.canRequestAds)
            {
                start_sdk(*sp);
            }
            else
            {
                sp->set_ads_state(AdsState::Unavailable);
            }
          });
        }];
}

void admob_privacy_show(Services& s)
{
    Services* sp = &s;
    [UMPConsentForm
        presentPrivacyOptionsFormFromViewController:services_top_view_controller()
                                  completionHandler:^(NSError* e) {
                                    if (e)
                                    {
                                        NSLog(@"[gamic] privacy options: %@", e.localizedDescription);
                                    }
                                    dispatch_async(dispatch_get_main_queue(), ^{
                                      after_consent(*sp);
                                    });
                                  }];
}

void admob_load(Services& s, uint32_t kind, const std::string& unit)
{
    GamicAdSlot* sl = slot(s, kind);
    NSString* u = [NSString stringWithUTF8String:unit.c_str()] ?: @"";
    Services* sp = &s;
    auto done = ^(id ad, NSError* e) {
      dispatch_async(dispatch_get_main_queue(), ^{
        if (e || !ad)
        {
            NSLog(@"[gamic] ad load (%@): %@", u, e.localizedDescription);
            sp->set_ad_status(kind, AdStatus::Failed);
            return;
        }
        NSLog(@"[gamic] ads: loaded (%@)", u);
        sl.ad = ad;
        ((GADInterstitialAd*)ad).fullScreenContentDelegate = sl; // both formats have the property
        sp->set_ad_status(kind, AdStatus::Loaded);
      });
    };
    if (kind == 1)
    {
        [GADRewardedAd loadWithAdUnitID:u
                                request:[GADRequest request]
                      completionHandler:^(GADRewardedAd* ad, NSError* e) {
                        done(ad, e);
                      }];
    }
    else
    {
        [GADInterstitialAd loadWithAdUnitID:u
                                    request:[GADRequest request]
                          completionHandler:^(GADInterstitialAd* ad, NSError* e) {
                            done(ad, e);
                          }];
    }
}

void admob_show(Services& s, uint32_t kind)
{
    GamicAdSlot* sl = slot(s, kind);
    UIViewController* top = services_top_view_controller();
    sl.earned = NO;
    if (!sl.ad)
    {
        s.set_ad_status(kind, AdStatus::None);
        s.set_ad_result(kind, AdResult::Closed);
        return;
    }
    if (kind == 1)
    {
        [(GADRewardedAd*)sl.ad presentFromRootViewController:top
                                    userDidEarnRewardHandler:^{
                                      sl.earned = YES;
                                    }];
    }
    else
    {
        [(GADInterstitialAd*)sl.ad presentFromRootViewController:top];
    }
}

} // namespace gamic
