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

GamicSpeechSession* session_of(Speech& speech)
{
    return (__bridge GamicSpeechSession*)speech.backend;
}

void teardown(GamicSpeechSession* session)
{
    session.cancelled = YES;
    if (session.engine.isRunning)
    {
        [session.engine stop];
    }
    [session.engine.inputNode removeTapOnBus:0];
    [session.request endAudio];
    [session.task cancel];
    session.task = nil;
    session.request = nil;
#if TARGET_OS_IOS
    [[AVAudioSession sharedInstance] setCategory:AVAudioSessionCategoryPlayback error:nil];
#endif
}

// Microphone + recogniser are authorised: start the audio engine and the recognition task.
void begin(Speech* speech, GamicSpeechSession* session)
{
    if (session.cancelled)
    {
        return;
    }
    NSError* audio_error = nil;
#if TARGET_OS_IOS
    AVAudioSession* audio_session = [AVAudioSession sharedInstance];
    [audio_session
        setCategory:AVAudioSessionCategoryPlayAndRecord
               mode:AVAudioSessionModeDefault
            options:AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionMixWithOthers |
                    AVAudioSessionCategoryOptionAllowBluetooth
              error:&audio_error];
    [audio_session setActive:YES error:&audio_error];
#endif
    session.request = [[SFSpeechAudioBufferRecognitionRequest alloc] init];
    session.request.shouldReportPartialResults = YES;
    session.engine = [[AVAudioEngine alloc] init];
    AVAudioInputNode* input = session.engine.inputNode;
    AVAudioFormat* format = [input outputFormatForBus:0];
    if (format.sampleRate <= 0)
    {
        speech->ended("no microphone input", true);
        return;
    }
    SFSpeechAudioBufferRecognitionRequest* req = session.request;
    [input installTapOnBus:0
                bufferSize:1024
                    format:format
                     block:^(AVAudioPCMBuffer* buffer, AVAudioTime*) {
                       [req appendAudioPCMBuffer:buffer];
                     }];
    [session.engine prepare];
    if (![session.engine startAndReturnError:&audio_error])
    {
        speech->ended(std::string("the microphone did not start: ") +
                          (audio_error ? audio_error.localizedDescription.UTF8String : "?"),
                      true);
        return;
    }
    session.task = [session.recognizer
        recognitionTaskWithRequest:req
                     resultHandler:^(SFSpeechRecognitionResult* result, NSError* error) {
                       if (session.cancelled)
                       {
                           return;
                       }
                       if (result)
                       {
                           SpeechResult heard;
                           heard.final = result.isFinal;
                           for (SFTranscription* t in result.transcriptions)
                           {
                               if (heard.alternatives.size() >= kMaxSpeechAlternatives)
                               {
                                   break;
                               }
                               heard.alternatives.emplace_back(t.formattedString.UTF8String);
                           }
                           speech->push(std::move(heard));
                       }
                       if (error || (result && result.isFinal))
                       {
                           teardown(session);
                           if (error && !(result && result.isFinal))
                           {
                               speech->ended(error.code == 1110 ? "no-speech"
                                                                : error.localizedDescription.UTF8String);
                           }
                       }
                     }];
}

// Once speech recognition is allowed: asks for the microphone (if not answered yet), then begins listening.
void ask_microphone_then_begin(Speech* speech_pointer, GamicSpeechSession* session)
{
    // clang-format off
#if TARGET_OS_IOS
    [[AVAudioSession sharedInstance] requestRecordPermission:^(BOOL granted) {
      if (granted)
      {
          begin(speech_pointer, session);
      }
      else if (!session.cancelled)
      {
          speech_pointer->ended("not-allowed (microphone)", true);
      }
    }];
#else
    const AVAuthorizationStatus mic = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if (mic == AVAuthorizationStatusAuthorized)
    {
        begin(speech_pointer, session);
    }
    else if (mic == AVAuthorizationStatusNotDetermined)
    {
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) {
          if (granted)
          {
              begin(speech_pointer, session);
          }
          else if (!session.cancelled)
          {
              speech_pointer->ended("not-allowed (microphone)", true);
          }
        }];
    }
    else
    {
        speech_pointer->ended("not-allowed (microphone access is off for this app in Settings > Privacy)", true);
    }
#endif
    // clang-format on
}

// The recognizer for lang ("" for the device's language), or nil with why set when this app can't use one.
SFSpeechRecognizer* usable_recognizer(const std::string& lang, std::string& why)
{
    NSLocale* locale =
        lang.empty() ? [NSLocale currentLocale] : [NSLocale localeWithLocaleIdentifier:@(lang.c_str())];
    SFSpeechRecognizer* recognizer = [[SFSpeechRecognizer alloc] initWithLocale:locale];
    if (!recognizer)
    {
        why = "no speech recogniser for \"" + lang + "\"";
        return nil;
    }
    if (!NSBundle.mainBundle.infoDictionary[@"NSSpeechRecognitionUsageDescription"] ||
        !NSBundle.mainBundle.infoDictionary[@"NSMicrophoneUsageDescription"])
    {
        why = "the app's Info.plist lacks NSSpeechRecognitionUsageDescription / NSMicrophoneUsageDescription";
        return nil;
    }
    const SFSpeechRecognizerAuthorizationStatus status = [SFSpeechRecognizer authorizationStatus];
    if (status == SFSpeechRecognizerAuthorizationStatusDenied ||
        status == SFSpeechRecognizerAuthorizationStatusRestricted)
    {
        why = "not-allowed (speech recognition is off for this app in Settings > Privacy)";
        return nil;
    }
    return recognizer;
}

} // namespace

bool speech_backend_start(Speech& speech, const std::string& lang, std::string& why)
{
    if (speech.backend)
    {
        speech_backend_stop(speech);
    }
    SFSpeechRecognizer* recognizer = usable_recognizer(lang, why);
    if (!recognizer)
    {
        return false;
    }
    const SFSpeechRecognizerAuthorizationStatus status = [SFSpeechRecognizer authorizationStatus];
    GamicSpeechSession* session = [[GamicSpeechSession alloc] init];
    session.recognizer = recognizer;
    session.queue = [[NSOperationQueue alloc] init];
    session.queue.maxConcurrentOperationCount = 1;
    recognizer.queue =
        session.queue; // results off the main thread: the engine does not run the main dispatch queue
    speech.backend = (__bridge_retained void*)session;
    Speech* speech_pointer = &speech;
    auto with_mic = ^{
      ask_microphone_then_begin(speech_pointer, session);
    };
    if (status == SFSpeechRecognizerAuthorizationStatusAuthorized)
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
          else if (!session.cancelled)
          {
              speech_pointer->ended("not-allowed (speech recognition)", true);
          }
        }];
    }
    return true;
}

void speech_backend_stop(Speech& speech)
{
    if (!speech.backend)
    {
        return;
    }
    GamicSpeechSession* session = (__bridge_transfer GamicSpeechSession*)speech.backend;
    speech.backend = nullptr;
    teardown(session);
}

void speech_backend_finish(Speech& speech)
{
    if (GamicSpeechSession* session = session_of(speech))
    {
        if (session.engine.isRunning)
        {
            [session.engine stop];
        }
        [session.engine.inputNode removeTapOnBus:0];
        [session.request endAudio]; // the recogniser delivers its final result, then the session ends
    }
}

void speech_backend_poll(Speech&)
{}

} // namespace gamic
