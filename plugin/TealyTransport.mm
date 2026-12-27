#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include "Tealy.h"
#import <dispatch/dispatch.h>
// The same shared code is linked into hosts, VST3, AU and standalone images.
// Generate an image-local Objective-C class name, as JUCE does, instead of
// registering duplicate global delegate classes when formats coexist.
namespace {
char contextKey;
NSMutableDictionary *context(id self) {
    return objc_getAssociatedObject(self, &contextKey);
}
void receivedResponse(id self, SEL, NSURLSession *, NSURLSessionDataTask *, NSURLResponse *response,
                      void (^handler)(NSURLSessionResponseDisposition)) {
    auto *state = context(self);
    if ([response isKindOfClass:[NSHTTPURLResponse class]])
        state[@"response"] = response;
    if (response.expectedContentLength > 1024 * 1024) {
        state[@"oversized"] = @YES;
        handler(NSURLSessionResponseCancel);
    } else
        handler(NSURLSessionResponseAllow);
}
void receivedData(id self, SEL, NSURLSession *, NSURLSessionDataTask *task, NSData *data) {
    auto *state = context(self);
    NSMutableData *bytes = state[@"bytes"];
    if (bytes.length + data.length > 1024 * 1024) {
        state[@"oversized"] = @YES;
        [task cancel];
        return;
    }
    [bytes appendData:data];
}
void redirectedRequest(id self, SEL, NSURLSession *, NSURLSessionTask *, NSHTTPURLResponse *,
                       NSURLRequest *, void (^handler)(NSURLRequest *)) {
    context(self)[@"redirected"] = @YES;
    handler(nil);
}
void completedTask(id self, SEL, NSURLSession *, NSURLSessionTask *, NSError *error) {
    auto *state = context(self);
    if (error)
        state[@"failure"] = error;
    dispatch_semaphore_t finished = state[@"finished"];
    dispatch_semaphore_signal(finished);
}
void invalidatedSession(id self, SEL, NSURLSession *, NSError *) {
    dispatch_semaphore_t invalidated = context(self)[@"invalidated"];
    dispatch_semaphore_signal(invalidated);
}
NSObject *makeDelegate(NSMutableDictionary *state) {
    static Class cls = [] {
        const auto name = "TeaVoxHTTPS_" + juce::Uuid().toString().removeCharacters("-");
        Class c = objc_allocateClassPair([NSObject class], name.toRawUTF8(), 0);
        if (!c)
            return Class(Nil);
        class_addProtocol(c, @protocol(NSURLSessionDataDelegate));
        class_addProtocol(c, @protocol(NSURLSessionTaskDelegate));
        class_addMethod(c, @selector(URLSession:dataTask:didReceiveResponse:completionHandler:),
                        reinterpret_cast<IMP>(receivedResponse), "v@:@@@@?");
        class_addMethod(c, @selector(URLSession:dataTask:didReceiveData:),
                        reinterpret_cast<IMP>(receivedData), "v@:@@@");
        class_addMethod(
            c, @selector(URLSession:task:willPerformHTTPRedirection:newRequest:completionHandler:),
            reinterpret_cast<IMP>(redirectedRequest), "v@:@@@@@?");
        class_addMethod(c, @selector(URLSession:task:didCompleteWithError:),
                        reinterpret_cast<IMP>(completedTask), "v@:@@@");
        class_addMethod(c, @selector(URLSession:didBecomeInvalidWithError:),
                        reinterpret_cast<IMP>(invalidatedSession), "v@:@@");
        objc_registerClassPair(c);
        return c;
    }();
    if (!cls)
        return nil;
    NSObject *delegate = [[cls alloc] init];
    objc_setAssociatedObject(delegate, &contextKey, state, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return delegate;
}
} // namespace
namespace tea {
juce::String tealyHTTPS(const juce::String &, const juce::String &, const TealyProviderConfig &,
                        std::atomic<bool> &, juce::String &);
juce::String tealyHTTPS(const juce::String &json, const juce::String &key,
                        const TealyProviderConfig &config, std::atomic<bool> &cancelled,
                        juce::String &error) {
    @autoreleasepool {
        if (!validateTealyConfig(config, error))
            return {};
        if (cancelled.load()) {
            error = "Request cancelled.";
            return {};
        }
        NSURLSessionConfiguration *configuration =
            [NSURLSessionConfiguration ephemeralSessionConfiguration];
#if defined(TEALY_TRANSPORT_TEST)
        // Isolated test binary only. The production build has no protocol/endpoint override.
        configuration.protocolClasses = @[ NSClassFromString(@"TeaMockProtocol") ];
#endif
        configuration.timeoutIntervalForRequest = tealyRequestTimeoutSeconds;
        configuration.timeoutIntervalForResource = tealyRequestTimeoutSeconds;
        configuration.URLCache = nil;
        configuration.HTTPCookieStorage = nil;
        configuration.URLCredentialStorage = nil;
        configuration.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        configuration.HTTPShouldSetCookies = NO;
        if (config.provider == TealyProvider::Ollama)
            configuration.connectionProxyDictionary = @{};
        NSOperationQueue *queue = [[NSOperationQueue alloc] init];
        queue.maxConcurrentOperationCount = 1;
        queue.name = @"TeaVox Tealy HTTPS";
        dispatch_semaphore_t finished = dispatch_semaphore_create(0),
                             invalidated = dispatch_semaphore_create(0);
        NSMutableDictionary *state =
            [@{@"bytes" : [NSMutableData data], @"finished" : finished, @"invalidated" : invalidated}
                mutableCopy];
        NSObject *delegate = makeDelegate(state);
        if (!delegate) {
            error = "Could not initialize the online request. No settings changed.";
            return {};
        }
        NSURLSession *session = [NSURLSession sessionWithConfiguration:configuration
                                                              delegate:(id<NSURLSessionDelegate>)delegate
                                                         delegateQueue:queue];
        NSMutableURLRequest *request = [NSMutableURLRequest
            requestWithURL:[NSURL
                               URLWithString:[NSString stringWithUTF8String:tealyResolvedEndpoint(config)
                                                                                .toRawUTF8()]]];
        request.HTTPMethod = @"POST";
        request.timeoutInterval = tealyRequestTimeoutSeconds;
        [request setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
        if (config.provider == TealyProvider::Gemini)
            [request setValue:[NSString stringWithUTF8String:key.toRawUTF8()]
                forHTTPHeaderField:@"x-goog-api-key"];
        else if (tealyRequiresKey(config.provider))
            [request setValue:[@"Bearer "
                                  stringByAppendingString:[NSString
                                                              stringWithUTF8String:key.toRawUTF8()]]
                forHTTPHeaderField:@"Authorization"];
        request.HTTPBody = [NSData dataWithBytes:json.toRawUTF8() length:json.getNumBytesAsUTF8()];
        NSURLSessionDataTask *task = [session dataTaskWithRequest:request];
        const auto deadline =
            juce::Time::getMillisecondCounterHiRes() + 1000.0 * tealyRequestTimeoutSeconds;
        [task resume];
        bool done = false;
        while (!cancelled.load() && juce::Time::getMillisecondCounterHiRes() < deadline) {
            if (dispatch_semaphore_wait(finished,
                                        dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC)) == 0) {
                done = true;
                break;
            }
        }
        // NSURLSession invalidation is asynchronous. Join its final delegate callback
        // and drain the serial queue before returning, so no plugin callback can run
        // after the worker/editor and eventually its loaded code image are destroyed.
        if (!done) {
            [task cancel];
            [session invalidateAndCancel];
        } else
            [session finishTasksAndInvalidate];
        dispatch_semaphore_wait(invalidated, DISPATCH_TIME_FOREVER);
        [queue waitUntilAllOperationsAreFinished];
        if (!done) {
            error = cancelled.load() ? "Request cancelled."
                                     : "This request took over 3 minutes. No settings changed. Try "
                                       "again or use offline controls.";
            return {};
        }
        if ([state[@"oversized"] boolValue]) {
            error = "Tealy response exceeded 1 MB.";
            return {};
        }
        if ([state[@"redirected"] boolValue]) {
            error = "The service attempted an unexpected redirect. Request stopped.";
            return {};
        }
        NSError *failure = state[@"failure"];
        if (failure) {
            error =
                failure.code == NSURLErrorTimedOut
                    ? "The AI service took too long to answer. No settings changed; try again or use "
                      "offline controls."
                    : "Could not reach the AI service. Check your internet connection and try again.";
            return {};
        }
        NSHTTPURLResponse *response = state[@"response"];
        const auto status = response.statusCode;
        if (status < 200 || status >= 300) {
            error = tealyHTTPError((int)status);
            return {};
        }
        NSString *text = [[NSString alloc] initWithData:state[@"bytes"] encoding:NSUTF8StringEncoding];
        if (!text) {
            error = "Tealy returned invalid UTF-8.";
            return {};
        }
        return juce::String::fromUTF8([text UTF8String]);
    }
}
} // namespace tea
