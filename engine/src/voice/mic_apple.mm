// Microphone loudness on Apple platforms: an AVAudioEngine input tap measuring each buffer's peak amplitude.
// The first open asks for microphone access (Info.plist NSMicrophoneUsageDescription; the dev executable
// embeds cmake/DevInfo.plist); a refusal closes the meter (level -1).
#include "voice/mic.h"

#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <cmath>

@interface GamicMicSession : NSObject
@property(nonatomic, strong) AVAudioEngine* engine;
@property(atomic, assign) BOOL cancelled;
@end
@implementation GamicMicSession
@end

namespace gamic {

namespace {

void start(MicMeter* m, GamicMicSession* ms)
{
    if (ms.cancelled)
    {
        return;
    }
#if TARGET_OS_IOS
    AVAudioSession* av = [AVAudioSession sharedInstance];
    [av setCategory:AVAudioSessionCategoryPlayAndRecord
               mode:AVAudioSessionModeDefault
            options:AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionMixWithOthers |
                    AVAudioSessionCategoryOptionAllowBluetooth
              error:nil];
    [av setActive:YES error:nil];
#endif
    ms.engine = [[AVAudioEngine alloc] init];
    AVAudioInputNode* input = ms.engine.inputNode;
    AVAudioFormat* format = [input outputFormatForBus:0];
    if (format.sampleRate <= 0)
    {
        m->failed();
        return;
    }
    [input installTapOnBus:0
                bufferSize:1024
                    format:format
                     block:^(AVAudioPCMBuffer* buffer, AVAudioTime*) {
                       if (ms.cancelled || !buffer.floatChannelData)
                       {
                           return;
                       }
                       float peak = 0;
                       const float* s = buffer.floatChannelData[0];
                       for (AVAudioFrameCount i = 0; i < buffer.frameLength; ++i)
                       {
                           peak = std::max(peak, std::fabs(s[i]));
                       }
                       m->set_level(std::min(1.0f, peak));
                     }];
    [ms.engine prepare];
    if (![ms.engine startAndReturnError:nil])
    {
        m->failed();
    }
}

} // namespace

bool mic_backend_open(MicMeter& m)
{
    if (!NSBundle.mainBundle.infoDictionary[@"NSMicrophoneUsageDescription"])
    {
        return false;
    }
    GamicMicSession* ms = [[GamicMicSession alloc] init];
    m.backend = (__bridge_retained void*)ms;
    MicMeter* mp = &m;
#if TARGET_OS_IOS
    [[AVAudioSession sharedInstance] requestRecordPermission:^(BOOL granted) {
      if (granted)
      {
          start(mp, ms);
      }
      else if (!ms.cancelled)
      {
          mp->failed();
      }
    }];
#else
    const AVAuthorizationStatus st = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if (st == AVAuthorizationStatusAuthorized)
    {
        start(mp, ms);
    }
    else if (st == AVAuthorizationStatusNotDetermined)
    {
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                                 completionHandler:^(BOOL granted) {
                                   if (granted)
                                   {
                                       start(mp, ms);
                                   }
                                   else if (!ms.cancelled)
                                   {
                                       mp->failed();
                                   }
                                 }];
    }
    else
    {
        mic_backend_close(m);
        return false;
    }
#endif
    return true;
}

void mic_backend_close(MicMeter& m)
{
    if (!m.backend)
    {
        return;
    }
    GamicMicSession* ms = (__bridge_transfer GamicMicSession*)m.backend;
    m.backend = nullptr;
    ms.cancelled = YES;
    if (ms.engine.isRunning)
    {
        [ms.engine stop];
    }
    [ms.engine.inputNode removeTapOnBus:0];
}

void mic_backend_poll(MicMeter&)
{}

} // namespace gamic
