#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Presets.h"
#include <algorithm>
#include <cmath>

juce::AudioProcessorValueTreeState::ParameterLayout TeaVoxProcessor::createLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    for (const auto &s : tea::parameterSpecs) {
        const juce::ParameterID id{s.id, 1};
        switch (s.kind) {
        case tea::ParameterKind::Bool:
            layout.add(std::make_unique<juce::AudioParameterBool>(id, s.name, s.initial > 0.5f));
            break;
        case tea::ParameterKind::Int:
            layout.add(std::make_unique<juce::AudioParameterInt>(id, s.name, static_cast<int>(s.minimum),
                                                                 static_cast<int>(s.maximum),
                                                                 static_cast<int>(s.initial)));
            break;
        case tea::ParameterKind::Choice:
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                id, s.name, juce::StringArray::fromTokens(s.choices, "|", ""),
                static_cast<int>(s.initial)));
            break;
        case tea::ParameterKind::Float:
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                id, s.name, juce::NormalisableRange<float>{s.minimum, s.maximum, s.step, s.skew},
                s.initial, juce::AudioParameterFloatAttributes().withLabel(s.unit)));
            break;
        }
    }
    return layout;
}
TeaVoxProcessor::TeaVoxProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                         .withInput("Sidechain", juce::AudioChannelSet::stereo(), false)),
      parameters(*this, nullptr, "TeaVoxState", createLayout()) {
    for (size_t i = 0; i < raw.size(); ++i)
        raw[i] = parameters.getRawParameterValue(tea::parameterSpecs[i].id);
    (void)tea::factoryPresets();
}
bool TeaVoxProcessor::isBusesLayoutSupported(const BusesLayout &layout) const {
    const auto channels = layout.getMainOutputChannelSet();
    const auto key = layout.getChannelSet(true, 1);
    return (channels == juce::AudioChannelSet::mono() || channels == juce::AudioChannelSet::stereo()) &&
           layout.getMainInputChannelSet() == channels &&
           (key.isDisabled() || key == juce::AudioChannelSet::mono() ||
            key == juce::AudioChannelSet::stereo());
}
void TeaVoxProcessor::Delay::prepare(int delay) {
    length = std::max(0, delay);
    index = 0;
    for (auto &channel : ring)
        channel.assign(static_cast<size_t>(std::max(1, length)), 0);
}
void TeaVoxProcessor::Delay::reset() noexcept {
    for (auto &channel : ring)
        std::fill(channel.begin(), channel.end(), 0.f);
    index = 0;
}
void TeaVoxProcessor::Delay::process(juce::AudioBuffer<float> &input, juce::AudioBuffer<float> &output,
                                     int channels, int samples) {
    if (length == 0) {
        for (int c = 0; c < channels; ++c)
            output.copyFrom(c, 0, input, c, 0, samples);
        return;
    }
    for (int i = 0; i < samples; ++i) {
        for (int c = 0; c < channels; ++c) {
            auto &cell = ring[static_cast<size_t>(c)][static_cast<size_t>(index)];
            output.setSample(c, i, cell);
            cell = input.getSample(c, i);
        }
        if (++index == length)
            index = 0;
    }
}
void TeaVoxProcessor::prepareToPlay(double rate, int block) {
    haveAppliedValues = false;
    haveRouting = false;
    routingPending = false;
    routingWarmup = 0;
    currentRate = std::isfinite(rate) && rate >= 8000 ? rate : 48000;
    insertCleaner.prepare(currentRate, std::max(1, std::min(2, getMainBusNumInputChannels())));
    maximumBlock = std::max(32, block);
    gate.prepare(currentRate, maximumBlock);
    fastCleaner.prepare(currentRate);
    pitch.prepare(currentRate, maximumBlock);
    comp.prepare(currentRate, maximumBlock);
    deess.prepare(currentRate, maximumBlock);
    eq.prepare(currentRate, maximumBlock);
    verb.prepare(currentRate, maximumBlock);
    delay.prepare(currentRate, maximumBlock);
    analyzer.reset();
    const auto channels = static_cast<size_t>(std::max(1, std::min(2, getTotalNumOutputChannels())));
    oversampling = std::make_unique<juce::dsp::Oversampling<float>>(
        channels, 1, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
    oversampling->initProcessing(static_cast<size_t>(maximumBlock));
    oversampling->reset();
    satLatency = static_cast<int>(std::lround(oversampling->getLatencyInSamples()));
    sat.prepare(currentRate * 2, maximumBlock * 2);
    driveOversampling = std::make_unique<juce::dsp::Oversampling<float>>(
        channels, 1, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
    driveOversampling->initProcessing(static_cast<size_t>(maximumBlock));
    driveOversampling->reset();
    driveLatency = static_cast<int>(std::lround(driveOversampling->getLatencyInSamples()));
    drive.prepare(currentRate * 2, maximumBlock * 2);
    setLatencySamples(gate.latencySamples() + pitch.latencySamples() + satLatency + driveLatency);
    dryDelay.prepare(getLatencySamples());
    hostBypassDelay.prepare(getLatencySamples());
    satDelay.prepare(satLatency);
    driveDelay.prepare(driveLatency);
    for (auto &line : gateKeyDelay)
        line.prepare(size_t(getLatencySamples() + 4));
    gateAlignedKey.setSize(2, maximumBlock);
    dryBuffer.setSize(2, maximumBlock);
    satDry.setSize(2, maximumBlock);
    moduleDry.setSize(2, maximumBlock);
    hostDryBuffer.setSize(2, maximumBlock);
    driveDry.setSize(2, maximumBlock);
    eqInput.setSize(1, maximumBlock);
    verbDetector.setSize(2, maximumBlock);
    routingBlend.reset(currentRate, .01);
    routingBlend.setCurrentAndTargetValue(1);
    for (auto *smoother : {&inputGain, &outputGain, &globalMix, &satBlend, &compBlend, &deessBlend,
                           &hostResumeBlend, &driveBlend})
        smoother->reset(currentRate, 0.01);
    inputGain.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(value(tea::InputGain)));
    outputGain.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(value(tea::OutputGain)));
    globalMix.setCurrentAndTargetValue(value(tea::GlobalMix) * .01f);
    satBlend.setCurrentAndTargetValue(value(tea::SatEnabled));
    compBlend.setCurrentAndTargetValue(value(tea::CompEnabled));
    deessBlend.setCurrentAndTargetValue(value(tea::DeEssEnabled));
    hostResumeWarmup = 0;
    hostResumeBlend.setCurrentAndTargetValue(1);
    driveBlend.setCurrentAndTargetValue(value(tea::DriveEnabled));
    midiTarget = -1;
    heldNotes.fill(false);
    satWasRunning = compWasRunning = deessWasRunning = driveWasRunning = effectsWereBypassed = false;
    prepared = true;
    updateDSP();
}
void TeaVoxProcessor::releaseResources() {
    prepared = false;
}
void TeaVoxProcessor::reset() {
    insertCleaner.invalidatePreview();
    haveAppliedValues = false;
    haveRouting = false;
    routingPending = false;
    routingWarmup = 0;
    routingBlend.setCurrentAndTargetValue(1);
    fastCleaner.reset();
    meterCleanerReduction.store(0, std::memory_order_relaxed);
    gate.reset();
    pitch.reset();
    comp.reset();
    deess.reset();
    sat.reset();
    eq.reset();
    verb.reset();
    delay.reset();
    drive.reset();
    if (oversampling)
        oversampling->reset();
    if (driveOversampling)
        driveOversampling->reset();
    dryDelay.reset();
    hostBypassDelay.reset();
    satDelay.reset();
    driveDelay.reset();
    for (auto &line : gateKeyDelay)
        line.reset();
    analyzer.reset();
    midiTarget = -1;
    heldNotes.fill(false);
    satWasRunning = compWasRunning = deessWasRunning = driveWasRunning = effectsWereBypassed = false;
    hostResumeWarmup = 0;
    hostResumeBlend.setCurrentAndTargetValue(1);
    clearSpatialMeters();
    meterInput.store(0);
    meterOutput.store(0);
    meterComp.store(0);
    meterDeEss.store(0);
    meterPitch.store(-1);
    meterTarget.store(-1);
    meterConfidence.store(0);
    if (prepared)
        updateDSP();
}
void TeaVoxProcessor::updateDSP() {
    using namespace tea;
    double hostTempo = 120;
    if (auto *playhead = getPlayHead())
        if (auto position = playhead->getPosition())
            if (auto bpm = position->getBpm())
                if (std::isfinite(*bpm) && *bpm >= 20 && *bpm <= 400)
                    hostTempo = *bpm;
    const bool editor = editorVisible.load(std::memory_order_relaxed);
    const bool controlsChanged = parameterChanges.dirty.exchange(false, std::memory_order_acq_rel);
    if (!controlsChanged && haveAppliedValues && editor == appliedEditorVisible &&
        hostBypassed == appliedBypass && hostTempo == appliedTempo)
        return;
    for (size_t i = 0; i < appliedValues.size(); ++i)
        appliedValues[i] = raw[i]->load(std::memory_order_relaxed);
    haveAppliedValues = true;
    appliedEditorVisible = editor;
    appliedBypass = hostBypassed;
    appliedTempo = hostTempo;
    const auto value = [&](int index) { return appliedValues[static_cast<size_t>(index)]; };
    requestedCustomRouting = value(RoutingCustom) > .5f;
    requestedOrder = decodeChainOrder(int(value(RoutingOrder)));
    requestedLegacyOrder = int(value(ChainOrder));
    if (!haveRouting) {
        customRouting = requestedCustomRouting;
        processingOrder = requestedOrder;
        legacyOrder = requestedLegacyOrder;
        haveRouting = true;
    } else if (customRouting != requestedCustomRouting ||
               (requestedCustomRouting ? processingOrder != requestedOrder
                                       : legacyOrder != requestedLegacyOrder)) {
        routingPending = true;
        routingBlend.setTargetValue(0);
    } else if (routingPending) {
        routingPending = false;
        if (routingWarmup == 0)
            routingBlend.setTargetValue(1);
    }
    GateParameters g;
    g.enabled = value(GateEnabled) > .5f && !hostBypassed;
    g.thresholdDb = value(GateThreshold);
    g.hysteresisDb = value(GateHysteresis);
    g.rangeDb = value(GateRange);
    g.ratio = value(GateRatio);
    g.attackMs = value(GateAttack);
    g.holdMs = value(GateHold);
    g.releaseMs = value(GateRelease);
    g.kneeDb = value(GateKnee);
    g.lookaheadMs = value(GateLookahead);
    g.highpassHz = value(GateHighpass);
    g.lowpassHz = value(GateLowpass);
    g.stereoLink = value(GateLink) * .01f;
    g.sidechainGainDb = value(GateKeyGain);
    g.noiseMarginDb = value(GateMargin);
    g.mix = value(GateMix) * .01f;
    g.outputDb = value(GateOutput);
    g.detector = (int)value(GateDetector);
    g.adaptive = value(GateAdaptive) > .5f;
    g.learn = value(GateLearn) > .5f;
    g.listen = value(GateListen) > .5f;
    gateParameters = g;
    gate.setParameters(g);
    PitchParameters t;
    t.enabled = value(TuneEnabled) > .5f;
    t.analyseWhenBypassed = editor;
    t.key = static_cast<int>(value(TuneKey));
    t.scale = static_cast<int>(value(TuneScale));
    t.customMask = static_cast<std::uint16_t>(value(TuneMask));
    t.retuneMs = value(TuneSpeed);
    t.amount = value(TuneAmount) * .01f;
    t.humanize = value(TuneHumanize) * .01f;
    t.tracking = value(TuneTracking) * .01f;
    t.transposeSemitones = value(TuneTranspose);
    t.vibratoCents = value(TuneVibrato);
    t.vibratoRateHz = value(TuneVibratoRate);
    t.midiTargetMidi = value(TuneMidi) > .5f ? midiTarget : -1;
    pitchParameters = t;
    pitch.setParameters(t);
    constexpr float ratios[]{1.5f, 2, 3, 4, 6, 10, 100};
    constexpr float attacks[]{.03f, .1f, .3f, 1, 3, 10, 30};
    CompParameters c;
    c.enabled = true;
    c.thresholdDb = value(CompThreshold);
    c.ratio = ratios[juce::jlimit(0, 6, static_cast<int>(value(CompRatio)))];
    c.attackMs = attacks[juce::jlimit(0, 6, static_cast<int>(value(CompAttack)))];
    c.releaseMs = value(CompRelease);
    c.knee = static_cast<int>(value(CompKnee));
    c.makeupDb = value(CompMakeup);
    c.mix = value(CompMix) * .01f;
    c.feedback = value(CompType) > .5f;
    c.thrust = static_cast<int>(value(CompThrust));
    c.link = value(CompLink) * .01f;
    comp.setParameters(c);
    DeEssParameters d;
    d.enabled = true;
    d.frequencyHz = value(DeEssFrequency);
    d.thresholdDb = value(DeEssThreshold);
    d.rangeDb = value(DeEssRange);
    d.mode = static_cast<int>(value(DeEssMode));
    d.filter = static_cast<int>(value(DeEssFilter));
    d.listen = value(DeEssListen) > .5f;
    d.ratio = value(DeEssRatio);
    d.attackMs = value(DeEssAttack);
    d.releaseMs = value(DeEssRelease);
    deess.setParameters(d);
    SatParameters s;
    s.enabled = true;
    s.bands = static_cast<int>(value(SatBands)) + 1;
    s.masterDriveDb = value(SatDrive);
    s.mix = value(SatMix) * .01f;
    for (int i = 0; i < 5; ++i)
        s.crossovers[static_cast<size_t>(i)] = value(SatCross1 + i);
    for (int i = 0; i < 6; ++i) {
        const int start = SatB1Drive + i * 4;
        auto &band = s.band[static_cast<size_t>(i)];
        band.driveDb = value(start);
        band.mix = value(start + 1) * .01f;
        band.levelDb = value(start + 2);
        band.style = static_cast<int>(value(start + 3));
    }
    sat.setParameters(s);
    EqParameters e;
    e.enabled = value(EqEnabled) > .5f;
    for (int i = 0; i < 7; ++i) {
        const int start = EqB1Frequency + i * 4;
        auto &b = e.band[static_cast<size_t>(i)];
        b.frequencyHz = value(start);
        b.gainDb = value(start + 1);
        b.q = value(start + 2);
        b.type = static_cast<int>(value(start + 3));
    }
    eq.setParameters(e);
    VerbParameters v;
    v.enabled = value(VerbEnabled) > .5f;
    v.size = value(VerbSize) * .01f;
    v.decaySeconds = value(VerbDecay);
    v.predelayMs = value(VerbPredelay);
    v.dampingHz = value(VerbDamping);
    v.lowcutHz = value(VerbLowcut);
    v.width = value(VerbWidth) * .01f;
    v.duck = value(VerbDuck) * .01f;
    v.mix = value(VerbMix) * .01f;
    v.spectralDuck = value(VerbSpectralDuck) * .01f;
    v.tailEq = value(VerbTailEq) > .5f;
    v.tailLowcutHz = value(VerbTailLowcut);
    v.tailHighcutHz = value(VerbTailHighcut);
    v.tailBellHz = value(VerbTailBellFreq);
    v.tailBellGainDb = value(VerbTailBellGain);
    v.tailBellQ = value(VerbTailBellQ);
    for (int band = 0; band < 3; ++band)
        v.widthBands[band] = value(VerbWidthLow + band) * .01f;
    verb.setParameters(v);
    DelayParameters dl;
    dl.enabled = value(DelayEnabled) > .5f;
    dl.timeMs = value(DelayTime);
    dl.feedback = value(DelayFeedback) * .01f;
    dl.mix = value(DelayMix) * .01f;
    dl.mode = static_cast<int>(value(DelayMode));
    dl.lowcutHz = value(DelayLowcut);
    dl.highcutHz = value(DelayHighcut);
    dl.duck = value(DelayDuck) * .01f;
    dl.sync = value(DelaySync) > .5f;
    dl.division = static_cast<int>(value(DelayDivision));
    dl.tempoBpm = static_cast<float>(hostTempo);
    dl.throwEnabled = value(DelayThrowEnabled) > .5f;
    dl.throwBars = 1 << juce::jlimit(0, 2, int(value(DelayThrowLength)));
    for (int step = 0; step < 16; ++step)
        dl.throwSteps[step] = value(DelayThrow1 + step) * .01f;
    delay.setParameters(dl);
    DriveParameters dv;
    dv.enabled = true;
    dv.driveDb = value(DriveAmount);
    dv.toneHz = value(DriveTone);
    dv.bias = value(DriveBias);
    dv.outputDb = value(DriveOutput);
    dv.mix = value(DriveMix) * .01f;
    dv.style = static_cast<int>(value(DriveStyle));
    drive.setParameters(dv);
    driveBlend.setTargetValue(value(DriveEnabled));
    inputGain.setTargetValue(juce::Decibels::decibelsToGain(value(InputGain)));
    outputGain.setTargetValue(juce::Decibels::decibelsToGain(value(OutputGain)));
    globalMix.setTargetValue(value(GlobalMix) * .01f);
    satBlend.setTargetValue(value(SatEnabled));
    compBlend.setTargetValue(value(CompEnabled));
    deessBlend.setTargetValue(value(DeEssEnabled));
}
void TeaVoxProcessor::applyPendingRouting() {
    if (!routingPending || routingBlend.isSmoothing() || routingBlend.getCurrentValue() > 0)
        return;
    customRouting = requestedCustomRouting;
    processingOrder = requestedOrder;
    legacyOrder = requestedLegacyOrder;
    routingPending = false;
    fastCleaner.reset();
    meterCleanerReduction.store(0, std::memory_order_relaxed);
    gate.reset();
    pitch.reset();
    comp.reset();
    deess.reset();
    sat.reset();
    eq.reset();
    verb.reset();
    delay.reset();
    drive.reset();
    if (oversampling)
        oversampling->reset();
    if (driveOversampling)
        driveOversampling->reset();
    satDelay.reset();
    driveDelay.reset();
    satWasRunning = compWasRunning = deessWasRunning = driveWasRunning = false;
    // The dry paths continue uninterrupted while the new graph fills every
    // fixed-latency stage. Then a 10 ms ramp brings the wet graph back.
    routingWarmup = getLatencySamples();
    routingBlend.setCurrentAndTargetValue(0);
}
void TeaVoxProcessor::processGate(juce::AudioBuffer<float> &b) {
    gate.process(b.getArrayOfWritePointers(), b.getNumChannels(), b.getNumSamples(),
                 value(tea::GateExternal) > .5f ? sidechainPointers : nullptr,
                 value(tea::GateExternal) > .5f ? sidechainChannels : 0);
    meterGateInput.store(gate.inputDb());
    meterGateDetector.store(gate.detectorDb());
    meterGateReduction.store(gate.reductionDb());
    meterGateNoise.store(gate.noiseFloorDb());
    meterGateThreshold.store(gate.effectiveThresholdDb());
    gateOpen.store(gate.isOpen());
}
void TeaVoxProcessor::processComp(juce::AudioBuffer<float> &b) {
    if (!compBlend.isSmoothing() && compBlend.getCurrentValue() == 0) {
        compWasRunning = false;
        return;
    }
    if (!compWasRunning)
        comp.reset();
    const int n = b.getNumSamples(), channels = b.getNumChannels();
    for (int c = 0; c < channels; ++c)
        moduleDry.copyFrom(c, 0, b, c, 0, n);
    comp.process(b.getArrayOfWritePointers(), channels, n);
    for (int i = 0; i < n; ++i) {
        const float mix = compBlend.getNextValue();
        for (int c = 0; c < channels; ++c)
            b.setSample(
                c, i, moduleDry.getSample(c, i) + mix * (b.getSample(c, i) - moduleDry.getSample(c, i)));
    }
    // Finishing a fade within this chunk must also retire the running state.
    compWasRunning = compBlend.isSmoothing() || compBlend.getCurrentValue() > 0;
}
void TeaVoxProcessor::processDeEss(juce::AudioBuffer<float> &b) {
    if (!deessBlend.isSmoothing() && deessBlend.getCurrentValue() == 0) {
        deessWasRunning = false;
        return;
    }
    if (!deessWasRunning)
        deess.reset();
    const int n = b.getNumSamples(), channels = b.getNumChannels();
    for (int c = 0; c < channels; ++c)
        moduleDry.copyFrom(c, 0, b, c, 0, n);
    deess.process(b.getArrayOfWritePointers(), channels, n);
    for (int i = 0; i < n; ++i) {
        const float mix = deessBlend.getNextValue();
        for (int c = 0; c < channels; ++c)
            b.setSample(
                c, i, moduleDry.getSample(c, i) + mix * (b.getSample(c, i) - moduleDry.getSample(c, i)));
    }
    deessWasRunning = deessBlend.isSmoothing() || deessBlend.getCurrentValue() > 0;
}
void TeaVoxProcessor::processSat(juce::AudioBuffer<float> &b) {
    const int n = b.getNumSamples(), channels = b.getNumChannels();
    satDelay.process(b, satDry, channels, n);
    const bool running = satBlend.isSmoothing() || satBlend.getCurrentValue() > 0;
    if (running) {
        if (!satWasRunning) {
            oversampling->reset();
            sat.reset();
            // A newly enabled FIR has no pre-event samples. Keep the delayed
            // dry path until its centre tap reaches the output.
            satWarmup = satBlend.getCurrentValue() == 0 ? satLatency : 0;
        }
        juce::dsp::AudioBlock<float> block(b);
        auto up = oversampling->processSamplesUp(block);
        float *ptrs[2]{up.getChannelPointer(0), channels > 1 ? up.getChannelPointer(1) : nullptr};
        sat.process(ptrs, channels, static_cast<int>(up.getNumSamples()));
        oversampling->processSamplesDown(block);
        for (int i = 0; i < n; ++i) {
            const float mix = satWarmup > 0 ? (--satWarmup, 0.f) : satBlend.getNextValue();
            for (int c = 0; c < channels; ++c)
                b.setSample(c, i,
                            satDry.getSample(c, i) + mix * (b.getSample(c, i) - satDry.getSample(c, i)));
        }
    } else
        for (int c = 0; c < channels; ++c)
            b.copyFrom(c, 0, satDry, c, 0, n);
    satWasRunning = satBlend.isSmoothing() || satBlend.getCurrentValue() > 0;
}
void TeaVoxProcessor::processEQ(juce::AudioBuffer<float> &b) {
    const int n = b.getNumSamples(), channels = b.getNumChannels();
    const bool analyse = eqAnalyzerVisible.load(std::memory_order_relaxed);
    if (analyse)
        for (int i = 0; i < n; ++i)
            eqInput.setSample(
                0, i, channels > 1 ? (b.getSample(0, i) + b.getSample(1, i)) * .5f : b.getSample(0, i));
    eq.process(b.getArrayOfWritePointers(), channels, n);
    if (analyse)
        for (int i = 0; i < n; ++i)
            analyzer.push(eqInput.getSample(0, i), channels > 1
                                                       ? (b.getSample(0, i) + b.getSample(1, i)) * .5f
                                                       : b.getSample(0, i));
}
void TeaVoxProcessor::processDrive(juce::AudioBuffer<float> &b) {
    const int n = b.getNumSamples(), channels = b.getNumChannels();
    driveDelay.process(b, driveDry, channels, n);
    const bool running = driveBlend.isSmoothing() || driveBlend.getCurrentValue() > 0;
    if (running) {
        if (!driveWasRunning) {
            driveOversampling->reset();
            drive.reset();
            driveWarmup = driveBlend.getCurrentValue() == 0 ? driveLatency : 0;
        }
        juce::dsp::AudioBlock<float> block(b);
        auto up = driveOversampling->processSamplesUp(block);
        float *ptrs[2]{up.getChannelPointer(0), channels > 1 ? up.getChannelPointer(1) : nullptr};
        drive.process(ptrs, channels, static_cast<int>(up.getNumSamples()));
        driveOversampling->processSamplesDown(block);
        for (int i = 0; i < n; ++i) {
            const float blend = driveWarmup > 0 ? (--driveWarmup, 0.f) : driveBlend.getNextValue();
            for (int c = 0; c < channels; ++c)
                b.setSample(c, i,
                            driveDry.getSample(c, i) +
                                blend * (b.getSample(c, i) - driveDry.getSample(c, i)));
        }
    } else
        for (int c = 0; c < channels; ++c)
            b.copyFrom(c, 0, driveDry, c, 0, n);
    driveWasRunning = driveBlend.isSmoothing() || driveBlend.getCurrentValue() > 0;
}
double TeaVoxProcessor::getTailLengthSeconds() const {
    double tail = currentRate > 0 ? getLatencySamples() / currentRate : 0;
    if (value(tea::VerbEnabled) > .5f)
        tail += value(tea::VerbDecay) * 1.5 + value(tea::VerbPredelay) * .001;
    if (value(tea::DelayEnabled) > .5f) {
        const double feedback =
            std::clamp(static_cast<double>(value(tea::DelayFeedback)) * .01, 0.0, .95);
        // Four beats at the slowest supported20BPM can require12seconds.
        const double seconds = value(tea::DelaySync) > .5f ? 12.0 : value(tea::DelayTime) * .001;
        tail += seconds * (feedback > 0 ? std::ceil(std::log(.001) / std::log(feedback)) + 1 : 1);
    }
    return tail + .1;
}
int TeaVoxProcessor::latencyBefore(tea::ChainStage destination) const noexcept {
    if (!customRouting)
        return destination == tea::ChainStage::Gate ? 0 : getLatencySamples();
    int latency = 0;
    for (auto stage : processingOrder) {
        if (stage == destination)
            break;
        switch (stage) {
        case tea::ChainStage::Gate:
            latency += gate.latencySamples();
            break;
        case tea::ChainStage::Tune:
            latency += pitch.latencySamples();
            break;
        case tea::ChainStage::Sat:
            latency += satLatency;
            break;
        case tea::ChainStage::Drive:
            latency += driveLatency;
            break;
        default:
            break;
        }
    }
    return latency;
}
void TeaVoxProcessor::processChunk(juce::AudioBuffer<float> &b, bool bypassed, int sampleOffset) {
    const int channels = b.getNumChannels(), n = b.getNumSamples();
    float inputPeak = 0, outputPeak = 0;
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < channels; ++c) {
            const float x = b.getSample(c, i);
            b.setSample(c, i, std::isfinite(x) ? juce::jlimit(-32.f, 32.f, x) : 0.f);
        }
    hostBypassDelay.process(b, hostDryBuffer, channels, n);
    // Preserve the original input in the host-bypass delay before substituting
    // cleaned source audio. Split MIDI chunks keep exact host sample offsets.
    if (!bypassed)
        insertCleaner.process(b.getArrayOfWritePointers(), channels, n,
                              hostSamplePosition
                                  ? std::optional<int64_t>(*hostSamplePosition + sampleOffset)
                                  : std::nullopt,
                              hostTransportPlaying);
    for (int i = 0; i < n; ++i) {
        const float gain = inputGain.getNextValue();
        for (int c = 0; c < channels; ++c) {
            const float x = b.getSample(c, i) * gain;
            b.setSample(c, i, x);
            inputPeak = std::max(inputPeak, std::abs(x));
        }
    }
    dryDelay.process(b, dryBuffer, channels, n);
    fastCleaner.setParameters(value(tea::CleanerFastEnabled) > .5f && !bypassed,
                              value(tea::CleanerFastReduction), value(tea::CleanerFastThreshold));
    fastCleaner.process(b.getArrayOfWritePointers(), channels, n);
    meterCleanerReduction.store(bypassed ? 0.f : fastCleaner.reductionDb(), std::memory_order_relaxed);
    if (hostBeatValid)
        delay.syncTransport(hostBlockBeat + (sampleOffset - latencyBefore(tea::ChainStage::Delay)) /
                                                currentRate * appliedTempo / 60.0);
    // A gate moved after pitch/oversampling must see an equally delayed
    // external key. Rings are allocated in prepare and keep raw-key history.
    const float keyDistance = float(latencyBefore(tea::ChainStage::Gate) + 1);
    if (sidechainChannels > 0) {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i) {
                gateKeyDelay[c].push(
                    c < sidechainChannels && sidechainPointers[c] ? sidechainPointers[c][i] : 0.f);
                gateAlignedKey.setSample(c, i, gateKeyDelay[c].read(keyDistance));
            }
    } else
        for (auto &line : gateKeyDelay)
            line.reset();
    for (int c = 0; c < 2; ++c)
        sidechainPointers[c] = c < sidechainChannels ? gateAlignedKey.getReadPointer(c) : nullptr;
    if (!routingPending && routingWarmup == 0)
        routingBlend.setTargetValue(1);
    if (!customRouting || bypassed)
        processGate(b);
    if (bypassed) {
        clearSpatialMeters();
        hostResumeWarmup = customRouting ? getLatencySamples() : satLatency + driveLatency;
        hostResumeBlend.setCurrentAndTargetValue(0);
        auto bypassPitch = pitchParameters;
        bypassPitch.enabled = false;
        pitch.setParameters(bypassPitch);
        pitch.process(b.getArrayOfWritePointers(), channels, n);
        satDelay.process(b, satDry, channels, n);
        driveDelay.process(b, driveDry, channels, n);
        satWasRunning = compWasRunning = deessWasRunning = driveWasRunning = false;
        effectsWereBypassed = true;
        for (int c = 0; c < channels; ++c)
            b.copyFrom(c, 0, hostDryBuffer, c, 0, n);
        meterInput.store(inputPeak, std::memory_order_relaxed);
        meterOutput.store(b.getMagnitude(0, n), std::memory_order_relaxed);
        meterPitch.store(pitch.detectedMidi(), std::memory_order_relaxed);
        meterTarget.store(pitch.targetMidi(), std::memory_order_relaxed);
        meterConfidence.store(pitch.confidence(), std::memory_order_relaxed);
        return;
    }
    hostResumeBlend.setTargetValue(1);
    if (effectsWereBypassed) {
        verb.reset();
        delay.reset();
        drive.reset();
        eq.reset();
        effectsWereBypassed = false;
    }
    const bool spectral = value(tea::VerbSpectralDuck) > 0;
    bool detectorCaptured = false, verbProcessed = false;
    const auto runDelay = [&] {
        if (spectral && !verbProcessed) {
            for (int c = 0; c < channels; ++c)
                verbDetector.copyFrom(c, 0, b, c, 0, n);
            detectorCaptured = true;
        }
        delay.process(b.getArrayOfWritePointers(), channels, n);
    };
    const auto runVerb = [&] {
        verb.process(b.getArrayOfWritePointers(), channels, n,
                     spectral ? (detectorCaptured ? verbDetector.getArrayOfReadPointers()
                                                  : b.getArrayOfReadPointers())
                              : nullptr);
        verbProcessed = true;
    };
    if (customRouting) {
        for (auto stage : processingOrder) {
            if (stage != tea::ChainStage::Delay && stage != tea::ChainStage::Verb)
                detectorCaptured = false;
            switch (stage) {
            case tea::ChainStage::Gate:
                processGate(b);
                break;
            case tea::ChainStage::Tune:
                pitch.process(b.getArrayOfWritePointers(), channels, n);
                break;
            case tea::ChainStage::EQ:
                processEQ(b);
                break;
            case tea::ChainStage::Comp:
                processComp(b);
                break;
            case tea::ChainStage::DeEss:
                processDeEss(b);
                break;
            case tea::ChainStage::Sat:
                processSat(b);
                break;
            case tea::ChainStage::Drive:
                processDrive(b);
                break;
            case tea::ChainStage::Delay:
                runDelay();
                break;
            case tea::ChainStage::Verb:
                runVerb();
                break;
            }
        }
    } else {
        pitch.process(b.getArrayOfWritePointers(), channels, n);
        processEQ(b);
        switch (legacyOrder) {
        case 1:
            processComp(b);
            processDeEss(b);
            processSat(b);
            break;
        case 2:
            processSat(b);
            processComp(b);
            processDeEss(b);
            break;
        default:
            processDeEss(b);
            processComp(b);
            processSat(b);
            break;
        }
        processDrive(b);
        runDelay();
        runVerb();
    }
    meterThrowStep.store(delay.throwStep(), std::memory_order_relaxed);
    const auto reduction = verb.spectralReductionDb();
    const auto stereo = verb.wetStereoRms();
    for (int band = 0; band < 3; ++band)
        spectralReduction[band].store(reduction[band], std::memory_order_relaxed);
    for (int c = 0; c < 2; ++c)
        wetStereo[c].store(stereo[c], std::memory_order_relaxed);
    delayDuckReduction.store(delay.duckReductionDb(), std::memory_order_relaxed);
    for (int i = 0; i < n; ++i) {
        const float route = routingWarmup > 0 ? (--routingWarmup, 0.f) : routingBlend.getNextValue();
        const float mix = globalMix.getNextValue() * route;
        const float gain = outputGain.getNextValue();
        const float resume =
            hostResumeWarmup > 0 ? (--hostResumeWarmup, 0.f) : hostResumeBlend.getNextValue();
        for (int c = 0; c < channels; ++c) {
            // Reordering bypasses only the graph. Global trims still apply.
            const float dry = dryBuffer.getSample(c, i), rawInput = hostDryBuffer.getSample(c, i);
            float y = (dry + mix * (b.getSample(c, i) - dry)) * gain;
            y = std::isfinite(y) ? juce::jlimit(-32.f, 32.f, y) : 0.f;
            b.setSample(c, i, rawInput + resume * (y - rawInput));
        }
    }
    outputPeak = b.getMagnitude(0, n);
    meterInput.store(inputPeak, std::memory_order_relaxed);
    meterOutput.store(outputPeak, std::memory_order_relaxed);
    meterComp.store(value(tea::CompEnabled) > .5f ? comp.gainReductionDb() : 0,
                    std::memory_order_relaxed);
    meterDeEss.store(value(tea::DeEssEnabled) > .5f ? deess.gainReductionDb() : 0,
                     std::memory_order_relaxed);
    meterPitch.store(pitch.detectedMidi(), std::memory_order_relaxed);
    meterTarget.store(pitch.targetMidi(), std::memory_order_relaxed);
    meterConfidence.store(pitch.confidence(), std::memory_order_relaxed);
}
void TeaVoxProcessor::processHostBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midi,
                                       bool bypassed) {
    juce::ScopedNoDenormals noDenormals;
    const int channels = std::min({2, getMainBusNumInputChannels(), buffer.getNumChannels()});
    const int samples = buffer.getNumSamples();
    // Optional sidechain occupies input channels beyond the main output; never clear it before
    // detection.
    for (int c = channels; c < getTotalNumOutputChannels() && c < buffer.getNumChannels(); ++c)
        buffer.clear(c, 0, samples);
    if (!prepared || channels < 1) {
        midi.clear();
        return;
    }
    hostBypassed = bypassed;
    updateDSP();
    // The throw follows source time at the delay's chosen graph position.
    // Standalone (or a stopped host) free-runs at the fallback 120 BPM.
    hostBeatValid = false;
    hostSamplePosition.reset();
    hostTransportPlaying = false;
    if (auto *playhead = getPlayHead())
        if (auto p = playhead->getPosition()) {
            hostTransportPlaying = p->getIsPlaying();
            if (auto sample = p->getTimeInSamples())
                hostSamplePosition = *sample;
            if (hostTransportPlaying)
                if (auto beat = p->getPpqPosition())
                    if (std::isfinite(*beat)) {
                        hostBlockBeat = *beat;
                        hostBeatValid = true;
                    }
        }
    // A stop can arrive in an empty block. Bypassed chunks skip the cleaner.
    // Neither may bridge an old take into a fresh transport timeline.
    if (bypassed || !hostTransportPlaying || !hostSamplePosition)
        insertCleaner.invalidatePreview();
    auto key = getBusBuffer(buffer, true, 1);
    sidechainChannels = key.getNumChannels();
    int position = 0;
    const auto renderUntil = [&](int end) {
        while (position < end) {
            // Routing boundaries live on the sample clock, like MIDI offsets.
            // Split only while a graph switch is in flight.
            int n = std::min(maximumBlock, end - position);
            if (!bypassed) {
                applyPendingRouting();
                if (routingWarmup > 0)
                    n = std::min(n, routingWarmup);
                else if (routingPending && routingBlend.isSmoothing())
                    n = std::min(n, routingBlend.getNumSamplesToReachTarget());
            }
            float *ptrs[]{buffer.getWritePointer(0, position),
                          channels > 1 ? buffer.getWritePointer(1, position) : nullptr};
            juce::AudioBuffer<float> chunk(ptrs, channels, n);
            for (int c = 0; c < 2; ++c)
                sidechainPointers[c] = c < sidechainChannels ? key.getReadPointer(c, position) : nullptr;
            processChunk(chunk, bypassed, position);
            position += n;
        }
    };
    for (const auto event : midi) {
        // Inspect short messages directly: constructing a MidiMessage can allocate for SysEx.
        if (event.numBytes != 3)
            continue;
        const auto *bytes = event.data;
        const int type = bytes[0] & 0xf0;
        const bool note = type == 0x80 || type == 0x90;
        const bool allOff = type == 0xb0 && (bytes[1] == 120 || bytes[1] == 123);
        if ((!note && !allOff) || bytes[1] > 127 || bytes[2] > 127)
            continue;
        renderUntil(juce::jlimit(position, samples, event.samplePosition));
        if (allOff) {
            heldNotes.fill(false);
            midiTarget = -1;
        } else if (type == 0x90 && bytes[2] > 0) {
            heldNotes[bytes[1]] = true;
            midiTarget = static_cast<float>(bytes[1]);
        } else {
            heldNotes[bytes[1]] = false;
            midiTarget = -1;
            for (int i = 127; i >= 0; --i)
                if (heldNotes[static_cast<size_t>(i)]) {
                    midiTarget = static_cast<float>(i);
                    break;
                }
        }
        pitchParameters.midiTargetMidi = value(tea::TuneMidi) > .5f ? midiTarget : -1;
        pitch.setParameters(pitchParameters);
    }
    renderUntil(samples);
    midi.clear();
}
void TeaVoxProcessor::processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midi) {
    processHostBlock(buffer, midi, false);
}
void TeaVoxProcessor::processBlockBypassed(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midi) {
    processHostBlock(buffer, midi, true);
}
int TeaVoxProcessor::getNumPrograms() {
    return static_cast<int>(tea::factoryPresets().size());
}
const juce::String TeaVoxProcessor::getProgramName(int i) {
    return juce::isPositiveAndBelow(i, getNumPrograms())
               ? tea::factoryPresets()[static_cast<size_t>(i)].name
               : juce::String{};
}
void TeaVoxProcessor::setCurrentProgram(int index) {
    if (!juce::isPositiveAndBelow(index, getNumPrograms()))
        return;
    for (const auto &s : tea::parameterSpecs) {
        if (juce::String(s.id) == "tune.key" || juce::String(s.id) == "tune.scale" ||
            juce::String(s.id) == "tune.customMask")
            continue;
        if (auto *p = parameters.getParameter(s.id))
            p->setValueNotifyingHost(p->convertTo0to1(s.initial));
    }
    for (const auto &setting : tea::factoryPresets()[static_cast<size_t>(index)].values)
        if (auto *p = parameters.getParameter(setting.id))
            p->setValueNotifyingHost(p->convertTo0to1(setting.value));
    currentProgram.store(index, std::memory_order_relaxed);
}
void TeaVoxProcessor::getStateInformation(juce::MemoryBlock &destination) {
    auto state = parameters.copyState();
    const auto cleanup = insertCleaner.snapshot();
    if (cleanup.file.existsAsFile()) {
        state.setProperty("neuralCleanupFile", cleanup.file.getFullPathName(), nullptr);
        state.setProperty("neuralCleanupStart", cleanup.startSeconds, nullptr);
    }
    state.setProperty("factoryProgram", getCurrentProgram(), nullptr);
    state.setProperty("factoryCatalogVersion", 2, nullptr);
    state.setProperty("brand", "Methane Co: Project Imitatio Dei", nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destination);
}
void TeaVoxProcessor::restoreState(const juce::ValueTree &state) {
    if (!state.isValid() || state.getType() != parameters.state.getType())
        return;
    // A saved preset is a snapshot. Parameters introduced after that snapshot
    // take their defaults, rather than inheriting effects from the previous sound.
    for (const auto &spec : tea::parameterSpecs)
        if (auto *p = parameters.getParameter(spec.id))
            p->setValueNotifyingHost(p->convertTo0to1(spec.initial));
    for (const auto child : state) {
        const auto id = child.getProperty("id").toString();
        if (auto *p = parameters.getParameter(id)) {
            const float v = static_cast<float>(child.getProperty("value"));
            if (std::isfinite(v))
                p->setValueNotifyingHost(p->convertTo0to1(
                    juce::jlimit(p->getNormalisableRange().start, p->getNormalisableRange().end, v)));
        }
    }
    const int maximumProgram = static_cast<int>(state.getProperty("factoryCatalogVersion", 1)) >= 2
                                   ? getNumPrograms() - 1
                                   : juce::jmin(11, getNumPrograms() - 1);
    currentProgram.store(
        juce::jlimit(0, maximumProgram, static_cast<int>(state.getProperty("factoryProgram", 0))),
        std::memory_order_relaxed);
}
void TeaVoxProcessor::setStateInformation(const void *data, int size) {
    if (size <= 0 || size > 1024 * 1024)
        return;
    if (auto xml = getXmlFromBinary(data, size)) {
        auto state = juce::ValueTree::fromXml(*xml);
        if (!state.isValid() || state.getType() != parameters.state.getType())
            return;
        restoreState(state);
        const auto path = state.getProperty("neuralCleanupFile").toString();
        if (path.isNotEmpty())
            insertCleaner.restore(juce::File(path),
                                  double(state.getProperty("neuralCleanupStart", 0.0)));
        else
            insertCleaner.clear();
    }
}
bool TeaVoxProcessor::saveUserPreset(const juce::File &file) {
    auto state = parameters.copyState();
    state.setProperty("factoryProgram", getCurrentProgram(), nullptr);
    state.setProperty("factoryCatalogVersion", 2, nullptr);
    state.setProperty("brand", "Methane Co: Project Imitatio Dei", nullptr);
    auto xml = state.createXml();
    return xml && xml->writeTo(file);
}
bool TeaVoxProcessor::loadUserPreset(const juce::File &file) {
    if (!file.existsAsFile() || file.getSize() > 1024 * 1024)
        return false;
    auto xml = juce::XmlDocument::parse(file);
    if (!xml || xml->getTagName() != parameters.state.getType().toString())
        return false;
    restoreState(juce::ValueTree::fromXml(*xml));
    return true;
}
juce::AudioProcessorEditor *TeaVoxProcessor::createEditor() {
    return new TeaVoxEditor(*this);
}
juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter() {
    return new TeaVoxProcessor();
}
