#pragma once
#include <juce_core/juce_core.h>
#include "TealyNeuralVoice.h"
#if JUCE_MAC
#include <dlfcn.h>
#if defined(__x86_64__)
#include <cpuid.h>
#endif
#endif

namespace tea {
struct VoiceReply {
    juce::String transcript, error;
};
inline VoiceReply parseVoiceReply(const juce::String &body) {
    const auto invalid = [] {
        return VoiceReply{{}, "Voice input could not be read. Try Talk again or type your request."};
    };
    if (body.getNumBytesAsUTF8() > 65536)
        return invalid();
    auto json = juce::JSON::parse(body);
    auto *object = json.getDynamicObject();
    if (!object)
        return invalid();
    auto error = object->getProperty("error");
    if (error.isString() && error.toString().isNotEmpty())
        return {{}, error.toString().substring(0, 500)};
    auto transcript = object->getProperty("transcript");
    if (!transcript.isString())
        return invalid();
    const auto text = transcript.toString().trim();
    if (text.isEmpty() || text.length() > 2000)
        return invalid();
    return {text, {}};
}

// A separate app owns microphone permission. The DAW process never records
// audio or requests Speech authorization; transcripts alone enter Tealy.
class TealyVoice final : private juce::Thread {
  public:
    enum class Activity { idle, listening, transcribing, synthesizing, speaking };
    TealyVoice() : Thread("Tealy local voice result") {}
    ~TealyVoice() override { stop(); }
    bool listen(juce::String &error) { return launch({"--listen"}, Activity::listening, error); }
    void setVoice(NeuralVoice next) noexcept { selectedVoice = next; }
    float speechLevel() const noexcept { return level.load(); }
    bool speak(const juce::String &text, juce::String &error) {
        return launch({"--speak", text.substring(0, 900),
                       selectedVoice == NeuralVoice::bright ? "bright" : "warm"},
                      Activity::synthesizing, error);
    }
    void stop() {
        signalThreadShouldExit();
        if (process && process->isRunning())
            process->kill();
        waitForThreadToExit(-1);
        // JUCE's POSIX process destructor closes pipes but does not reap a
        // killed child. Poll its exit before releasing the process object.
        if (process)
            process->waitForProcessToFinish(1000);
        process.reset();
        activity.store(Activity::idle);
        level.store(0);
        const juce::ScopedLock guard(lock);
        ready = false;
    }
    Activity state() const noexcept { return activity.load(); }
    bool poll(VoiceReply &reply) {
        if (!process)
            return false;
        if (juce::Time::getMillisecondCounterHiRes() - started > 130000) {
            stop();
            reply.error = "Voice session timed out. Check macOS permissions, then try again.";
            return true;
        }
        {
            const juce::ScopedLock guard(lock);
            if (!ready)
                return false;
            reply = answer;
        }
        stop();
        return true;
    }

  private:
    void run() override {
        std::string line;
        bool final = false;
        while (!threadShouldExit()) {
            char byte = 0;
            if (process->readProcessOutput(&byte, 1) != 1)
                break;
            if (byte != '\n') {
                if (line.size() >= 65536)
                    break;
                line.push_back(byte);
                continue;
            }
            const auto text = juce::String::fromUTF8(line.data(), int(line.size()));
            line.clear();
            const auto json = juce::JSON::parse(text);
            const auto status = json["status"].toString();
            if (status == "synthesizing") {
                activity.store(Activity::synthesizing);
                level.store(0);
                continue;
            }
            if (status == "speaking") {
                activity.store(Activity::speaking);
                const auto value = json["level"];
                const auto amplitude = (value.isDouble() || value.isInt()) ? float(value) : 0.f;
                level.store(std::isfinite(amplitude) ? juce::jlimit(0.f, 1.f, amplitude) : 0.f);
                continue;
            }
            if (json["status"].toString() == "transcribing") {
                activity.store(Activity::transcribing);
                continue;
            }
            if (json["status"].toString() == "listening" || json["status"].toString() == "permission")
                continue;
            VoiceReply result;
            if (activity.load() == Activity::speaking || activity.load() == Activity::synthesizing) {
                if (!bool(json["spoken"]))
                    result.error =
                        json["error"].isString()
                            ? json["error"].toString().substring(0, 500)
                            : "Tealy could not speak. Try again or reinstall the bundled neural voice.";
                level.store(0);
            } else
                result = parseVoiceReply(text);
            {
                const juce::ScopedLock guard(lock);
                answer = std::move(result);
                ready = true;
                final = true;
            }
            break;
        }
        if (!final && !threadShouldExit()) {
            const juce::ScopedLock guard(lock);
            answer = {{}, "Local voice stopped unexpectedly. Try Talk again or type your request."};
            ready = true;
        }
    }
    static void moduleAnchor() {}
    juce::File helper() const {
#if JUCE_MAC
        Dl_info info{};
        if (dladdr(reinterpret_cast<const void *>(&moduleAnchor), &info) != 0 && info.dli_fname) {
            const auto module = juce::File(juce::String::fromUTF8(info.dli_fname));
            const auto file = module.getParentDirectory()
                                  .getSiblingFile("Resources")
                                  .getChildFile("TealyVoice.app/Contents/MacOS/TealyVoice");
            if (file.existsAsFile())
                return file;
        }
#endif
        return {};
    }
    bool launch(const juce::StringArray &args, Activity next, juce::String &error) {
        stop();

        const auto binary = helper();
        if (!binary.existsAsFile()) {
            error = "The local voice helper is missing. Build with TEAVOX_VOICE on macOS or type your "
                    "request.";
            return false;
        }
        juce::StringArray command;
        command.add(binary.getFullPathName());
        command.addArray(args);
        process = std::make_unique<juce::ChildProcess>();
        if (!process->start(command, juce::ChildProcess::wantStdOut)) {
            process.reset();
            error = "Could not start local voice. Type your request or reinstall the plugin.";
            return false;
        }
        activity.store(next);
        started = juce::Time::getMillisecondCounterHiRes();
        if (!startThread()) {
            stop();
            error = "Could not read the local voice response. Try Talk again or type your request.";
            return false;
        }
        return true;
    }
    std::unique_ptr<juce::ChildProcess> process;
    std::atomic<Activity> activity{Activity::idle};
    std::atomic<float> level{0};
    NeuralVoice selectedVoice{NeuralVoice::warm};
    juce::CriticalSection lock;
    VoiceReply answer;
    bool ready = false;
    double started = 0;
};
} // namespace tea
