#import <AppKit/AppKit.h>
#import <AVFoundation/AVFoundation.h>
#import <Speech/Speech.h>
#include <cstdio>
#include <atomic>
#include <vector>
#include <algorithm>
#include <cmath>
#include <mutex>
#include "TealyWhisper.h"
#include "TealyNeuralVoice.h"
#if TEALY_NEURAL_TTS
#include "sherpa-c-api.h"
#endif

static void output(NSDictionary *value) {
    NSData *data = [NSJSONSerialization dataWithJSONObject:value options:0 error:nil];
    if (data) {
        fwrite(data.bytes, 1, data.length, stdout);
        fputc('\n', stdout);
        fflush(stdout);
    }
}
static NSString *modelPath() {
    return
        [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"ggml-tiny.en-q5_1.bin"];
}
static BOOL whisperAvailable() {
#if TEALY_WHISPER
    return [[NSFileManager defaultManager] fileExistsAtPath:modelPath()];
#else
    return NO;
#endif
}
static NSString *neuralPath() {
    return [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"Supertonic"];
}
static BOOL neuralAvailable() {
#if TEALY_NEURAL_TTS
    for (NSString *file in @[
             @"duration_predictor.int8.onnx", @"text_encoder.int8.onnx", @"vector_estimator.int8.onnx",
             @"vocoder.int8.onnx", @"tts.json", @"unicode_indexer.bin", @"voice.bin"
         ])
        if (![[NSFileManager defaultManager]
                fileExistsAtPath:[neuralPath() stringByAppendingPathComponent:file]])
            return NO;
    return YES;
#else
    return NO;
#endif
}
static NSString *spokenText(NSString *text) {
    NSMutableString *result = [text mutableCopy];
    NSRegularExpression *numbers =
        [NSRegularExpression regularExpressionWithPattern:@"[+-]?[0-9]+(?:\\.[0-9]+)?%?"
                                                  options:0
                                                    error:nil];
    NSNumberFormatter *words = [[NSNumberFormatter alloc] init];
    words.locale = [[NSLocale alloc] initWithLocaleIdentifier:@"en_US"];
    words.numberStyle = NSNumberFormatterSpellOutStyle;
    NSArray<NSTextCheckingResult *> *matches = [numbers matchesInString:result
                                                                options:0
                                                                  range:NSMakeRange(0, result.length)];
    for (NSTextCheckingResult *match in [matches reverseObjectEnumerator]) {
        NSString *number = [result substringWithRange:match.range];
        const BOOL percent = [number hasSuffix:@"%"];
        NSString *replacement = [words stringFromNumber:@(number.doubleValue)];
        if (replacement.length)
            [result replaceCharactersInRange:match.range
                                  withString:[NSString stringWithFormat:@" %@%@ ", replacement,
                                                                        percent ? @" percent" : @""]];
    }
    for (NSArray<NSString *> *pair in @[
             @[ @"\\bdB\\b", @"decibels" ], @[ @"\\bkHz\\b", @"kilohertz" ], @[ @"\\bHz\\b", @"hertz" ],
             @[ @"\\bms\\b", @"milliseconds" ]
         ]) {
        NSRegularExpression *unit =
            [NSRegularExpression regularExpressionWithPattern:pair[0]
                                                      options:NSRegularExpressionCaseInsensitive
                                                        error:nil];
        result = [[unit stringByReplacingMatchesInString:result
                                                 options:0
                                                   range:NSMakeRange(0, result.length)
                                            withTemplate:pair[1]] mutableCopy];
    }
    return result;
}

@interface TealySpeech : NSObject {
    std::vector<float> pcm;
    std::atomic<size_t> pcmCount;
    std::atomic<double> lastLoud;
    std::atomic<bool> heardSpeech;
    std::atomic<bool> captureFailed;
    std::atomic<bool> acceptingAudio;
    std::mutex captureLock;
    std::vector<float> spokenPCM;
    int speechSampleRate;
}
@property(nonatomic, strong) AVAudioEngine *engine;
@property(nonatomic, strong) AVAudioConverter *converter;
@property(nonatomic, strong) AVAudioPCMBuffer *converted;
@property(nonatomic, strong) SFSpeechRecognizer *recognizer;
@property(nonatomic, strong) SFSpeechAudioBufferRecognitionRequest *request;
@property(nonatomic, strong) SFSpeechRecognitionTask *task;
@property(nonatomic, strong) AVAudioPlayerNode *player;
@property(nonatomic, copy) NSString *transcript;
@property(nonatomic) BOOL finished;
@property(nonatomic) BOOL tapped;
@property(nonatomic) BOOL transcribing;
@property(nonatomic) BOOL recordingStarted;
@property(nonatomic) NSTimeInterval lastWord;
- (void)finish:(NSString *)error;
- (void)listen;
- (void)speak:(NSString *)text voice:(tea::NeuralVoice)voice outputFile:(NSString *)path;
- (void)transcribeFile:(NSString *)path;
@end
@implementation TealySpeech
- (void)stopCapture {
    acceptingAudio.store(false);
    [self.engine stop];
    if (self.tapped) {
        [self.engine.inputNode removeTapOnBus:0];
        self.tapped = NO;
    }
    [self.request endAudio];
    [self.task cancel];
}
- (void)finish:(NSString *)error {
    if (self.finished)
        return;
    self.finished = YES;
    [self stopCapture];
    [self.player stop];
    if (error.length)
        output(@{@"error" : error});
    else if (self.transcript.length)
        output(@{@"transcript" : self.transcript});
    else
        output(@{@"error" : @"I did not catch any words. Try Talk again, or type your request."});
    exit(error.length || !self.transcript.length ? 1 : 0);
}
- (void)runWhisper {
    if (self.finished || self.transcribing)
        return;
    self.transcribing = YES;
    [self stopCapture];
#if TEALY_WHISPER
    if (captureFailed.load()) {
        [self
            finish:@"The microphone audio could not be converted. Select another input and try again."];
        return;
    }
    size_t count = 0;
    {
        std::lock_guard<std::mutex> guard(captureLock);
        count = std::min(pcmCount.load(), pcm.size());
        pcm.resize(count);
    }
    if (count < 8000 || !heardSpeech.load()) {
        [self finish:
                  @"I did not hear a clear voice. Move closer to the microphone, or type your request."];
        return;
    }
    output(@{@"status" : @"transcribing"});
    const std::string model = [modelPath() fileSystemRepresentation];
    // CPU inference is isolated from the DAW process, with at most two worker
    // threads and a 40-second abort callback. Audio exists only in this memory.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      const auto reply = tea::transcribeWhisper(model.c_str(), self->pcm);
      dispatch_async(dispatch_get_main_queue(), ^{
        if (self.finished)
            return;
        if (!reply.error.empty()) {
            [self finish:[NSString stringWithUTF8String:reply.error.c_str()]];
            return;
        }
        NSString *text = [NSString stringWithUTF8String:reply.transcript.c_str()];
        text = [text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (text.length > 2000) {
            [self finish:@"That request was too long. Please use a shorter sentence."];
            return;
        }
        self.transcript = text;
        [self finish:nil];
      });
    });
    __weak TealySpeech *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
      if (!weakSelf.finished)
          [weakSelf finish:@"Offline transcription timed out. Try a shorter request, or type it."];
    });
#else
    [self finish:@"The local speech model is unavailable in this build. Type your request or reinstall "
                 @"the Intel build."];
#endif
}
- (void)startWhisperCapture {
    if (self.finished)
        return;
    if (!whisperAvailable()) {
        [self finish:@"The bundled local speech model is missing. Reinstall this Intel build, or type "
                     @"your request."];
        return;
    }
    pcm.assign(240000, 0);
    pcmCount.store(0);
    lastLoud.store(0);
    heardSpeech.store(false);
    captureFailed.store(false);
    acceptingAudio.store(true);
    self.engine = [[AVAudioEngine alloc] init];
    AVAudioInputNode *input = self.engine.inputNode;
    AVAudioFormat *format = [input outputFormatForBus:0];
    if (format.sampleRate <= 0 || format.channelCount == 0) {
        [self finish:@"No microphone input is available. Select a microphone in macOS Sound settings."];
        return;
    }
    AVAudioFormat *mono = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32
                                                           sampleRate:16000
                                                             channels:1
                                                          interleaved:NO];
    self.converter = [[AVAudioConverter alloc] initFromFormat:format toFormat:mono];
    self.converted = [[AVAudioPCMBuffer alloc] initWithPCMFormat:mono frameCapacity:4096];
    if (!self.converter || !self.converted) {
        [self finish:@"The selected microphone format cannot be converted for local speech. Choose "
                     @"another input."];
        return;
    }
    __weak TealySpeech *weakSelf = self;
    [input installTapOnBus:0
                bufferSize:1024
                    format:format
                     block:^(AVAudioPCMBuffer *buffer, AVAudioTime *time) {
                       (void)time;
                       TealySpeech *current = weakSelf;
                       if (!current)
                           return;
                       std::lock_guard<std::mutex> guard(current->captureLock);
                       if (!current->acceptingAudio.load())
                           return;
                       __block BOOL supplied = NO;
                       NSError *error = nil;
                       current.converted.frameLength = 0;
                       [current.converter
                              convertToBuffer:current.converted
                                        error:&error
                           withInputFromBlock:^AVAudioBuffer *(AVAudioPacketCount requested,
                                                               AVAudioConverterInputStatus *state) {
                             (void)requested;
                             if (supplied) {
                                 *state = AVAudioConverterInputStatus_NoDataNow;
                                 return nil;
                             }
                             supplied = YES;
                             *state = AVAudioConverterInputStatus_HaveData;
                             return buffer;
                           }];
                       if (error) {
                           current->captureFailed.store(true);
                           return;
                       }
                       const auto available = current.converted.frameLength;
                       const auto previous = current->pcmCount.load();
                       const auto count =
                           std::min(size_t(available),
                                    current->pcm.size() - std::min(previous, current->pcm.size()));
                       const float *source = current.converted.floatChannelData[0];
                       if (!source)
                           return;
                       double energy = 0;
                       for (size_t i = 0; i < count; ++i) {
                           const auto sample = std::isfinite(source[i]) ? source[i] : 0.f;
                           current->pcm[previous + i] = sample;
                           energy += double(sample) * sample;
                       }
                       current->pcmCount.store(previous + count);
                       if (count > 0 && energy / double(count) > .00003) {
                           current->heardSpeech.store(true);
                           current->lastLoud.store([NSDate timeIntervalSinceReferenceDate]);
                       }
                     }];
    self.tapped = YES;
    NSError *error = nil;
    [self.engine prepare];
    [self.engine startAndReturnError:&error];
    if (error) {
        [self finish:@"The microphone could not start. Select another input or close other microphone "
                     @"apps, then retry."];
        return;
    }
    self.recordingStarted = YES;
    output(@{@"status" : @"listening"});
    const auto started = [NSDate timeIntervalSinceReferenceDate];
    [NSTimer
        scheduledTimerWithTimeInterval:.15
                               repeats:YES
                                 block:^(NSTimer *timer) {
                                   TealySpeech *current = weakSelf;
                                   if (!current || current.finished || current.transcribing) {
                                       [timer invalidate];
                                       return;
                                   }
                                   const auto now = [NSDate timeIntervalSinceReferenceDate],
                                              last = current->lastLoud.load();
                                   if (current->captureFailed.load() || now - started >= 15 ||
                                       (current->heardSpeech.load() && last > 0 && now - last >= 1.5)) {
                                       [timer invalidate];
                                       [current runWhisper];
                                   }
                                 }];
}
- (void)startAppleCapture {
    if (self.finished)
        return;
    self.engine = [[AVAudioEngine alloc] init];
    self.request = [[SFSpeechAudioBufferRecognitionRequest alloc] init];
    self.request.requiresOnDeviceRecognition = YES;
    self.request.shouldReportPartialResults = YES;
    self.request.taskHint = SFSpeechRecognitionTaskHintDictation;
    AVAudioInputNode *input = self.engine.inputNode;
    AVAudioFormat *format = [input outputFormatForBus:0];
    if (format.sampleRate <= 0 || format.channelCount == 0) {
        [self finish:@"No microphone input is available. Select a microphone in macOS Sound settings."];
        return;
    }
    __weak TealySpeech *weakSelf = self;
    [input installTapOnBus:0
                bufferSize:1024
                    format:format
                     block:^(AVAudioPCMBuffer *buffer, AVAudioTime *time) {
                       (void)time;
                       [weakSelf.request appendAudioPCMBuffer:buffer];
                     }];
    self.tapped = YES;
    self.task = [self.recognizer
        recognitionTaskWithRequest:self.request
                     resultHandler:^(SFSpeechRecognitionResult *result, NSError *error) {
                       dispatch_async(dispatch_get_main_queue(), ^{
                         TealySpeech *current = weakSelf;
                         if (!current || current.finished)
                             return;
                         if (result.bestTranscription.formattedString.length) {
                             current.transcript = [result.bestTranscription.formattedString
                                 substringToIndex:MIN((NSUInteger)2000,
                                                      result.bestTranscription.formattedString.length)];
                             current.lastWord = [NSDate timeIntervalSinceReferenceDate];
                         }
                         if (result.isFinal) {
                             [current finish:nil];
                             return;
                         }
                         if (error)
                             [current
                                 finish:current.transcript.length
                                            ? nil
                                            : @"Local dictation stopped. Check Dictation and microphone "
                                              @"access in macOS settings, or type your request."];
                       });
                     }];
    NSError *startError = nil;
    [self.engine prepare];
    [self.engine startAndReturnError:&startError];
    if (startError) {
        [self finish:@"The microphone could not start. Close other microphone apps and retry."];
        return;
    }
    self.recordingStarted = YES;
    output(@{@"status" : @"listening"});
    [NSTimer
        scheduledTimerWithTimeInterval:.25
                               repeats:YES
                                 block:^(NSTimer *timer) {
                                   TealySpeech *current = weakSelf;
                                   if (!current || current.finished) {
                                       [timer invalidate];
                                       return;
                                   }
                                   if (current.lastWord > 0 &&
                                       [NSDate timeIntervalSinceReferenceDate] - current.lastWord > 1.5)
                                       [current finish:nil];
                                 }];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
      [weakSelf finish:nil];
    });
}
- (void)listen {
    self.recognizer = [[SFSpeechRecognizer alloc] initWithLocale:[NSLocale currentLocale]];
    const BOOL useApple = self.recognizer.isAvailable && self.recognizer.supportsOnDeviceRecognition;
    if (!useApple && !whisperAvailable()) {
        [self finish:@"The bundled local speech model is missing. Reinstall this Intel build, or type "
                     @"your request."];
        return;
    }
    __weak TealySpeech *weakSelf = self;
    void (^microphone)(void) = ^{
      [AVCaptureDevice
          requestAccessForMediaType:AVMediaTypeAudio
                  completionHandler:^(BOOL allowed) {
                    dispatch_async(dispatch_get_main_queue(), ^{
                      if (!allowed) {
                          [weakSelf finish:@"Microphone permission is off. Allow Tealy Voice in macOS "
                                           @"Privacy & Security, or type your request."];
                          return;
                      }
                      if (useApple)
                          [weakSelf startAppleCapture];
                      else
                          [weakSelf startWhisperCapture];
                    });
                  }];
    };
    if (useApple) {
        [SFSpeechRecognizer requestAuthorization:^(SFSpeechRecognizerAuthorizationStatus status) {
          dispatch_async(dispatch_get_main_queue(), ^{
            if (status != SFSpeechRecognizerAuthorizationStatusAuthorized) {
                [weakSelf finish:@"Speech permission is off. Allow Tealy Voice in macOS Privacy & "
                                 @"Security, or type your request."];
                return;
            }
            microphone();
          });
        }];
    } else
        microphone();
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
      TealySpeech *current = weakSelf;
      if (current && !current.recordingStarted)
          [current
              finish:
                  @"Voice permission timed out. Approve Tealy Voice in macOS settings and try again."];
    });
}
- (void)transcribeFile:(NSString *)path {
#if TEALY_WHISPER
    NSError *error = nil;
    AVAudioFile *input = [[AVAudioFile alloc] initForReading:[NSURL fileURLWithPath:path] error:&error];
    if (error || !input || input.length <= 0 ||
        double(input.length) / input.processingFormat.sampleRate > 15) {
        [self finish:@"Test input must be a readable audio file of at most 15 seconds."];
        return;
    }
    AVAudioFormat *mono = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32
                                                           sampleRate:16000
                                                             channels:1
                                                          interleaved:NO];
    AVAudioConverter *converter = [[AVAudioConverter alloc] initFromFormat:input.processingFormat
                                                                  toFormat:mono];
    AVAudioPCMBuffer *chunk = [[AVAudioPCMBuffer alloc] initWithPCMFormat:input.processingFormat
                                                            frameCapacity:4096];
    AVAudioPCMBuffer *target = [[AVAudioPCMBuffer alloc] initWithPCMFormat:mono frameCapacity:240000];
    [converter convertToBuffer:target
                         error:&error
            withInputFromBlock:^AVAudioBuffer *(AVAudioPacketCount requested,
                                                AVAudioConverterInputStatus *state) {
              (void)requested;
              NSError *readError = nil;
              [input readIntoBuffer:chunk error:&readError];
              if (readError || chunk.frameLength == 0) {
                  *state = AVAudioConverterInputStatus_EndOfStream;
                  return nil;
              }
              *state = AVAudioConverterInputStatus_HaveData;
              return chunk;
            }];
    if (error || !target.floatChannelData) {
        [self finish:@"Test audio conversion failed."];
        return;
    }
    pcm.assign(target.floatChannelData[0], target.floatChannelData[0] + target.frameLength);
    pcmCount.store(pcm.size());
    heardSpeech.store(true);
    captureFailed.store(false);
    [self runWhisper];
#else
    (void)path;
    [self finish:@"Whisper is unavailable in this build."];
#endif
}
- (void)playNeuralAudio:(NSString *)file {
    AVAudioFormat *format = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32
                                                             sampleRate:speechSampleRate
                                                               channels:1
                                                            interleaved:NO];
    AVAudioPCMBuffer *buffer =
        [[AVAudioPCMBuffer alloc] initWithPCMFormat:format
                                      frameCapacity:AVAudioFrameCount(spokenPCM.size())];
    if (!buffer || !buffer.floatChannelData) {
        [self
            finish:@"The neural voice could not allocate playback audio. Close unused apps and retry."];
        return;
    }
    buffer.frameLength = AVAudioFrameCount(spokenPCM.size());
    std::copy(spokenPCM.begin(), spokenPCM.end(), buffer.floatChannelData[0]);
    if (file) {
        NSError *error = nil;
        AVAudioFile *wave = [[AVAudioFile alloc] initForWriting:[NSURL fileURLWithPath:file]
                                                       settings:format.settings
                                                   commonFormat:AVAudioPCMFormatFloat32
                                                    interleaved:NO
                                                          error:&error];
        if (!wave || error || ![wave writeFromBuffer:buffer error:&error]) {
            [self finish:@"Could not write the neural speech sample."];
            return;
        }
        // AVAudioFile finalizes WAVE frame counts when released. Finalize it
        // before exiting this one-shot helper so exported samples are readable.
        wave = nil;
        self.finished = YES;
        output(@{
            @"spoken" : @YES,
            @"file" : file,
            @"sampleRate" : @(speechSampleRate),
            @"seconds" : @(double(spokenPCM.size()) / speechSampleRate)
        });
        exit(0);
    }
    self.engine = [[AVAudioEngine alloc] init];
    self.player = [[AVAudioPlayerNode alloc] init];
    [self.engine attachNode:self.player];
    [self.engine connect:self.player to:self.engine.mainMixerNode format:format];
    NSError *error = nil;
    [self.engine prepare];
    if (![self.engine startAndReturnError:&error]) {
        [self finish:@"The neural voice output could not start. Select a working macOS sound output and "
                     @"retry."];
        return;
    }
    __weak TealySpeech *weakSelf = self;
    [self.player scheduleBuffer:buffer
         completionCallbackType:AVAudioPlayerNodeCompletionDataPlayedBack
              completionHandler:^(AVAudioPlayerNodeCompletionCallbackType type) {
                (void)type;
                dispatch_async(dispatch_get_main_queue(), ^{
                  TealySpeech *current = weakSelf;
                  if (!current || current.finished)
                      return;
                  current.finished = YES;
                  output(@{@"status" : @"speaking", @"level" : @0});
                  output(@{@"spoken" : @YES});
                  exit(0);
                });
              }];
    [self.player play];
    output(@{@"status" : @"speaking", @"level" : @0});
    [NSTimer
        scheduledTimerWithTimeInterval:.05
                               repeats:YES
                                 block:^(NSTimer *timer) {
                                   TealySpeech *current = weakSelf;
                                   if (!current || current.finished) {
                                       [timer invalidate];
                                       return;
                                   }
                                   AVAudioTime *rendered = current.player.lastRenderTime;
                                   AVAudioTime *at =
                                       rendered ? [current.player playerTimeForNodeTime:rendered] : nil;
                                   float level = 0;
                                   if (at && at.sampleTime >= 0) {
                                       const auto start = std::min(std::size_t(at.sampleTime),
                                                                   current->spokenPCM.size());
                                       const auto count =
                                           std::min(std::size_t(current->speechSampleRate / 25),
                                                    current->spokenPCM.size() - start);
                                       level = tea::neuralMouthLevel(current->spokenPCM.data() + start,
                                                                     count);
                                   }
                                   output(@{@"status" : @"speaking", @"level" : @(level)});
                                 }];
}
- (void)speak:(NSString *)text voice:(tea::NeuralVoice)voice outputFile:(NSString *)path {
    if (!neuralAvailable()) {
        [self finish:
                  @"The bundled neural voice is missing. Reinstall this Intel build, or use Text mode."];
        return;
    }
    output(@{@"status" : @"synthesizing"});
#if TEALY_NEURAL_TTS
    const std::string folder = [neuralPath() fileSystemRepresentation];
    const std::string words = [spokenText(text) UTF8String];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      @autoreleasepool {
          const auto duration = folder + "/duration_predictor.int8.onnx",
                     encoder = folder + "/text_encoder.int8.onnx",
                     estimator = folder + "/vector_estimator.int8.onnx",
                     vocoder = folder + "/vocoder.int8.onnx", configFile = folder + "/tts.json",
                     indexer = folder + "/unicode_indexer.bin", voices = folder + "/voice.bin";
          SherpaOnnxOfflineTtsConfig config{};
          config.model.supertonic.duration_predictor = duration.c_str();
          config.model.supertonic.text_encoder = encoder.c_str();
          config.model.supertonic.vector_estimator = estimator.c_str();
          config.model.supertonic.vocoder = vocoder.c_str();
          config.model.supertonic.tts_json = configFile.c_str();
          config.model.supertonic.unicode_indexer = indexer.c_str();
          config.model.supertonic.voice_style = voices.c_str();
          config.model.num_threads = 2;
          config.model.provider = "cpu";
          config.max_num_sentences = 1;
          config.silence_scale = .2f;
          const auto *synthesizer = SherpaOnnxCreateOfflineTts(&config);
          if (!synthesizer) {
              dispatch_async(dispatch_get_main_queue(), ^{
                [self finish:@"The neural voice model could not load. Close unused apps or reinstall "
                             @"the voice assets."];
              });
              return;
          }
          SherpaOnnxGenerationConfig generation{};
          generation.sid = tea::neuralSpeakerId(voice);
          generation.speed = 1;
          generation.silence_scale = .2f;
          generation.num_steps = 5;
          generation.extra = "{\"lang\":\"en\"}";
          const auto *audio = SherpaOnnxOfflineTtsGenerateWithConfig(synthesizer, words.c_str(),
                                                                     &generation, nullptr, nullptr);
          if (audio && audio->samples && audio->n > 0 && audio->sample_rate > 0 &&
              double(audio->n) / audio->sample_rate <= 120) {
              spokenPCM.assign(audio->samples, audio->samples + audio->n);
              for (auto &sample : spokenPCM)
                  sample = std::isfinite(sample) ? std::clamp(sample, -1.f, 1.f) : 0.f;
              speechSampleRate = audio->sample_rate;
          }
          if (audio)
              SherpaOnnxDestroyOfflineTtsGeneratedAudio(audio);
          dispatch_async(dispatch_get_main_queue(), ^{
            if (self.finished)
                return;
            if (spokenPCM.empty()) {
                [self finish:@"The neural voice could not read that reply. Try a shorter English "
                             @"request or use Text mode."];
                return;
            }
            [self playNeuralAudio:path];
          });
          // Releasing the inference session can take seconds on a smaller
          // Mac. Begin playback first; cleanup stays on this worker queue.
          SherpaOnnxDestroyOfflineTts(synthesizer);
      }
    });
#endif
    __weak TealySpeech *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 120 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
      [weakSelf finish:@"Neural speech timed out. Try a shorter reply or use Text mode."];
    });
}
@end

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc == 2 && strcmp(argv[1], "--self-test") == 0) {
            output(@{
                @"onDeviceOnly" : @YES,
                @"captureLimitSeconds" : @15,
                @"transcriptionLimitSeconds" : @50,
                @"whisperThreads" : @2,
                @"gpu" : @NO,
                @"whisperAvailable" : @(whisperAvailable()),
                @"neuralVoiceAvailable" : @(neuralAvailable()),
                @"neuralVoice" : @"Supertonic int8",
                @"voiceThreads" : @2,
                @"version" : @3
            });
            return whisperAvailable() && neuralAvailable() ? 0 : 1;
        }
        if (argc == 2 && strcmp(argv[1], "--capabilities") == 0) {
            SFSpeechRecognizer *recognizer =
                [[SFSpeechRecognizer alloc] initWithLocale:[NSLocale currentLocale]];
            output(@{
                @"locale" : [NSLocale currentLocale].localeIdentifier ?: @"",
                @"recognizerAvailable" : @(recognizer.isAvailable),
                @"supportsOnDeviceRecognition" : @(recognizer.supportsOnDeviceRecognition),
                @"whisperAvailable" : @(whisperAvailable()),
                @"neuralVoiceAvailable" : @(neuralAvailable()),
                @"voiceNames" : @[ @"Warm / M1", @"Bright / F1" ],
                @"whisperThreads" : @2,
                @"whisperLanguage" : @"en",
                @"speechAuthorization" : @([SFSpeechRecognizer authorizationStatus]),
                @"microphoneAuthorization" :
                    @([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio])
            });
            return 0;
        }
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        __attribute__((objc_precise_lifetime)) TealySpeech *voice = [[TealySpeech alloc] init];
        if (argc == 2 && strcmp(argv[1], "--listen") == 0)
            [voice listen];
        else if (argc == 3 &&
                 (strcmp(argv[1], "--transcribe") == 0 || strcmp(argv[1], "--transcribe-file") == 0))
            [voice transcribeFile:[NSString stringWithUTF8String:argv[2]]];
        else if ((argc == 3 || argc == 4) && strcmp(argv[1], "--speak") == 0) {
            NSString *text = [NSString stringWithUTF8String:argv[2]];
            if (!text.length || text.length > 900) {
                output(@{@"error" : @"Invalid speech text."});
                return 1;
            }
            if (argc == 4 && strcmp(argv[3], "warm") != 0 && strcmp(argv[3], "bright") != 0) {
                output(@{@"error" : @"Unknown neural voice."});
                return 1;
            }
            [voice speak:text
                     voice:argc == 4 && strcmp(argv[3], "bright") == 0 ? tea::NeuralVoice::bright
                                                                       : tea::NeuralVoice::warm
                outputFile:nil];
        } else if ((argc == 4 || argc == 5) && strcmp(argv[1], "--synthesize") == 0) {
            NSString *text = [NSString stringWithUTF8String:argv[2]];
            if (!text.length || text.length > 900) {
                output(@{@"error" : @"Invalid speech text."});
                return 1;
            }
            [voice speak:text
                     voice:argc == 5 && strcmp(argv[4], "bright") == 0 ? tea::NeuralVoice::bright
                                                                       : tea::NeuralVoice::warm
                outputFile:[NSString stringWithUTF8String:argv[3]]];
        } else {
            output(@{@"error" : @"Unknown voice command."});
            return 1;
        }
        [NSApp run];
        return 0;
    }
}
