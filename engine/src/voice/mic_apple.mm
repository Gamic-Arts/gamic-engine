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

void start(MicMeter* meter, GamicMicSession* session)
{
    if (session.cancelled)
    {
        return;
    }
#if TARGET_OS_IOS
    AVAudioSession* audio_session = [AVAudioSession sharedInstance];
    [audio_session
        setCategory:AVAudioSessionCategoryPlayAndRecord
               mode:AVAudioSessionModeDefault
            options:AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionMixWithOthers |
                    AVAudioSessionCategoryOptionAllowBluetooth
              error:nil];
    [audio_session setActive:YES error:nil];
#endif
    session.engine = [[AVAudioEngine alloc] init];
    AVAudioInputNode* input = session.engine.inputNode;
    AVAudioFormat* format = [input outputFormatForBus:0];
    if (format.sampleRate <= 0)
    {
        meter->failed();
        return;
    }
    [input installTapOnBus:0
                bufferSize:1024
                    format:format
                     block:^(AVAudioPCMBuffer* buffer, AVAudioTime*) {
                       if (session.cancelled || !buffer.floatChannelData)
                       {
                           return;
                       }
                       float peak = 0;
                       const float* samples = buffer.floatChannelData[0];
                       for (AVAudioFrameCount i = 0; i < buffer.frameLength; ++i)
                       {
                           peak = std::max(peak, std::fabs(samples[i]));
                       }
                       meter->set_level(std::min(1.0f, peak));
                     }];
    [session.engine prepare];
    if (![session.engine startAndReturnError:nil])
    {
        meter->failed();
    }
}

} // namespace

bool mic_backend_open(MicMeter& meter)
{
    if (!NSBundle.mainBundle.infoDictionary[@"NSMicrophoneUsageDescription"])
    {
        return false;
    }
    GamicMicSession* session = [[GamicMicSession alloc] init];
    meter.backend = (__bridge_retained void*)session;
    MicMeter* meter_pointer = &meter;
#if TARGET_OS_IOS
    [[AVAudioSession sharedInstance] requestRecordPermission:^(BOOL granted) {
      if (granted)
      {
          start(meter_pointer, session);
      }
      else if (!session.cancelled)
      {
          meter_pointer->failed();
      }
    }];
#else
    const AVAuthorizationStatus status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if (status == AVAuthorizationStatusAuthorized)
    {
        start(meter_pointer, session);
    }
    else if (status == AVAuthorizationStatusNotDetermined)
    {
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                                 completionHandler:^(BOOL granted) {
                                   if (granted)
                                   {
                                       start(meter_pointer, session);
                                   }
                                   else if (!session.cancelled)
                                   {
                                       meter_pointer->failed();
                                   }
                                 }];
    }
    else
    {
        mic_backend_close(meter);
        return false;
    }
#endif
    return true;
}

void mic_backend_close(MicMeter& meter)
{
    if (!meter.backend)
    {
        return;
    }
    GamicMicSession* session = (__bridge_transfer GamicMicSession*)meter.backend;
    meter.backend = nullptr;
    session.cancelled = YES;
    if (session.engine.isRunning)
    {
        [session.engine stop];
    }
    [session.engine.inputNode removeTapOnBus:0];
}

void mic_backend_poll(MicMeter&)
{}

} // namespace gamic
