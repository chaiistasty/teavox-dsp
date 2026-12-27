#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <optional>
#include <cstdint>
#include <memory>
namespace tea {
/** Processor-owned offline insert cleanup. process() sees raw input, before FX.
    Destruction joins background work; never destroy on the audio callback. */
class InsertCleaner final : private juce::Thread {
  public:
    enum class State { Idle, Armed, Capturing, Processing, Ready, Failed };
    struct Snapshot {
        juce::File file;
        double startSeconds = 0;
    };
    InsertCleaner();
    ~InsertCleaner() override;
    void prepare(double sampleRate, int channels);
    // Break the outgoing fade without removing a published project take.
    void invalidatePreview() noexcept;
    void process(float *const *audio, int channels, int frames, std::optional<int64_t> hostSample,
                 bool playing) noexcept;
    void requestClean(const juce::File &helper, float reductionDb = 12.0f);
    void finishCapture();
    void cancel();
    void clear();
    juce::String status() const;
    State state() const noexcept;
    double progress() const noexcept;
    bool hasCleanup() const noexcept;
    juce::File savedFile() const;
    double startSeconds() const;
    Snapshot snapshot() const;
    void restore(const juce::File &, double startSeconds);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    void run() override;
};
} // namespace tea
