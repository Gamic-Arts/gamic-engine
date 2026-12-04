// iOS platform services (platform/services.h): Game Center (GameKit), iCloud key-value storage
// (NSUbiquitousKeyValueStore; the app needs the ubiquity-kvstore entitlement, GAMIC_IOS_ICLOUD_KV), local
// notifications (UserNotifications), files an earlier version left in Application Support, and ads through
// services_admob.mm when the game supplies Google's SDK. Completion handlers hop to the main queue before
// touching the Services state (the game reads it there).
#include "platform/services.h"
#include "platform/services_admob.h"

#import <Foundation/Foundation.h>
#import <GameKit/GameKit.h>
#import <UIKit/UIKit.h>
#import <UserNotifications/UserNotifications.h>

namespace gamic {
UIViewController* services_top_view_controller();
}

@interface GamicGCDismisser : NSObject <GKGameCenterControllerDelegate>
@end
@implementation GamicGCDismisser
- (void)gameCenterViewControllerDidFinish:(GKGameCenterViewController*)vc
{
    [vc dismissViewControllerAnimated:YES completion:nil];
}
@end

namespace gamic {

UIViewController* services_top_view_controller()
{
    UIWindow* key = nil;
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes)
    {
        if (![scene isKindOfClass:[UIWindowScene class]])
        {
            continue;
        }
        for (UIWindow* w in ((UIWindowScene*)scene).windows)
        {
            if (w.isKeyWindow)
            {
                key = w;
            }
        }
        if (!key)
        {
            key = ((UIWindowScene*)scene).windows.firstObject;
        }
    }
    UIViewController* top = key.rootViewController;
    while (top.presentedViewController)
    {
        top = top.presentedViewController;
    }
    return top;
}

namespace {
void on_main(void (^block)(void))
{
    dispatch_async(dispatch_get_main_queue(), block);
}

NSString* ns(const std::string& s)
{
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}

class AppleServices final : public ServicesBackend
{
  public:
    ~AppleServices() override
    {
        if (observer_)
        {
            [[NSNotificationCenter defaultCenter] removeObserver:observer_];
        }
    }

    void start(Services& s) override
    {
        Services* sp = &s;
        // iCloud: values changed on another device arrive later; read the store's copy now
        NSUbiquitousKeyValueStore* store = [NSUbiquitousKeyValueStore defaultStore];
        observer_ = [[NSNotificationCenter defaultCenter]
            addObserverForName:NSUbiquitousKeyValueStoreDidChangeExternallyNotification
                        object:store
                         queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification*) {
                      sp->cloud_changed();
                    }];
        [store synchronize];
        // a notification permission answered before
        [[UNUserNotificationCenter currentNotificationCenter]
            getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings* st) {
              const UNAuthorizationStatus a = st.authorizationStatus;
              on_main(^{
                if (sp->notify_permission() != NotifyPermission::NotAsked)
                {
                    return;
                }
                if (a == UNAuthorizationStatusAuthorized || a == UNAuthorizationStatusProvisional)
                {
                    sp->set_notify(NotifyPermission::Granted);
                }
                else if (a == UNAuthorizationStatusDenied)
                {
                    sp->set_notify(NotifyPermission::Denied);
                }
              });
            }];
    }

    // ---- ads (services_admob.mm, or unavailable) ----
#ifdef GAMIC_HAS_ADMOB
    void ads_start(Services& s) override { admob_start(s); }
    void ads_request_tracking(Services& s) override { admob_request_tracking(s); }
    void ads_privacy_show(Services& s) override { admob_privacy_show(s); }
    void ad_load(Services& s, uint32_t kind, const std::string& unit) override { admob_load(s, kind, unit); }
    void ad_show(Services& s, uint32_t kind) override { admob_show(s, kind); }
#else
    void ads_start(Services& s) override { s.set_ads_state(AdsState::Unavailable); }
    void ads_request_tracking(Services&) override {}
    void ads_privacy_show(Services&) override {}
    void ad_load(Services& s, uint32_t kind, const std::string&) override
    {
        s.set_ad_status(kind, AdStatus::Failed);
    }
    void ad_show(Services& s, uint32_t kind) override { s.set_ad_status(kind, AdStatus::None); }
#endif

    // ---- Game Center ----
    void gs_sign_in(Services& s) override
    {
        Services* sp = &s;
        GKLocalPlayer.localPlayer.authenticateHandler = ^(UIViewController* vc, NSError* err) {
          on_main(^{
            if (vc)
            {
                [services_top_view_controller() presentViewController:vc animated:YES completion:nil];
            }
            if (GKLocalPlayer.localPlayer.isAuthenticated)
            {
                sp->set_gs_state(GsState::SignedIn);
            }
            else if (!vc)
            {
                sp->set_gs_state(err && err.code == GKErrorNotSupported ? GsState::Unavailable
                                                                        : GsState::SignedOut);
            }
          });
        };
    }
    void gs_submit(const std::string& board, int64_t score) override
    {
        if (!GKLocalPlayer.localPlayer.isAuthenticated)
        {
            return;
        }
        [GKLeaderboard submitScore:(NSInteger)score
                           context:0
                            player:GKLocalPlayer.localPlayer
                    leaderboardIDs:@[ ns(board) ]
                 completionHandler:^(NSError* e) {
                   if (e)
                   {
                       NSLog(@"[gamic] Game Center score: %@", e.localizedDescription);
                   }
                 }];
    }
    void gs_unlock(const std::string& id) override
    {
        if (!GKLocalPlayer.localPlayer.isAuthenticated)
        {
            return;
        }
        GKAchievement* a = [[GKAchievement alloc] initWithIdentifier:ns(id)];
        a.percentComplete = 100;
        a.showsCompletionBanner = YES;
        [GKAchievement reportAchievements:@[ a ]
                    withCompletionHandler:^(NSError* e) {
                      if (e)
                      {
                          NSLog(@"[gamic] Game Center achievement: %@", e.localizedDescription);
                      }
                    }];
    }
    void gs_show(const std::string& board, uint32_t scope) override
    {
        if (!GKLocalPlayer.localPlayer.isAuthenticated)
        {
            return;
        }
        GKGameCenterViewController* vc =
            board.empty()
                ? [[GKGameCenterViewController alloc] initWithState:GKGameCenterViewControllerStateDashboard]
                : [[GKGameCenterViewController alloc]
                      initWithLeaderboardID:ns(board)
                                playerScope:GKLeaderboardPlayerScopeGlobal
                                  timeScope:scope == 1 ? GKLeaderboardTimeScopeToday
                                                       : GKLeaderboardTimeScopeAllTime];
        vc.gameCenterDelegate = dismisser_;
        [services_top_view_controller() presentViewController:vc animated:YES completion:nil];
    }

    // ---- iCloud key-value ----
    bool cloud_set(const std::string& key, const std::string& value) override
    {
        [[NSUbiquitousKeyValueStore defaultStore] setData:[NSData dataWithBytes:value.data()
                                                                         length:value.size()]
                                                   forKey:ns(key)];
        return true;
    }
    bool cloud_get(const std::string& key, std::string& out) override
    {
        NSData* d = [[NSUbiquitousKeyValueStore defaultStore] dataForKey:ns(key)];
        if (!d)
        {
            return false;
        }
        out.assign(static_cast<const char*>(d.bytes), d.length);
        return true;
    }

    // ---- notifications ----
    void notify_request(Services& s) override
    {
        Services* sp = &s;
        [[UNUserNotificationCenter currentNotificationCenter]
            requestAuthorizationWithOptions:(UNAuthorizationOptionAlert | UNAuthorizationOptionSound)
                          completionHandler:^(BOOL granted, NSError*) {
                            on_main(^{
                              sp->set_notify(granted ? NotifyPermission::Granted : NotifyPermission::Denied);
                            });
                          }];
    }
    void notify_schedule(const std::string& id, const std::string& title, const std::string& body,
                         int32_t date, int32_t hhmm) override
    {
        UNMutableNotificationContent* c = [[UNMutableNotificationContent alloc] init];
        c.title = ns(title);
        c.body = ns(body);
        c.sound = [UNNotificationSound defaultSound];
        NSDateComponents* when = [[NSDateComponents alloc] init];
        when.year = date / 10000, when.month = (date / 100) % 100, when.day = date % 100;
        when.hour = hhmm / 100, when.minute = hhmm % 100;
        UNCalendarNotificationTrigger* t =
            [UNCalendarNotificationTrigger triggerWithDateMatchingComponents:when repeats:NO];
        UNNotificationRequest* r = [UNNotificationRequest requestWithIdentifier:ns(id) content:c trigger:t];
        [[UNUserNotificationCenter currentNotificationCenter]
            addNotificationRequest:r
             withCompletionHandler:^(NSError* e) {
               if (e)
               {
                   NSLog(@"[gamic] notification: %@", e.localizedDescription);
               }
             }];
    }
    void notify_cancel(const std::string& prefix) override
    {
        NSString* p = ns(prefix);
        UNUserNotificationCenter* center = [UNUserNotificationCenter currentNotificationCenter];
        [center getPendingNotificationRequestsWithCompletionHandler:^(NSArray<UNNotificationRequest*>* reqs) {
          NSMutableArray<NSString*>* ids = [NSMutableArray array];
          for (UNNotificationRequest* r in reqs)
          {
              if ([r.identifier hasPrefix:p])
              {
                  [ids addObject:r.identifier];
              }
          }
          [center removePendingNotificationRequestsWithIdentifiers:ids];
        }];
    }

    // ---- an earlier version's files (Application Support) ----
    bool read_app_file(const std::string& name, std::string& out) override
    {
        NSURL* dir = [[NSFileManager defaultManager] URLsForDirectory:NSApplicationSupportDirectory
                                                            inDomains:NSUserDomainMask]
                         .firstObject;
        NSData* d = dir ? [NSData dataWithContentsOfURL:[dir URLByAppendingPathComponent:ns(name)]] : nil;
        if (!d)
        {
            return false;
        }
        out.assign(static_cast<const char*>(d.bytes), d.length);
        return true;
    }

  private:
    id observer_ = nil;
    GamicGCDismisser* dismisser_ = [[GamicGCDismisser alloc] init];
};
} // namespace

std::unique_ptr<ServicesBackend> make_services_backend()
{
    return std::make_unique<AppleServices>();
}

} // namespace gamic
