// Speech on Apple platforms: SFSpeechRecognizer fed by AVAudioEngine's microphone input, partial results on.
// Permissions are asked the first time (the app's Info.plist needs NSSpeechRecognitionUsageDescription and
// NSMicrophoneUsageDescription; the dev executable embeds cmake/DevInfo.plist). Results arrive on a private
// queue; the engine ends the utterance after a pause (speech_backend_finish -> endAudio -> the final result).
#include "voice/speech.h"

#include "core/log.h"

#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#import <Speech/Speech.h>

@interface GamicSpeechSession : NSObject
@property(nonatomic, strong) SFSpeechRecognizer* recognizer;
@property(nonatomic, strong) SFSpeechAudioBufferRecognitionRequest* request;
@property(nonatomic, strong) SFSpeechRecognitionTask* task;
@property(nonatomic, strong) AVAudioEngine* engine;
@property(nonatomic, strong) NSOperationQueue* queue;
@property(atomic, assign) BOOL cancelled;
@end
@implementation GamicSpeechSession
@end

namespace gamic {

namespace {

GamicSpeechSession* session_of(Speech& s)
{
    return (__bridge GamicSpeechSession*)s.backend;
}

void teardown(GamicSpeechSession* ss)
{
    ss.cancelled = YES;
    if (ss.engine.isRunning)
    {
        [ss.engine stop];
    }
    [ss.engine.inputNode removeTapOnBus:0];
    [ss.request endAudio];
    [ss.task cancel];
    ss.task = nil;
    ss.request = nil;
#if TARGET_OS_IOS
    [[AVAudioSession sharedInstance] setCategory:AVAudioSessionCategoryPlayback error:nil];
#endif
}

// Microphone + recogniser are authorised: start the audio engine and the recognition task.
void begin(Speech* sp, GamicSpeechSession* ss)
{
    if (ss.cancelled)
    {
        return;
    }
    NSError* err = nil;
#if TARGET_OS_IOS
    AVAudioSession* av = [AVAudioSession sharedInstance];
    [av setCategory:AVAudioSessionCategoryPlayAndRecord
               mode:AVAudioSessionModeDefault
            options:AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionMixWithOthers |
                    AVAudioSessionCategoryOptionAllowBluetooth
              error:&err];
    [av setActive:YES error:&err];
#endif
    ss.request = [[SFSpeechAudioBufferRecognitionRequest alloc] init];
    ss.request.shouldReportPartialResults = YES;
    ss.engine = [[AVAudioEngine alloc] init];
    AVAudioInputNode* input = ss.engine.inputNode;
    AVAudioFormat* format = [input outputFormatForBus:0];
    if (format.sampleRate <= 0)
    {
        sp->ended("no microphone input", true);
        return;
    }
    SFSpeechAudioBufferRecognitionRequest* req = ss.request;
    [input installTapOnBus:0
                bufferSize:1024
                    format:format
                     block:^(AVAudioPCMBuffer* buffer, AVAudioTime*) {
                       [req appendAudioPCMBuffer:buffer];
                     }];
    [ss.engine prepare];
    if (![ss.engine startAndReturnError:&err])
    {
        sp->ended(std::string("the microphone did not start: ") +
                      (err ? err.localizedDescription.UTF8String : "?"),
                  true);
        return;
    }
    ss.task = [ss.recognizer
        recognitionTaskWithRequest:req
                     resultHandler:^(SFSpeechRecognitionResult* result, NSError* error) {
                       if (ss.cancelled)
                       {
                           return;
                       }
                       if (result)
                       {
                           SpeechResult r;
                           r.final = result.isFinal;
                           for (SFTranscription* t in result.transcriptions)
                           {
                               if (r.alternatives.size() >= kMaxSpeechAlternatives)
                               {
                                   break;
                               }
                               r.alternatives.emplace_back(t.formattedString.UTF8String);
                           }
                           sp->push(std::move(r));
                       }
                       if (error || (result && result.isFinal))
                       {
                           teardown(ss);
                           if (error && !(result && result.isFinal))
                           {
                               sp->ended(error.code == 1110 ? "no-speech"
                                                            : error.localizedDescription.UTF8String);
                           }
                       }
                     }];
}

} // namespace

bool speech_backend_start(Speech& s, const std::string& lang, std::string& why)
{
    if (s.backend)
    {
        speech_backend_stop(s);
    }
    NSLocale* locale =
        lang.empty() ? [NSLocale currentLocale] : [NSLocale localeWithLocaleIdentifier:@(lang.c_str())];
    SFSpeechRecognizer* rec = [[SFSpeechRecognizer alloc] initWithLocale:locale];
    if (!rec)
    {
        why = "no speech recogniser for \"" + lang + "\"";
        return false;
    }
    if (!NSBundle.mainBundle.infoDictionary[@"NSSpeechRecognitionUsageDescription"] ||
        !NSBundle.mainBundle.infoDictionary[@"NSMicrophoneUsageDescription"])
    {
        why = "the app's Info.plist lacks NSSpeechRecognitionUsageDescription / NSMicrophoneUsageDescription";
        return false;
    }
    const SFSpeechRecognizerAuthorizationStatus st = [SFSpeechRecognizer authorizationStatus];
    if (st == SFSpeechRecognizerAuthorizationStatusDenied ||
        st == SFSpeechRecognizerAuthorizationStatusRestricted)
    {
        why = "not-allowed (speech recognition is off for this app in Settings > Privacy)";
        return false;
    }
    GamicSpeechSession* ss = [[GamicSpeechSession alloc] init];
    ss.recognizer = rec;
    ss.queue = [[NSOperationQueue alloc] init];
    ss.queue.maxConcurrentOperationCount = 1;
    rec.queue = ss.queue; // results off the main thread: the engine does not run the main dispatch queue
    s.backend = (__bridge_retained void*)ss;
    Speech* sp = &s;
    auto with_mic = ^{
#if TARGET_OS_IOS
      [[AVAudioSession sharedInstance] requestRecordPermission:^(BOOL granted) {
        if (granted)
            begin(sp, ss);
        else if (!ss.cancelled)
            sp->ended("not-allowed (microphone)", true);
      }];
#else
      const AVAuthorizationStatus mic = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
      if (mic == AVAuthorizationStatusAuthorized)
          begin(sp, ss);
      else if (mic == AVAuthorizationStatusNotDetermined)
          [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                                   completionHandler:^(BOOL granted) {
                                     if (granted)
                                         begin(sp, ss);
                                     else if (!ss.cancelled)
                                         sp->ended("not-allowed (microphone)", true);
                                   }];
      else
          sp->ended("not-allowed (microphone access is off for this app in Settings > Privacy)", true);
#endif
    };
    if (st == SFSpeechRecognizerAuthorizationStatusAuthorized)
    {
        with_mic();
    }
    else
    {
        [SFSpeechRecognizer requestAuthorization:^(SFSpeechRecognizerAuthorizationStatus now) {
          if (now == SFSpeechRecognizerAuthorizationStatusAuthorized)
          {
              with_mic();
          }
          else if (!ss.cancelled)
          {
              sp->ended("not-allowed (speech recognition)", true);
          }
        }];
    }
    return true;
}

void speech_backend_stop(Speech& s)
{
    if (!s.backend)
    {
        return;
    }
    GamicSpeechSession* ss = (__bridge_transfer GamicSpeechSession*)s.backend;
    s.backend = nullptr;
    teardown(ss);
}

void speech_backend_finish(Speech& s)
{
    if (GamicSpeechSession* ss = session_of(s))
    {
        if (ss.engine.isRunning)
        {
            [ss.engine stop];
        }
        [ss.engine.inputNode removeTapOnBus:0];
        [ss.request endAudio]; // the recogniser delivers its final result, then the session ends
    }
}

void speech_backend_poll(Speech&)
{}

} // namespace gamic
