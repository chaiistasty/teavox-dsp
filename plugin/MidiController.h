#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_data_structures/juce_data_structures.h>
#include "MidiEngine.h"
#include <array>
#include <atomic>

class TeaMidiController final : private juce::Thread {
  public:
    TeaMidiController();
    ~TeaMidiController() override;
    void prepare(double, int);
    void reset() noexcept;
    void setParameters(tea::MidiParameters, bool enabled, bool autoKey, bool preview, int previewVoice,
                       float previewLevelDb, float captureTempo);
    void setHostTransport(bool available, bool playing, bool follow) noexcept;
    void process(const float *const *, int channels, int samples, tea::MidiEventBuffer &);
    void renderPreview(float *const *, int channels, int samples, const tea::MidiEventBuffer &);
    bool command(int, int argument = 0) noexcept;
    juce::ValueTree saveTraining() const;
    void restoreTraining(const juce::ValueTree &);
    bool exportMidi(const juce::File &);
    bool setVirtualMidiEnabled(bool);
    juce::String virtualMidiStatus() const;
    std::atomic<float> pitch{-1}, confidence{0}, inputDb{-120}, noiseDb{-80}, recommendedThreshold{-40};
    std::array<std::atomic<float>, 4> cc{};
    std::atomic<int> lastTrigger{-1}, training{-1};
    std::array<std::atomic<int>, 5> examples{};
    std::atomic<bool> calibrating{false}, recording{false}, captureOverflow{false};
    std::atomic<int> captureCount{0}, autoKeyRoot{-1}, autoKeyScale{1};

  private:
    struct Command {
        int type = 0, arg = 0;
    };
    struct Captured {
        std::atomic<std::uint64_t> sample{0};
        std::atomic<std::uint32_t> bytes{0};
    };
    struct Voice {
        int note = -1, channel = 0;
        float velocity = 0, envelope = 0;
        double phase = 0;
        bool held = false;
        std::uint64_t age = 0, elapsed = 0;
    };
    struct VirtualEvent {
        tea::MidiEvent event{};
        double deadlineMs = 0;
    };
    tea::MidiEngine engine_;
    tea::MidiParameters parameters_;
    std::array<Command, 64> commands_{};
    std::atomic<unsigned> commandWrite_{0}, commandRead_{0};
    std::atomic<bool> resetRequested_{false};
    std::array<std::atomic<float>, 40> trainingSnapshot_{}, pendingTraining_{};
    std::array<std::atomic<unsigned>, 5> pendingExamples_{};
    std::atomic<unsigned> trainingVersion_{0}, restoreVersion_{0};
    std::atomic<unsigned> appliedRestore_{0};
    std::array<Captured, 65536> capture_{};
    std::atomic<unsigned> captureGeneration_{0};
    std::atomic<double> recordedRate_{48000}, recordedTempo_{120};
    std::uint64_t clock_ = 0, recordStart_ = 0, voiceClock_ = 0;
    double rate_ = 48000, tempo_ = 120;
    bool enabled_ = false, wasEnabled_ = false, autoKey_ = false, preview_ = false;
    bool hostAvailable_ = false, hostPlaying_ = false, followHost_ = true, previousTransportRun_ = false;
    int voiceType_ = 0;
    float previewGain_ = 0.2f;
    std::array<double, 12> keyHistogram_{};
    std::array<Voice, 16> voices_{};
    std::array<float, 16> bends_{};
    std::array<VirtualEvent, 4096> virtualQueue_{};
    std::atomic<unsigned> virtualWrite_{0}, virtualRead_{0};
    std::atomic<bool> virtualActive_{false}, virtualPanic_{false};
    std::unique_ptr<juce::MidiOutput> virtualOutput_;
    juce::String virtualStatus_ = "Virtual MIDI off";
    void run() override;
    void snapshotTraining() noexcept;
    void captureEvents(const tea::MidiEventBuffer &) noexcept;
    void startCapture() noexcept;
    void finishCapture(tea::MidiEventBuffer &) noexcept;
    void publishVirtual(const tea::MidiEventBuffer &, double processStartedMs) noexcept;
    void previewEvent(const tea::MidiEvent &) noexcept;
    void panicVoices() noexcept;
    void updateKey(int samples) noexcept;
};
