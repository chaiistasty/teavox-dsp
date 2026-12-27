#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "PitchEngine.h"
#include "TeaDSP.h"
#include "TeaEffects.h"
#include "TeaEQ.h"
#include "FastCleaner.h"
#include "InsertCleaner.h"
#include "AnalyzerFIFO.h"
#include "Parameters.h"
#include "ChainRouting.h"
#include "GateEngine.h"
#include <array>
#include <atomic>

class TeaVoxProcessor final : public juce::AudioProcessor {
  public:
    TeaVoxProcessor();
    const juce::String getName() const override { return "TeaVOX Open"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout &) const override;
    void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    void processBlockBypassed(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;
    juce::AudioProcessorEditor *createEditor() override;
    bool hasEditor() const override { return true; }
    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram.load(std::memory_order_relaxed); }
    void setCurrentProgram(int) override;
    const juce::String getProgramName(int) override;
    void changeProgramName(int, const juce::String &) override {}
    void getStateInformation(juce::MemoryBlock &) override;
    void setStateInformation(const void *, int) override;
    bool saveUserPreset(const juce::File &);
    bool loadUserPreset(const juce::File &);

    std::atomic<float> meterGateInput{-120}, meterGateDetector{-120}, meterGateReduction{0},
        meterGateNoise{-70}, meterGateThreshold{-40};
    std::atomic<bool> gateOpen{false};
    std::atomic<float> meterCleanerReduction{0};
    std::atomic<int> meterThrowStep{0};
    std::array<float, 3> getSpectralDuckReduction() const noexcept {
        return {spectralReduction[0].load(std::memory_order_relaxed),
                spectralReduction[1].load(std::memory_order_relaxed),
                spectralReduction[2].load(std::memory_order_relaxed)};
    }
    std::array<float, 2> getStereoLevels() const noexcept {
        return {wetStereo[0].load(std::memory_order_relaxed),
                wetStereo[1].load(std::memory_order_relaxed)};
    }
    float getDelayDuckReduction() const noexcept {
        return delayDuckReduction.load(std::memory_order_relaxed);
    }

    juce::AudioProcessorValueTreeState parameters;
    tea::InsertCleaner insertCleaner;
    std::atomic<bool> editorVisible{false}, eqAnalyzerVisible{false};
    bool readEQFrame(std::array<float, 2048> &input, std::array<float, 2048> &output) noexcept {
        return analyzer.read(input, output);
    }
    std::atomic<float> meterInput{0}, meterOutput{0}, meterComp{0}, meterDeEss{0}, meterPitch{-1},
        meterTarget{-1}, meterConfidence{0};

  private:
    std::array<std::atomic<float>, 3> spectralReduction{{0.f, 0.f, 0.f}};
    std::array<std::atomic<float>, 2> wetStereo{{0.f, 0.f}};
    std::atomic<float> delayDuckReduction{0};
    void clearSpatialMeters() noexcept {
        for (auto &v : spectralReduction)
            v.store(0, std::memory_order_relaxed);
        for (auto &v : wetStereo)
            v.store(0, std::memory_order_relaxed);
        delayDuckReduction.store(0, std::memory_order_relaxed);
    }
    struct Delay {
        std::array<std::vector<float>, 2> ring;
        int index = 0, length = 0;
        void prepare(int);
        void reset() noexcept;
        void process(juce::AudioBuffer<float> &, juce::AudioBuffer<float> &, int, int);
    };
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    std::array<std::atomic<float> *, tea::ParameterCount> raw{};
    float value(int p) const noexcept {
        return raw[static_cast<size_t>(p)]->load(std::memory_order_relaxed);
    }
    // Notification only: parameter changes may arrive on the audio thread.
    struct ParameterChanges final : juce::AudioProcessorValueTreeState::Listener {
        juce::AudioProcessorValueTreeState &state;
        std::atomic<bool> dirty{true};
        explicit ParameterChanges(juce::AudioProcessorValueTreeState &s) : state(s) {
            for (const auto &spec : tea::parameterSpecs)
                state.addParameterListener(spec.id, this);
        }
        ~ParameterChanges() override {
            for (const auto &spec : tea::parameterSpecs)
                state.removeParameterListener(spec.id, this);
        }
        void parameterChanged(const juce::String &, float) override {
            dirty.store(true, std::memory_order_release);
        }
    } parameterChanges{parameters};
    std::array<float, tea::ParameterCount> appliedValues{};
    bool haveAppliedValues = false, appliedEditorVisible = false, appliedBypass = false;
    double appliedTempo = 120, hostBlockBeat = 0;
    bool hostBeatValid = false;
    std::optional<int64_t> hostSamplePosition;
    bool hostTransportPlaying = false;
    tea::GateEngine gate;
    tea::FastCleaner fastCleaner;
    tea::GateParameters gateParameters;
    bool hostBypassed = false;
    const float *sidechainPointers[2]{nullptr, nullptr};
    int sidechainChannels = 0;
    tea::PitchEngine pitch;
    tea::PitchParameters pitchParameters;
    tea::TeaComp comp;
    tea::TeaSat sat;
    tea::TeaDeEss deess;
    tea::TeaEQ eq;
    tea::TeaVerb verb;
    tea::TeaDelay delay;
    tea::TeaDrive drive;
    tea::ChainRoute processingOrder = tea::canonicalChainOrder,
                    requestedOrder = tea::canonicalChainOrder;
    bool haveRouting = false, customRouting = false, requestedCustomRouting = false,
         routingPending = false;
    int routingWarmup = 0, legacyOrder = 0, requestedLegacyOrder = 0;
    juce::SmoothedValue<float> routingBlend;
    tea::AnalyzerFIFO analyzer;
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampling, driveOversampling;
    Delay dryDelay, satDelay, hostBypassDelay, driveDelay;
    std::array<tea::EffectDelayLine, 2> gateKeyDelay;
    juce::AudioBuffer<float> gateAlignedKey;
    juce::AudioBuffer<float> dryBuffer, satDry, moduleDry, hostDryBuffer, driveDry, eqInput,
        verbDetector;
    juce::SmoothedValue<float> inputGain, outputGain, globalMix, satBlend, compBlend, deessBlend,
        hostResumeBlend, driveBlend;
    double currentRate = 48000;
    int maximumBlock = 512, satLatency = 0, driveLatency = 0, hostResumeWarmup = 0;
    int satWarmup = 0, driveWarmup = 0;
    float midiTarget = -1;
    std::array<bool, 128> heldNotes{};
    std::atomic<int> currentProgram{0};
    bool prepared = false, satWasRunning = false, compWasRunning = false, deessWasRunning = false,
         driveWasRunning = false, effectsWereBypassed = false;
    void updateDSP();
    void processHostBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &, bool);
    void processChunk(juce::AudioBuffer<float> &, bool, int sampleOffset);
    int latencyBefore(tea::ChainStage) const noexcept;
    void processGate(juce::AudioBuffer<float> &);
    void applyPendingRouting();
    void processEQ(juce::AudioBuffer<float> &);
    void processDrive(juce::AudioBuffer<float> &);
    void processSat(juce::AudioBuffer<float> &);
    void processComp(juce::AudioBuffer<float> &);
    void processDeEss(juce::AudioBuffer<float> &);
    void restoreState(const juce::ValueTree &);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TeaVoxProcessor)
};
