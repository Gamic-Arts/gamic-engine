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
- (void)gameCenterViewControllerDidFinish:(GKGameCenterViewController*)controller
{
    [controller dismissViewControllerAnimated:YES completion:nil];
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
        for (UIWindow* window in ((UIWindowScene*)scene).windows)
        {
            if (window.isKeyWindow)
            {
                key = window;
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

NSString* ns(const std::string& text)
{
    return [NSString stringWithUTF8String:text.c_str()] ?: @"";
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

    void start(Services& services) override
    {
        Services* services_pointer = &services;
        // iCloud: values changed on another device arrive later; read the store's copy now
        NSUbiquitousKeyValueStore* store = [NSUbiquitousKeyValueStore defaultStore];
        observer_ = [[NSNotificationCenter defaultCenter]
            addObserverForName:NSUbiquitousKeyValueStoreDidChangeExternallyNotification
                        object:store
                         queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification*) {
                      services_pointer->cloud_changed();
                    }];
        [store synchronize];
        // a notification permission answered before
        [[UNUserNotificationCenter currentNotificationCenter]
            getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings* settings) {
              const UNAuthorizationStatus status = settings.authorizationStatus;
              on_main(^{
                if (services_pointer->notify_permission() != NotifyPermission::NotAsked)
                {
                    return;
                }
                if (status == UNAuthorizationStatusAuthorized || status == UNAuthorizationStatusProvisional)
                {
                    services_pointer->set_notify(NotifyPermission::Granted);
                }
                else if (status == UNAuthorizationStatusDenied)
                {
                    services_pointer->set_notify(NotifyPermission::Denied);
                }
              });
            }];
    }

    // ---- ads (services_admob.mm, or unavailable) ----
#ifdef GAMIC_HAS_ADMOB
    void ads_start(Services& services) override { admob_start(services); }
    void ads_request_tracking(Services& services) override { admob_request_tracking(services); }
    void ads_privacy_show(Services& services) override { admob_privacy_show(services); }
    void ad_load(Services& services, uint32_t kind, const std::string& unit) override
    {
        admob_load(services, kind, unit);
    }
    void ad_show(Services& services, uint32_t kind) override { admob_show(services, kind); }
#else
    void ads_start(Services& services) override { services.set_ads_state(AdsState::Unavailable); }
    void ads_request_tracking(Services&) override {}
    void ads_privacy_show(Services&) override {}
    void ad_load(Services& services, uint32_t kind, const std::string&) override
    {
        services.set_ad_status(kind, AdStatus::Failed);
    }
    void ad_show(Services& services, uint32_t kind) override { services.set_ad_status(kind, AdStatus::None); }
#endif

    // ---- Game Center ----
    void gs_sign_in(Services& services) override
    {
        Services* services_pointer = &services;
        GKLocalPlayer.localPlayer.authenticateHandler = ^(UIViewController* sign_in, NSError* error) {
          on_main(^{
            if (sign_in)
            {
                [services_top_view_controller() presentViewController:sign_in animated:YES completion:nil];
            }
            if (GKLocalPlayer.localPlayer.isAuthenticated)
            {
                services_pointer->set_gs_state(GsState::SignedIn);
            }
            else if (!sign_in)
            {
                const bool unsupported = error && error.code == GKErrorNotSupported;
                services_pointer->set_gs_state(unsupported ? GsState::Unavailable : GsState::SignedOut);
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
                 completionHandler:^(NSError* error) {
                   if (error)
                   {
                       NSLog(@"[gamic] Game Center score: %@", error.localizedDescription);
                   }
                 }];
    }
    void gs_unlock(const std::string& id) override
    {
        if (!GKLocalPlayer.localPlayer.isAuthenticated)
        {
            return;
        }
        GKAchievement* achievement = [[GKAchievement alloc] initWithIdentifier:ns(id)];
        achievement.percentComplete = 100;
        achievement.showsCompletionBanner = YES;
        [GKAchievement reportAchievements:@[ achievement ]
                    withCompletionHandler:^(NSError* error) {
                      if (error)
                      {
                          NSLog(@"[gamic] Game Center achievement: %@", error.localizedDescription);
                      }
                    }];
    }
    void gs_show(const std::string& board, uint32_t scope) override
    {
        if (!GKLocalPlayer.localPlayer.isAuthenticated)
        {
            return;
        }
        GKGameCenterViewController* screen = nil;
        if (board.empty())
        {
            screen =
                [[GKGameCenterViewController alloc] initWithState:GKGameCenterViewControllerStateDashboard];
        }
        else
        {
            const GKLeaderboardTimeScope time_scope =
                scope == 1 ? GKLeaderboardTimeScopeToday : GKLeaderboardTimeScopeAllTime;
            screen = [[GKGameCenterViewController alloc] initWithLeaderboardID:ns(board)
                                                                   playerScope:GKLeaderboardPlayerScopeGlobal
                                                                     timeScope:time_scope];
        }
        screen.gameCenterDelegate = dismisser_;
        [services_top_view_controller() presentViewController:screen animated:YES completion:nil];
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
        NSData* data = [[NSUbiquitousKeyValueStore defaultStore] dataForKey:ns(key)];
        if (!data)
        {
            return false;
        }
        out.assign(static_cast<const char*>(data.bytes), data.length);
        return true;
    }

    // ---- notifications ----
    void notify_request(Services& services) override
    {
        Services* services_pointer = &services;
        [[UNUserNotificationCenter currentNotificationCenter]
            requestAuthorizationWithOptions:(UNAuthorizationOptionAlert | UNAuthorizationOptionSound)
                          completionHandler:^(BOOL granted, NSError*) {
                            on_main(^{
                              services_pointer->set_notify(granted ? NotifyPermission::Granted
                                                                   : NotifyPermission::Denied);
                            });
                          }];
    }
    void notify_schedule(const std::string& id, const std::string& title, const std::string& body,
                         int32_t date, int32_t hhmm) override
    {
        UNMutableNotificationContent* content = [[UNMutableNotificationContent alloc] init];
        content.title = ns(title);
        content.body = ns(body);
        content.sound = [UNNotificationSound defaultSound];
        NSDateComponents* when = [[NSDateComponents alloc] init];
        when.year = date / 10000;
        when.month = (date / 100) % 100;
        when.day = date % 100;
        when.hour = hhmm / 100;
        when.minute = hhmm % 100;
        UNCalendarNotificationTrigger* trigger =
            [UNCalendarNotificationTrigger triggerWithDateMatchingComponents:when repeats:NO];
        UNNotificationRequest* request = [UNNotificationRequest requestWithIdentifier:ns(id)
                                                                              content:content
                                                                              trigger:trigger];
        [[UNUserNotificationCenter currentNotificationCenter]
            addNotificationRequest:request
             withCompletionHandler:^(NSError* error) {
               if (error)
               {
                   NSLog(@"[gamic] notification: %@", error.localizedDescription);
               }
             }];
    }
    void notify_cancel(const std::string& prefix) override
    {
        NSString* id_prefix = ns(prefix);
        UNUserNotificationCenter* center = [UNUserNotificationCenter currentNotificationCenter];
        [center
            getPendingNotificationRequestsWithCompletionHandler:^(NSArray<UNNotificationRequest*>* pending) {
              NSMutableArray<NSString*>* ids = [NSMutableArray array];
              for (UNNotificationRequest* request in pending)
              {
                  if ([request.identifier hasPrefix:id_prefix])
                  {
                      [ids addObject:request.identifier];
                  }
              }
              [center removePendingNotificationRequestsWithIdentifiers:ids];
            }];
    }

    // ---- an earlier version's files (Application Support) ----
    bool read_app_file(const std::string& name, std::string& out) override
    {
        NSURL* folder = [[NSFileManager defaultManager] URLsForDirectory:NSApplicationSupportDirectory
                                                               inDomains:NSUserDomainMask]
                            .firstObject;
        NSData* data =
            folder ? [NSData dataWithContentsOfURL:[folder URLByAppendingPathComponent:ns(name)]] : nil;
        if (!data)
        {
            return false;
        }
        out.assign(static_cast<const char*>(data.bytes), data.length);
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
