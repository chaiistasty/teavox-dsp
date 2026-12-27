#include "TealyVoice.h"
#include <iostream>
#include <stdexcept>
#if JUCE_MAC
#include <sys/wait.h>
#include <cerrno>
#endif
void check(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}
int main() {
    try {
        auto good = tea::parseVoiceReply("{\"transcript\":\"warm vocals with a soft echo\"}");
        check(good.transcript == "warm vocals with a soft echo" && good.error.isEmpty(),
              "Valid local transcript was rejected");
        for (const auto &body :
             juce::StringArray{"{}", "not-json", "{\"transcript\":42}", "{\"transcript\":\"\"}",
                               "{\"transcript\":\"hello\",\"error\":\"denied\"}"})
            check(tea::parseVoiceReply(body).transcript.isEmpty(),
                  "Malformed or failed voice response accepted");
        check(
            tea::parseVoiceReply("{\"transcript\":\"" + juce::String::repeatedString("a", 2001) + "\"}")
                .transcript.isEmpty(),
            "Oversized voice prompt accepted");
        check(tea::parseVoiceReply("{\"error\":\"Microphone permission denied.\"}")
                  .error.contains("denied"),
              "Helper error lost");
        check(tea::parseVoiceReply(
                  juce::String::fromUTF8("{\"transcript\":\"  Make my café vocal warmer.  \"}"))
                      .transcript == juce::String::fromUTF8("Make my café vocal warmer."),
              "UTF-8 transcript or whitespace handling lost");
        check(tea::parseVoiceReply("{\"error\":\"" + juce::String::repeatedString("e", 900) + "\"}")
                      .error.length() == 500,
              "Helper error was not bounded");
        check(tea::parseVoiceReply(juce::String::repeatedString(" ", 65537)).error.isNotEmpty(),
              "Oversized helper body accepted");
#if JUCE_MAC
        const auto resources = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                                   .getParentDirectory()
                                   .getSiblingFile("Resources");
        const auto fixture = resources.getChildFile("TealyVoice.app");
        check(!fixture.exists(), "Voice fixture must not replace an existing helper");
        struct Cleanup {
            juce::File file;
            ~Cleanup() { file.deleteRecursively(); }
        } cleanup{fixture};
        const auto binary = fixture.getChildFile("Contents/MacOS/TealyVoice"),
                   pidFile = fixture.getChildFile("child.pid");
        check(binary.getParentDirectory().createDirectory().wasOk(),
              "Cannot create isolated helper fixture");
        const auto quotedPid = "'" + pidFile.getFullPathName().replace("'", "'\\''") + "'";
        check(binary.replaceWithText(
                  "#!/bin/sh\necho $$ > " + quotedPid +
                      "\nprintf '%s\\n' '{\"status\":\"synthesizing\"}' "
                      "'{\"status\":\"speaking\",\"level\":0.42}'\nexec /bin/sleep 20\n",
                  false, false, "\n") &&
                  binary.setExecutePermission(true),
              "Cannot create helper fixture");
        tea::TealyVoice voice;
        juce::String error;
        check(voice.speak("fixture", error), "Voice fixture could not start");
        int child = 0;
        for (int i = 0; i < 1600 && child <= 0; ++i) {
            if (pidFile.existsAsFile())
                child = pidFile.loadFileAsString().getIntValue();
            if (child <= 0)
                juce::Thread::sleep(5);
        }
        check(child > 0, "Helper PID was not reported");
        for (int i = 0; i < 1600 && voice.speechLevel() < .4f; ++i)
            juce::Thread::sleep(5);
        check(voice.speechLevel() > .4f && voice.speechLevel() < .5f,
              "Speech output level was not delivered for mouth synchronization");
        voice.stop();
        int status = 0;
        errno = 0;
        check(waitpid(child, &status, WNOHANG) == -1 && errno == ECHILD,
              "Canceled helper was not reaped and remains a zombie child");
        check(voice.speechLevel() == 0, "Canceled speech did not close the mouth");
        check(binary.replaceWithText(
                  "#!/bin/sh\nprintf '%s\\n' '{\"error\":\"Bundled neural model missing.\"}'\n", false,
                  false, "\n") &&
                  binary.setExecutePermission(true),
              "Cannot create failed-voice fixture");
        check(voice.speak("fixture", error), "Failed-voice fixture could not start");
        tea::VoiceReply failed;
        bool ready = false;
        for (int i = 0; i < 1600 && !ready; ++i) {
            ready = voice.poll(failed);
            if (!ready)
                juce::Thread::sleep(5);
        }
        check(ready && failed.error == "Bundled neural model missing.",
              "Actionable neural voice error was replaced with a system voice message");
#endif
        std::cout << "Tealy voice response validation passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
