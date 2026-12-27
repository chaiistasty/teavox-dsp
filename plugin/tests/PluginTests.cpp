#include "PluginProcessor.h"
#include "ChainRouting.h"
#include "VocalCleanerPanel.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_graphics/juce_graphics.h>
#include <iostream>
#include <cmath>
#include <ctime>
#include <limits>
#include <stdexcept>
#include <set>

namespace {
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}
void set(TeaVoxProcessor &p, const char *id, float value) {
    auto *parameter = p.parameters.getParameter(id);
    require(parameter != nullptr, "Missing host parameter");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}
void disable(TeaVoxProcessor &p) {
    for (const auto *id : {"tune.enabled", "comp.enabled", "sat.enabled", "deess.enabled", "eq.enabled",
                           "drive.enabled", "delay.enabled", "verb.enabled"})
        set(p, id, 0);
    set(p, "inputGain", 0);
    set(p, "outputGain", 0);
    set(p, "mix", 100);
}
void process(TeaVoxProcessor &p, juce::AudioBuffer<float> &b) {
    juce::MidiBuffer midi;
    p.processBlock(b, midi);
}

void hostTempoAndAutomationRemainLive() {
    struct Head final : juce::AudioPlayHead {
        double bpm = 60;
        juce::Optional<PositionInfo> getPosition() const override {
            PositionInfo p;
            p.setBpm(bpm);
            return p;
        }
    } head;
    TeaVoxProcessor p;
    disable(p);
    set(p, "delay.enabled", 1);
    set(p, "delay.mode", 0);
    set(p, "delay.mix", 100);
    set(p, "delay.feedback", 0);
    set(p, "delay.duck", 0);
    set(p, "delay.sync", 1);
    set(p, "delay.division", 3);
    p.setPlayHead(&head);
    p.prepareToPlay(48000, 128);
    juce::AudioBuffer<float> b(2, 128);
    const auto echo = [&]() {
        int at = -1, position = 0;
        float peak = 0;
        for (int j = 0; j < 600; ++j) {
            b.clear();
            if (j == 0)
                b.setSample(0, 0, .5f);
            process(p, b);
            for (int i = 0; i < 128; ++i, ++position)
                if (std::abs(b.getSample(0, i)) > peak) {
                    peak = std::abs(b.getSample(0, i));
                    at = position;
                }
        }
        std::cout << "TEMPO " << head.bpm << " peak=" << peak << " sample=" << at
                  << " latency=" << p.getLatencySamples() << "\n";
        return peak > .001f ? at : -1;
    };
    for (int j = 0; j < 750; ++j) {
        b.clear();
        process(p, b);
    }
    require(std::abs(echo() - (48000 + p.getLatencySamples())) < 20,
            "Initial host tempo is not used for delay sync");
    head.bpm = 120;
    for (int j = 0; j < 750; ++j) {
        b.clear();
        process(p, b);
    }
    require(std::abs(echo() - (24000 + p.getLatencySamples())) < 20,
            "Unchanged controls hid a live host-tempo change");
    set(p, "delay.enabled", 0);
    set(p, "inputGain", -6);
    for (int j = 0; j < 600; ++j) {
        for (int c = 0; c < 2; ++c)
            juce::FloatVectorOperations::fill(b.getWritePointer(c), .2f, 128);
        process(p, b);
    }
    require(std::abs(b.getSample(0, 100) - .2f * juce::Decibels::decibelsToGain(-6.f)) < .0001f,
            "Cached controls ignored gain automation or module toggle");
    p.setPlayHead(nullptr);
}
void advancedDisclosureRetainsControls() {
    TeaVoxProcessor p;
    std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
    editor->setVisible(true);
    const auto find = [&](auto &&self, juce::Component &c, const juce::String &name) -> juce::Button * {
        if (auto *b = dynamic_cast<juce::Button *>(&c); b && b->getButtonText() == name)
            return b;
        for (auto *child : c.getChildren())
            if (auto *b = self(self, *child, name))
                return b;
        return nullptr;
    };
    const auto count = [&](auto &&self, juce::Component &c) -> int {
        if (!c.isVisible())
            return 0;
        int n = dynamic_cast<juce::Slider *>(&c) ? 1 : 0;
        for (auto *child : c.getChildren())
            n += self(self, *child);
        return n;
    };
    set(p, "tune.tracking", 73);
    set(p, "gate.lookahead", 8);
    for (const auto *name :
         {"TeaTune", "TeaComp", "TeaDeEss", "TeaSat", "TeaVerb", "TeaDelay", "TeaDrive", "TeaGate"}) {
        auto *tab = find(find, *editor, name);
        require(tab && tab->onClick, "Missing effect navigation");
        tab->onClick();
        auto *advanced = find(find, *editor, "Advanced");
        require(advanced && advanced->isVisible() && !advanced->getToggleState(),
                "Effect does not start in essentials");
        const int basic = count(count, *editor);
        advanced->onClick();
        require(advanced->getToggleState() && count(count, *editor) > basic,
                "Advanced controls remain hidden");
        advanced->onClick();
        require(!advanced->getToggleState() && count(count, *editor) == basic,
                "Essentials did not restore compact controls");
        require(std::abs(p.parameters.getRawParameterValue("tune.tracking")->load() - 73) < .01f &&
                    std::abs(p.parameters.getRawParameterValue("gate.lookahead")->load() - 8) < .01f,
                "Disclosure changes audio parameters");
    }
}
void controlInfoHelp() {
    TeaVoxProcessor p;
    p.prepareToPlay(48000, 128);
    std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
    std::set<juce::Slider *> sliders;
    const auto inspect = [&](auto &&self, juce::Component &c) -> void {
        if (auto *toggle = dynamic_cast<juce::ToggleButton *>(&c))
            if (auto *parent = toggle->getParentComponent())
                for (auto *sibling : parent->getChildren())
                    if (sibling != toggle && sibling->getName().startsWith("About "))
                        require(!toggle->getBounds().intersects(sibling->getBounds()),
                                "Bypass switch and info button overlap");
        if (auto *slider = dynamic_cast<juce::Slider *>(&c)) {
            const auto help = slider->getDescription();
            require(help.length() > 30, "Knob lacks accessible explanatory help");
            require(slider->getTooltip().isEmpty(), "Knob still exposes redundant hover help");
            bool readout = false;
            for (auto *child : slider->getChildren())
                if (auto *label = dynamic_cast<juce::Label *>(child)) {
                    readout = true;
                    require(label->getTooltip().isEmpty(), "Value readout still exposes hover help");
                }
            require(slider->getTextBoxPosition() == juce::Slider::NoTextBox || readout,
                    "Knob has no editable readout");
            sliders.insert(slider);
        }
        for (auto *child : c.getChildren())
            self(self, *child);
    };
    for (const auto *name : {"TeaTune", "TeaComp", "TeaSat", "TeaDeEss", "TeaVerb", "TeaDelay",
                             "TeaDrive", "TeaEQ", "TeaGate", "Tealy"}) {
        const auto select = [&](auto &&self, juce::Component &c) -> bool {
            if (auto *b = dynamic_cast<juce::Button *>(&c); b && b->getButtonText() == name) {
                if (b->onClick)
                    b->onClick();
                return true;
            }
            for (auto *child : c.getChildren())
                if (self(self, *child))
                    return true;
            return false;
        };
        require(select(select, *editor), "Missing page in control-help audit");
        inspect(inspect, *editor);
    }
    require(sliders.size() >= 60, "Control help audit did not reach all module controls");
    std::cout << "EXPLICIT_INFO_HELP " << sliders.size()
              << " knobs/faders and their editable readouts\n";
}

void effectVisualizers() {
    TeaVoxProcessor p;
    std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
    editor->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    editor->setVisible(true);
    const auto find = [&](auto &&self, juce::Component &c, const juce::String &id) -> juce::Component * {
        if (c.getComponentID() == id)
            return &c;
        for (auto *child : c.getChildren())
            if (auto *match = self(self, *child, id))
                return match;
        return nullptr;
    };
    for (const auto &entry :
         std::initializer_list<std::pair<const char *, const char *>>{{"TeaComp", "comp"},
                                                                      {"TeaDeEss", "deess"},
                                                                      {"TeaSat", "sat"},
                                                                      {"TeaDrive", "drive"},
                                                                      {"TeaGate", "gate"},
                                                                      {"TeaDelay", "delay"},
                                                                      {"TeaVerb", "verb"}}) {
        auto *tab = dynamic_cast<juce::Button *>(find(find, *editor, entry.first));
        require(tab && tab->onClick, "Missing effect tab");
        tab->onClick();
        auto *plot = find(find, *editor, "stage.graph." + juce::String(entry.second));
        require(plot && plot->isShowing() && plot->getWidth() > 120 && plot->getHeight() > 70,
                "Stage lacks a useful visible parameter graph");
    }
    auto *width = find(find, *editor, "verb.stereo.graph");
    require(width && width->isShowing(), "Reverb lacks direct stereo manipulation");
    struct Gestures final : juce::AudioProcessorParameter::Listener {
        int begins = 0, ends = 0;
        void parameterValueChanged(int, float) override {}
        void parameterGestureChanged(int, bool starting) override {
            if (starting)
                ++begins;
            else
                ++ends;
        }
    } gestures;
    auto *low = p.parameters.getParameter("verb.widthLow");
    low->addListener(&gestures);
    const auto mouse = juce::Desktop::getInstance().getMainMouseSource();
    const juce::Point<float> point(70, 90);
    juce::MouseEvent drag(mouse, point, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 0, 0,
                          0, 0, 0, width, width, juce::Time::getCurrentTime(), point,
                          juce::Time::getCurrentTime(), 1, false);
    width->mouseDown(drag);
    width->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
    width->mouseUp(drag);
    require(gestures.begins == 1 && gestures.ends == 1,
            "Stereo keyboard selection leaves the dragged automation gesture open");
    low->removeListener(&gestures);
    low->setValueNotifyingHost(low->convertTo0to1(100));
    width->keyPressed(juce::KeyPress(juce::KeyPress::leftKey));
    require(width->keyPressed(juce::KeyPress(juce::KeyPress::upKey)),
            "Stereo graph keyboard adjustment missing");
    require(p.parameters.getRawParameterValue("verb.widthLow")->load() == 105,
            "Stereo graph does not alter actual low-band width");
    require(p.parameters.getRawParameterValue("verb.widthMid")->load() == 100,
            "Stereo graph changed the wrong band");
}
void equalizerDirectControls() {
    TeaVoxProcessor p;
    p.prepareToPlay(48000, 128);
    std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
    editor->setSize(1120, 740);
    const auto select = [&](auto &&self, juce::Component &c) -> bool {
        if (auto *b = dynamic_cast<juce::Button *>(&c); b && b->getButtonText() == "TeaEQ") {
            if (b->onClick)
                b->onClick();
            return true;
        }
        for (auto *child : c.getChildren())
            if (self(self, *child))
                return true;
        return false;
    };
    require(select(select, *editor), "Missing EQ page");
    const auto find = [&](auto &&self, juce::Component &c) -> juce::Component * {
        if (c.getName() == "Equalizer response and live spectrum")
            return &c;
        for (auto *child : c.getChildren())
            if (auto *match = self(self, *child))
                return match;
        return nullptr;
    };
    auto *plot = find(find, *editor);
    require(plot != nullptr, "Missing interactive EQ plot");
    require(plot->keyPressed(juce::KeyPress('4', {}, '4')), "EQ number selection unavailable");
    require(plot->keyPressed(juce::KeyPress(juce::KeyPress::upKey)), "EQ gain key unavailable");
    require(plot->keyPressed(juce::KeyPress(juce::KeyPress::rightKey)), "EQ frequency key unavailable");
    const auto raw = [&](const char *id) { return p.parameters.getRawParameterValue(id)->load(); };
    float frequency = raw("eq.b4.freq"), gain = raw("eq.b4.gain"), q = raw("eq.b4.q");
    require(gain > .4f && frequency > 1200, "EQ keyboard controls do not update actual parameters");
    const float w = float(plot->getWidth()) - 56, h = float(plot->getHeight()) - 41;
    const juce::Point<float> point{28 + w * std::log(frequency / 20) / std::log(1000.f),
                                   17 + h * .5f - gain / 48 * h};
    const auto event = [&](juce::Point<float> where) {
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), where,
                                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1, 0, 0, 0,
                                0, plot, plot, juce::Time::getCurrentTime(), point,
                                juce::Time::getCurrentTime(), 1, true);
    };
    plot->mouseDown(event(point));
    plot->mouseDrag(event(point + juce::Point<float>{25, -18}));
    plot->mouseUp(event(point + juce::Point<float>{25, -18}));
    require(raw("eq.b4.freq") > frequency && raw("eq.b4.gain") > gain,
            "EQ node drag did not change frequency/gain");
    juce::MouseWheelDetails wheel{};
    wheel.deltaY = .25f;
    plot->mouseWheelMove(event(point + juce::Point<float>{25, -18}), wheel);
    require(raw("eq.b4.q") > q, "EQ wheel failed to change bandwidth");
    set(p, "eq.b4.gain", 24);
    juce::Timer::callPendingTimersSynchronously();
    require(raw("eq.b4.gain") == 24, "EQ redesign clipped stored +24dB range");
}
void stateRecall() {
    TeaVoxProcessor p;
    set(p, "comp.threshold", -31.5f);
    set(p, "sat.b3.drive", 12);
    set(p, "eq.b3.gain", -4.25f);
    set(p, "verb.decay", 5.5f);
    set(p, "delay.sync", 1);
    set(p, "drive.style", 3);
    juce::MemoryBlock state;
    p.getStateInformation(state);
    set(p, "comp.threshold", -8);
    set(p, "sat.b3.drive", 0);
    set(p, "eq.b3.gain", 0);
    set(p, "verb.decay", 1);
    set(p, "delay.sync", 0);
    set(p, "drive.style", 0);
    p.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    require(std::abs(p.parameters.getRawParameterValue("comp.threshold")->load() + 31.5f) < 0.01f,
            "State lost compressor threshold");
    require(std::abs(p.parameters.getRawParameterValue("sat.b3.drive")->load() - 12) < 0.01f,
            "State lost saturation band setting");
    require(std::abs(p.parameters.getRawParameterValue("eq.b3.gain")->load() + 4.25f) < .01f,
            "State lost EQ band");
    require(std::abs(p.parameters.getRawParameterValue("verb.decay")->load() - 5.5f) < .01f,
            "State lost reverb decay");
    require(p.parameters.getRawParameterValue("delay.sync")->load() > .5f, "State lost delay sync");
    require(std::abs(p.parameters.getRawParameterValue("drive.style")->load() - 3) < .01f,
            "State lost distortion style");
    const char invalid[] = "invalid state";
    p.setStateInformation(invalid, sizeof(invalid));
    require(std::abs(p.parameters.getRawParameterValue("comp.threshold")->load() + 31.5f) < 0.01f,
            "Invalid state changed settings");
}
void spatialRoutingControlsAndRecall() {
    TeaVoxProcessor p;
    std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
    editor->setVisible(true);
    const auto find = [&](auto &&self, juce::Component &c, const juce::String &id) -> juce::Component * {
        if (c.getComponentID() == id)
            return &c;
        for (auto *child : c.getChildren())
            if (auto *result = self(self, *child, id))
                return result;
        return nullptr;
    };
    const auto select = [&](auto &&self, juce::Component &c, const juce::String &name) -> bool {
        if (auto *b = dynamic_cast<juce::Button *>(&c); b && b->getButtonText() == name) {
            b->onClick();
            return true;
        }
        for (auto *child : c.getChildren())
            if (self(self, *child, name))
                return true;
        return false;
    };
    require(select(select, *editor, "Overview"), "Missing vocal rack");
    auto *routing = find(find, *editor, "routing.strip");
    require(routing && routing->getNumChildComponents() == 9,
            "All nine stages must be independently movable");
    require(routing->keyPressed(juce::KeyPress(juce::KeyPress::rightKey,
                                               juce::ModifierKeys(juce::ModifierKeys::altModifier), 0)),
            "Routing keyboard move unavailable");
    require(p.parameters.getRawParameterValue("routing.custom")->load() > .5f,
            "Routing control does not enable actual processing order");
    auto order = tea::decodeChainOrder(
        static_cast<int>(p.parameters.getRawParameterValue("routing.order")->load()));
    require(order[1] == tea::ChainStage::Gate, "Moving the gate did not change the packed route");
    require(select(select, *editor, "Recommended"), "Recommended routing reset missing");
    require(p.parameters.getRawParameterValue("routing.custom")->load() == 0 &&
                p.parameters.getRawParameterValue("chainOrder")->load() == 1,
            "Recommended order did not restore a complete sensible chain");
    require(select(select, *editor, "TeaDelay"), "Delay page missing");
    auto *envelope = find(find, *editor, "delay.throw.envelope");
    require(envelope, "Drawable throw envelope missing");
    require(envelope->keyPressed(juce::KeyPress(juce::KeyPress::upKey)),
            "Throw keyboard edit unavailable");
    require(p.parameters.getRawParameterValue("delay.throw1")->load() == 5,
            "Throw curve did not edit real host parameter");
    set(p, "routing.custom", 1);
    set(p, "routing.order", 362879);
    set(p, "verb.spectralDuck", 63);
    set(p, "verb.widthHigh", 143);
    set(p, "delay.throwEnabled", 1);
    p.setCurrentProgram(p.getNumPrograms() - 1);
    set(p, "routing.custom", 1);
    set(p, "routing.order", 362879);
    set(p, "verb.spectralDuck", 63);
    set(p, "delay.throw1", 35);
    juce::MemoryBlock state;
    p.getStateInformation(state);
    TeaVoxProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    require(restored.getCurrentProgram() == p.getCurrentProgram(),
            "New artist program index did not survive state recall");
    require(restored.parameters.getRawParameterValue("routing.order")->load() == 362879 &&
                restored.parameters.getRawParameterValue("routing.custom")->load() == 1,
            "Full custom chain did not survive state recall");
    require(restored.parameters.getRawParameterValue("verb.spectralDuck")->load() == 63 &&
                restored.parameters.getRawParameterValue("delay.throw1")->load() == 35,
            "Spatial settings did not survive state recall");
    auto legacy = p.parameters.copyState();
    for (int i = legacy.getNumChildren(); --i >= 0;) {
        const auto id = legacy.getChild(i).getProperty("id").toString();
        if (id.startsWith("routing.") || id.startsWith("verb.tail") || id == "verb.spectralDuck" ||
            id.startsWith("delay.throw"))
            legacy.removeChild(i, nullptr);
    }
    juce::MemoryBlock old;
    if (auto xml = legacy.createXml())
        juce::AudioProcessor::copyXmlToBinary(*xml, old);
    restored.setStateInformation(old.getData(), static_cast<int>(old.getSize()));
    require(restored.parameters.getRawParameterValue("routing.custom")->load() == 0 &&
                restored.parameters.getRawParameterValue("verb.spectralDuck")->load() == 0 &&
                restored.parameters.getRawParameterValue("delay.throwEnabled")->load() == 0,
            "Old sessions inherited new processing");
}
void reorderedLatencyAndActualProcessing() {
    for (int rank : {0, 362879, 12345, 246810}) {
        TeaVoxProcessor p;
        disable(p);
        set(p, "routing.custom", 1);
        set(p, "routing.order", static_cast<float>(rank));
        p.prepareToPlay(48000, 128);
        int at = -1, position = 0;
        float peak = 0;
        juce::AudioBuffer<float> b(2, 128);
        for (int block = 0; block < 100; ++block) {
            b.clear();
            if (block == 0)
                b.setSample(0, 0, .75f);
            process(p, b);
            for (int i = 0; i < 128; ++i, ++position)
                if (std::abs(b.getSample(0, i)) > peak) {
                    peak = std::abs(b.getSample(0, i));
                    at = position;
                }
        }
        require(at == p.getLatencySamples() && std::abs(peak - .75f) < .0001f,
                "Reordering bypassed stages changed latency or dry audio");
    }
    const auto render = [](int rank) {
        TeaVoxProcessor p;
        disable(p);
        set(p, "routing.custom", 1);
        set(p, "routing.order", static_cast<float>(rank));
        set(p, "eq.enabled", 1);
        set(p, "eq.b4.gain", 15);
        set(p, "eq.b4.freq", 1000);
        set(p, "drive.enabled", 1);
        set(p, "drive.amount", 24);
        set(p, "drive.mix", 100);
        p.prepareToPlay(48000, 128);
        std::vector<float> result;
        double phase = 0;
        juce::AudioBuffer<float> b(2, 128);
        for (int j = 0; j < 160; ++j) {
            for (int i = 0; i < 128; ++i) {
                phase += 2 * juce::MathConstants<double>::pi * 1000 / 48000;
                const float x = .12f * static_cast<float>(std::sin(phase));
                b.setSample(0, i, x);
                b.setSample(1, i, x);
            }
            process(p, b);
            if (j > 100)
                for (int i = 0; i < 128; ++i)
                    result.push_back(b.getSample(0, i));
        }
        return result;
    };
    const auto first = render(0), last = render(362879);
    double difference = 0;
    for (size_t i = 0; i < first.size(); ++i)
        difference += std::abs(first[i] - last[i]);
    require(difference > 1, "Changing effect order does not change actual audio processing");
}
void presetCoverage() {
    TeaVoxProcessor p;
    set(p, "tune.key", 8);
    set(p, "tune.scale", 2);
    for (const auto *artist :
         {"Carti", "Rocky", "Ye /", "Yeat", "Ken Carson", "2hollis", "Travis", "Hard Lock"}) {
        bool found = false;
        for (int i = 0; i < p.getNumPrograms(); ++i)
            if (p.getProgramName(i).containsIgnoreCase(artist)) {
                p.setCurrentProgram(i);
                found = true;
                break;
            }
        require(found, "Missing requested artist preset");
        require(p.parameters.getRawParameterValue("tune.key")->load() == 8, "Preset changed song key");
        require(p.parameters.getRawParameterValue("tune.scale")->load() == 2,
                "Preset changed song scale");
    }
}
void bypassAlignment() {
    TeaVoxProcessor p;
    disable(p);
    p.prepareToPlay(48000, 128);
    const int delay = p.getLatencySamples();
    require(delay > 0 && delay < 8192, "Invalid reported latency");
    int position = 0;
    float largest = 0;
    int largestAt = -1;
    for (int block = 0; block < 80; ++block) {
        juce::AudioBuffer<float> b(2, 128);
        b.clear();
        if (block == 0) {
            b.setSample(0, 0, 0.75f);
            b.setSample(1, 0, -0.5f);
        }
        process(p, b);
        for (int i = 0; i < 128; ++i, ++position) {
            const float y = b.getSample(0, i);
            if (std::abs(y) > largest) {
                largest = std::abs(y);
                largestAt = position;
            }
            if (position == delay)
                require(std::abs(b.getSample(1, i) + 0.5f) < 0.0001f,
                        "Stereo bypass lost channel or alignment");
        }
    }
    require(largestAt == delay, "Bypass impulse does not match host latency");
    require(std::abs(largest - 0.75f) < 0.0001f, "Bypass changed impulse gain");
}
void finiteVariableBlocks() {
    TeaVoxProcessor p;
    p.setCurrentProgram(4);
    p.prepareToPlay(44100, 128);
    double phase = 0;
    for (int count : {1, 31, 64, 127, 128, 255, 511, 1024, 7, 128}) {
        juce::AudioBuffer<float> b(2, count);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < count; ++i) {
                phase += 0.04;
                b.setSample(c, i, 0.4f * std::sin(phase));
            }
        if (count > 7) {
            b.setSample(0, 3, std::numeric_limits<float>::quiet_NaN());
            b.setSample(1, 5, std::numeric_limits<float>::infinity());
        }
        process(p, b);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < count; ++i)
                require(std::isfinite(b.getSample(c, i)), "Nonfinite processor output");
    }
    p.releaseResources();
    p.prepareToPlay(96000, 256);
    juce::AudioBuffer<float> b(2, 256);
    b.clear();
    process(p, b);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 256; ++i)
            require(std::isfinite(b.getSample(c, i)), "Reprepare broke processor state");
}
void mixAlignment() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "mix", 50);
    p.prepareToPlay(48000, 256);
    int pos = 0;
    float peak = 0;
    int at = -1;
    for (int block = 0; block < 40; ++block) {
        juce::AudioBuffer<float> b(2, 256);
        b.clear();
        if (block == 0)
            b.setSample(0, 0, 1);
        process(p, b);
        for (int i = 0; i < 256; ++i, ++pos)
            if (std::abs(b.getSample(0, i)) > peak) {
                peak = std::abs(b.getSample(0, i));
                at = pos;
            }
    }
    require(at == p.getLatencySamples() && std::abs(peak - 1) < 0.0001f,
            "Global mix paths are not aligned");
}
void hostBypassDoesNotReplayOldAudio() {
    TeaVoxProcessor p;
    disable(p);
    p.prepareToPlay(48000, 128);
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> b(2, 128);
    b.clear();
    b.setSample(0, 0, .5f);
    p.processBlock(b, midi);
    for (int block = 0; block < 40; ++block) {
        b.clear();
        p.processBlockBypassed(b, midi);
    }
    float peak = 0;
    for (int block = 0; block < 40; ++block) {
        b.clear();
        p.processBlock(b, midi);
        peak = std::max(peak, b.getMagnitude(0, 128));
    }
    require(peak < 1.e-5f, "Host bypass replayed pre-bypass audio after resuming");
}
void hostBypassUsesUngainedInput() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "inputGain", 12);
    set(p, "outputGain", 12);
    p.prepareToPlay(48000, 128);
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> b(2, 128);
    for (int block = 0; block < 40; ++block) {
        for (int c = 0; c < 2; ++c)
            juce::FloatVectorOperations::fill(b.getWritePointer(c), .125f, 128);
        p.processBlock(b, midi);
    }
    for (int c = 0; c < 2; ++c)
        juce::FloatVectorOperations::fill(b.getWritePointer(c), .125f, 128);
    p.processBlockBypassed(b, midi);
    for (int i = 0; i < 128; ++i)
        require(std::abs(b.getSample(0, i) - .125f) < 1.e-5f, "Host bypass retained plugin input gain");
}
void userPresetRoundTrip() {
    TeaVoxProcessor p;
    set(p, "comp.threshold", -33);
    set(p, "tune.key", 6);
    const juce::TemporaryFile preset(".teavox");
    const auto file = preset.getFile();
    require(p.saveUserPreset(file), "User preset save failed");
    set(p, "comp.threshold", -9);
    set(p, "tune.key", 0);
    require(p.loadUserPreset(file), "User preset load failed");
    require(std::abs(p.parameters.getRawParameterValue("comp.threshold")->load() + 33) < .01f,
            "User preset lost threshold");
    require(p.parameters.getRawParameterValue("tune.key")->load() == 6, "User preset lost key");
    require(!p.loadUserPreset(file.getSiblingFile(file.getFileName() + ".missing")),
            "Nonexistent preset reported success");
}
void timedMidiIsBlockIndependent() {
    const auto render = [](int blockSize, bool withMidi = true) {
        TeaVoxProcessor p;
        disable(p);
        set(p, "tune.enabled", 1);
        set(p, "tune.midi", 1);
        set(p, "tune.speed", 0);
        set(p, "tune.amount", 100);
        set(p, "tune.humanize", 0);
        p.prepareToPlay(48000, blockSize);
        std::vector<float> output(60000);
        int position = 0;
        while (position < static_cast<int>(output.size())) {
            const int n = std::min(blockSize, static_cast<int>(output.size()) - position);
            juce::AudioBuffer<float> b(2, n);
            juce::MidiBuffer midi;
            for (int i = 0; i < n; ++i) {
                const float x =
                    .3f * std::sin(static_cast<float>((position + i) * 2 *
                                                      juce::MathConstants<double>::pi * 220 / 48000));
                b.setSample(0, i, x);
                b.setSample(1, i, x);
            }
            if (withMidi && 48200 >= position && 48200 < position + n)
                midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
                              48200 - position);
            if (withMidi && 48800 >= position && 48800 < position + n)
                midi.addEvent(juce::MidiMessage::noteOff(1, 60), 48800 - position);
            p.processBlock(b, midi);
            for (int i = 0; i < n; ++i)
                output[static_cast<size_t>(position + i)] = b.getSample(0, i);
            position += n;
        }
        return output;
    };
    const auto a = render(128), b = render(1024);
    float error = 0;
    for (size_t i = 0; i < a.size(); ++i)
        error = std::max(error, std::abs(a[i] - b[i]));
    require(error < 1.e-4f, "MIDI rendering depends on host block size");
    const auto dry = render(128, false);
    float effect = 0;
    for (size_t i = 0; i < a.size(); ++i)
        effect = std::max(effect, std::abs(a[i] - dry[i]));
    require(effect > .02f, "MIDI note targets did not affect rendered audio");
}
void activeSatResumeIsContinuous() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "sat.enabled", 1);
    set(p, "sat.mix", 0);
    p.prepareToPlay(48000, 128);
    juce::AudioBuffer<float> b(2, 128);
    juce::MidiBuffer midi;
    for (int j = 0; j < 80; ++j) {
        for (int c = 0; c < 2; ++c)
            juce::FloatVectorOperations::fill(b.getWritePointer(c), .125f, 128);
        p.processBlock(b, midi);
    }
    for (int j = 0; j < 40; ++j) {
        for (int c = 0; c < 2; ++c)
            juce::FloatVectorOperations::fill(b.getWritePointer(c), .125f, 128);
        p.processBlockBypassed(b, midi);
    }
    float error = 0;
    for (int j = 0; j < 8; ++j) {
        for (int c = 0; c < 2; ++c)
            juce::FloatVectorOperations::fill(b.getWritePointer(c), .125f, 128);
        p.processBlock(b, midi);
        for (int i = 0; i < 128; ++i)
            error = std::max(error, std::abs(b.getSample(0, i) - .125f));
    }
    std::cout << "SAT_RESUME max_error=" << error << "\n";
    require(error < .015f, "Active saturation resume interrupted sustained signal");
}
void midiReleaseDuringBypass() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "tune.enabled", 1);
    set(p, "tune.midi", 1);
    p.prepareToPlay(48000, 128);
    juce::AudioBuffer<float> b(2, 128);
    juce::MidiBuffer midi;
    int position = 0;
    const auto fill = [&] {
        for (int i = 0; i < 128; ++i, ++position) {
            float x = .3f * std::sin(static_cast<float>(position * 2 * juce::MathConstants<double>::pi *
                                                        220 / 48000));
            b.setSample(0, i, x);
            b.setSample(1, i, x);
        }
    };
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
    for (int j = 0; j < 500; ++j) {
        fill();
        p.processBlock(b, midi);
    }
    require(std::abs(p.meterTarget.load() - 60) < .1f, "MIDI note did not set tuning target");
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 30);
    fill();
    p.processBlockBypassed(b, midi);
    for (int j = 0; j < 500; ++j) {
        fill();
        p.processBlock(b, midi);
    }
    require(std::abs(p.meterTarget.load() - 57) < .2f, "Note released during bypass remained stuck");
}
void sysExIsIgnored() {
    TeaVoxProcessor a, b;
    disable(a);
    disable(b);
    a.prepareToPlay(48000, 128);
    b.prepareToPlay(48000, 128);
    std::vector<juce::uint8> payload(32768, 42);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::createSysExMessage(payload.data(), static_cast<int>(payload.size())), 7);
    juce::AudioBuffer<float> x(2, 128), y(2, 128);
    x.clear();
    y.clear();
    x.setSample(0, 0, .5f);
    y.setSample(0, 0, .5f);
    a.processBlock(x, midi);
    process(b, y);
    require(midi.isEmpty(), "Ignored SysEx was not consumed");
    for (int i = 0; i < 128; ++i)
        require(x.getSample(0, i) == y.getSample(0, i), "SysEx changed audio");
}
void livePitchWhenEditorIsOpen() {
    TeaVoxProcessor p;
    disable(p);
    p.editorVisible.store(true);
    p.prepareToPlay(48000, 128);
    int position = 0;
    juce::AudioBuffer<float> b(2, 128);
    for (int j = 0; j < 400; ++j) {
        for (int i = 0; i < 128; ++i, ++position) {
            const float x = .2f * std::sin(static_cast<float>(
                                      position * 2 * juce::MathConstants<double>::pi * 220 / 48000));
            b.setSample(0, i, x);
            b.setSample(1, i, x);
        }
        process(p, b);
    }
    require(std::abs(p.meterPitch.load() - 57) < .1f && p.meterConfidence.load() > .5f,
            "Open editor did not receive real input pitch while tuning bypassed");
    p.editorVisible.store(false);
    for (int j = 0; j < 20; ++j) {
        b.clear();
        process(p, b);
    }
    require(p.meterPitch.load() < 0, "Closed/bypassed analyzer did not become inactive");
}
void liveEQSpectrumFollowsAudio() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "eq.enabled", 1);
    set(p, "eq.b4.freq", 1000);
    set(p, "eq.b4.gain", 12);
    set(p, "eq.b4.q", 1);
    p.eqAnalyzerVisible.store(true);
    p.prepareToPlay(48000, 128);
    std::array<float, 2048> input{}, output{};
    int position = 0;
    bool measured = false;
    juce::AudioBuffer<float> b(2, 128);
    for (int j = 0; j < 200; ++j) {
        for (int i = 0; i < 128; ++i, ++position) {
            const float x = .1f * std::sin(static_cast<float>(
                                      position * 2 * juce::MathConstants<double>::pi * 1000 / 48000));
            b.setSample(0, i, x);
            b.setSample(1, i, x);
        }
        process(p, b);
        if (p.readEQFrame(input, output) && j > 70) {
            double a = 0, c = 0;
            for (size_t i = 0; i < input.size(); ++i) {
                a += input[i] * input[i];
                c += output[i] * output[i];
            }
            require(a > .5 && c / a > 12 && c / a < 20,
                    "EQ spectrum frame does not contain actual boosted audio");
            measured = true;
        }
    }
    require(measured, "EQ analyzer did not publish audio frames");
    require(!p.readEQFrame(input, output), "EQ analyzer returned a consumed frame twice");
}
void newEffectsProduceAudibleOutput() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "delay.enabled", 1);
    set(p, "delay.time", 100);
    set(p, "delay.feedback", 0);
    set(p, "delay.mix", 100);
    set(p, "delay.mode", 0);
    set(p, "delay.lowcut", 20);
    set(p, "delay.highcut", 18000);
    set(p, "delay.duck", 0);
    p.prepareToPlay(48000, 128);
    const int expected = p.getLatencySamples() + 4800;
    int position = 0, peakAt = -1;
    float peak = 0;
    for (int j = 0; j < 100; ++j) {
        juce::AudioBuffer<float> b(2, 128);
        b.clear();
        if (j == 0) {
            b.setSample(0, 0, .5f);
            b.setSample(1, 0, .5f);
        }
        process(p, b);
        for (int i = 0; i < 128; ++i, ++position) {
            const float x = std::abs(b.getSample(0, i));
            if (x > peak) {
                peak = x;
                peakAt = position;
            }
        }
    }
    require(peak > .1f && std::abs(peakAt - expected) < 8,
            "Whole-chain delay did not produce a correctly timed echo");
    TeaVoxProcessor r;
    disable(r);
    set(r, "verb.enabled", 1);
    set(r, "verb.mix", 100);
    set(r, "verb.predelay", 10);
    set(r, "verb.duck", 0);
    r.prepareToPlay(48000, 128);
    double energy = 0;
    for (int j = 0; j < 600; ++j) {
        juce::AudioBuffer<float> b(2, 128);
        b.clear();
        if (j == 0) {
            b.setSample(0, 0, .5f);
            b.setSample(1, 0, .5f);
        }
        process(r, b);
        if (j > 30)
            for (int i = 0; i < 128; ++i)
                energy += b.getSample(0, i) * b.getSample(0, i);
    }
    require(energy > 1.e-6 && r.getTailLengthSeconds() > 2, "Whole-chain reverb did not render a tail");
}
void legacyStateDoesNotInheritNewEffects() {
    TeaVoxProcessor p;
    disable(p);
    juce::MemoryBlock legacy;
    auto old = p.parameters.copyState();
    for (int i = old.getNumChildren() - 1; i >= 0; --i) {
        const auto id = old.getChild(i).getProperty("id").toString();
        if (id.startsWith("verb.") || id.startsWith("delay.") || id.startsWith("drive.") ||
            id.startsWith("eq."))
            old.removeChild(i, nullptr);
    }
    auto xml = old.createXml();
    juce::AudioProcessor::copyXmlToBinary(*xml, legacy);
    for (const auto *id : {"verb.enabled", "delay.enabled", "drive.enabled", "eq.enabled"})
        set(p, id, 1);
    set(p, "verb.decay", 11);
    set(p, "eq.b2.gain", 18);
    p.setStateInformation(legacy.getData(), static_cast<int>(legacy.getSize()));
    for (const auto *id : {"verb.enabled", "delay.enabled", "drive.enabled", "eq.enabled"})
        require(p.parameters.getRawParameterValue(id)->load() < .5f,
                "Legacy state inherited a newly enabled module");
    require(std::abs(p.parameters.getRawParameterValue("eq.b2.gain")->load()) < .01f,
            "Legacy state inherited new EQ shape");
}
void hostResetClearsPendingEffects() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "delay.enabled", 1);
    set(p, "delay.time", 300);
    set(p, "delay.feedback", 80);
    set(p, "delay.mix", 100);
    set(p, "verb.enabled", 1);
    set(p, "verb.mix", 40);
    p.prepareToPlay(48000, 128);
    juce::AudioBuffer<float> b(2, 128);
    b.clear();
    b.setSample(0, 0, .5f);
    b.setSample(1, 0, .5f);
    process(p, b);
    for (int i = 0; i < 40; ++i) {
        b.clear();
        process(p, b);
    }
    p.reset();
    float peak = 0;
    for (int i = 0; i < 400; ++i) {
        b.clear();
        process(p, b);
        peak = std::max(peak, b.getMagnitude(0, 128));
    }
    require(peak < 1.e-7f, "Host reset replayed previous delayed audio");
}
void gateIntegration() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "gate.enabled", 1);
    set(p, "gate.threshold", -25);
    set(p, "gate.range", 90);
    set(p, "gate.ratio", 40);
    set(p, "gate.release", 10);
    p.prepareToPlay(48000, 128);
    juce::AudioBuffer<float> b(2, 128);
    juce::MidiBuffer midi;
    double phase = 0;
    float peak = 0;
    for (int j = 0; j < 800; ++j) {
        for (int i = 0; i < 128; ++i) {
            phase += 2 * juce::MathConstants<double>::pi * 330 / 48000;
            float x = (float)(.001 * std::sin(phase));
            b.setSample(0, i, x);
            b.setSample(1, i, x);
        }
        p.processBlock(b, midi);
        if (j > 600)
            peak = std::max(peak, b.getMagnitude(0, 128));
    }
    require(peak < .00001f, "Integrated TeaGate did not attenuate quiet input");
}
void retiredMidiStateIsInert() {
    TeaVoxProcessor reference, restored;
    disable(reference);
    disable(restored);
    // A pre-separation state can retain every retired automation value and training data.
    for (int index = tea::MEnabled; index <= tea::MMonitorVoice; ++index) {
        const auto &spec = tea::parameterSpecs[static_cast<size_t>(index)];
        set(restored, spec.id, index % 2 ? spec.minimum : spec.maximum);
    }
    set(restored, "midi.enabled", 1);
    set(restored, "midi.monitorVoice", 0);
    set(restored, "midi.preview", 0);
    auto legacy = restored.parameters.copyState();
    legacy.setProperty("factoryProgram", 13, nullptr);
    legacy.addChild(juce::ValueTree("TeaMIDITraining"), -1, nullptr);
    juce::MemoryBlock state;
    if (auto xml = legacy.createXml())
        juce::AudioProcessor::copyXmlToBinary(*xml, state);
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    require(restored.parameters.getRawParameterValue("midi.enabled")->load() == 1,
            "Retired automation values were not retained");
    reference.prepareToPlay(48000, 128);
    restored.prepareToPlay(48000, 128);
    float error = 0, energy = 0;
    bool generatedMidi = false;
    double phase = 0;
    for (int block = 0; block < 500; ++block) {
        if (block == 250) {
            set(restored, "midi.preview", 1);
            set(restored, "midi.monitorVoice", 1);
        }
        juce::AudioBuffer<float> a(2, 128), b(2, 128);
        juce::MidiBuffer ma, mb;
        for (int i = 0; i < 128; ++i) {
            phase += 2 * juce::MathConstants<double>::pi * 220 / 48000;
            const float x = block < 400 ? .25f * static_cast<float>(std::sin(phase)) : 0;
            for (int c = 0; c < 2; ++c) {
                a.setSample(c, i, x);
                b.setSample(c, i, x);
            }
        }
        reference.processBlock(a, ma);
        restored.processBlock(b, mb);
        generatedMidi |= !mb.isEmpty();
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 128; ++i) {
                error = std::max(error, std::abs(a.getSample(c, i) - b.getSample(c, i)));
                energy += std::abs(a.getSample(c, i));
            }
    }
    require(energy > 1, "Migration test did not exercise audible input");
    require(error < 1.e-7f, "Retired TeaMIDI state still changes vocal audio");
    require(!generatedMidi, "Retired TeaMIDI state still emits MIDI");
    require(!restored.producesMidi(), "TeaVox+ still advertises MIDI output");
    require(restored.getNumPrograms() >= 24, "Expanded artist catalog is missing");
    require(restored.getCurrentProgram() == 11, "Old MIDI program index was not clamped");
    for (int i = 0; i < restored.getNumPrograms(); ++i)
        require(!restored.getProgramName(i).containsIgnoreCase("MIDI"),
                "TeaMIDI preset label remains visible");
}
void insertCleanerProcessorFlow() {
    struct Clock final : juce::AudioPlayHead {
        int64_t sample = 1003;
        bool playing = true;
        juce::Optional<PositionInfo> getPosition() const override {
            PositionInfo info;
            info.setTimeInSamples(sample);
            info.setIsPlaying(playing);
            return info;
        }
    } clock;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getNonexistentChildFile("insert-processor-tests", "", false);
    require(dir.createDirectory().wasOk(), "Cannot create insert test directory");
    const auto helper = dir.getChildFile("helper");
    helper.replaceWithText("#!/bin/sh\nwhile [ $# -gt 0 ]; do\ncase \"$1\" in -o) out=\"$2\";shift 2;; "
                           "-D) shift;; --atten-lim-db|--reduce-mask) shift 2;; *) src=\"$1\";shift;; "
                           "esac\ndone\n/bin/mkdir -p \"$out\"\n/bin/cp \"$src\" \"$out/clean.wav\"\n",
                           false, false, "\n");
    helper.setExecutePermission(true);
    const auto wait = [](tea::InsertCleaner &c, tea::InsertCleaner::State expected) {
        for (int i = 0; i < 1000; ++i) {
            if (c.state() == expected)
                return true;
            if (c.state() == tea::InsertCleaner::State::Failed)
                return false;
            juce::Thread::sleep(10);
        }
        return false;
    };
    TeaVoxProcessor p;
    disable(p);
    set(p, "gate.enabled", 0);
    p.setPlayHead(&clock);
    p.prepareToPlay(48000, 512);
    p.insertCleaner.requestClean(helper);
    require(wait(p.insertCleaner, tea::InsertCleaner::State::Armed), "Insert did not arm");
    for (int repeat = 0; repeat < 18; ++repeat)
        for (int size : {73, 128, 511}) {
            juce::AudioBuffer<float> b(2, size);
            for (int i = 0; i < size; ++i) {
                b.setSample(0, i, .2f);
                b.setSample(1, i, -.3f);
            }
            process(p, b);
            clock.sample += size;
        }
    clock.playing = false;
    juce::AudioBuffer<float> stopped(2, 128);
    stopped.clear();
    process(p, stopped);
    require(wait(p.insertCleaner, tea::InsertCleaner::State::Ready),
            "Insert did not finish cleanup on transport stop");
    auto cached = p.insertCleaner.snapshot();
    juce::MemoryBlock project;
    p.getStateInformation(project);
    TeaVoxProcessor restored;
    restored.setStateInformation(project.getData(), int(project.getSize()));
    juce::MemoryBlock immediate;
    restored.getStateInformation(immediate);
    auto immediateXml =
        juce::AudioProcessor::getXmlFromBinary(immediate.getData(), int(immediate.getSize()));
    require(immediateXml &&
                immediateXml->getStringAttribute("neuralCleanupFile") == cached.file.getFullPathName(),
            "Saving while cleanup loads loses the reference");
    require(wait(restored.insertCleaner, tea::InsertCleaner::State::Ready),
            "Project did not restore insert cleanup");
    require(restored.insertCleaner.snapshot().file == cached.file &&
                std::abs(restored.insertCleaner.snapshot().startSeconds - 1003. / 48000) < 1e-9,
            "Project lost cleanup timeline");
    p.reset();
    clock.sample = 1003;
    clock.playing = true;
    const int at = p.getLatencySamples() + 700;
    float l = 0, r = 0;
    for (int pos = 0; pos <= at; pos += 128) {
        juce::AudioBuffer<float> b(2, 128);
        b.clear();
        clock.sample = 1003 + pos;
        process(p, b);
        if (pos <= at && at < pos + 128) {
            l = b.getSample(0, at - pos);
            r = b.getSample(1, at - pos);
        }
    }
    require(std::abs(l - .2f) < .0001f && std::abs(r + .3f) < .0001f,
            "Actual processor did not play cleaned insert audio with its declared latency");
    p.reset();
    for (int i = 0; i < 50; ++i) {
        juce::AudioBuffer<float> b(2, 128);
        b.clear();
        juce::MidiBuffer midi;
        clock.sample = 1003 + i * 128;
        p.processBlockBypassed(b, midi);
        require(b.getMagnitude(0, 128) < 1e-7f, "Host bypass substituted cleaned cache");
    }
    p.insertCleaner.clear();
    restored.insertCleaner.clear();
    cached.file.deleteFile();
    dir.deleteRecursively();
    p.setPlayHead(nullptr);
}
#include "InsertButtonCheck.h"
void cleanerEditorLifetime() {
    auto p = std::make_unique<TeaVoxProcessor>();
    std::unique_ptr<juce::AudioProcessorEditor> editor(p->createEditor());
    showVocalCleaner(*p, *editor);
    juce::Component::SafePointer<juce::DialogWindow> dialog;
    auto &desktop = juce::Desktop::getInstance();
    for (int i = 0; i < desktop.getNumComponents(); ++i)
        if (auto *window = dynamic_cast<juce::DialogWindow *>(desktop.getComponent(i)))
            if (window->getContentComponent() &&
                window->getContentComponent()->getName() == "Vocal cleaner")
                dialog = window;
    require(dialog != nullptr, "Cleaner entry point did not create a window");
    editor.reset();
    p.reset();
    // Exercise delayed window deletion after the processor/APVTS have gone.
    if (dialog != nullptr)
        delete dialog.getComponent();
}
void cleanerStateAndProcessing() {
    TeaVoxProcessor p;
    disable(p);
    set(p, "gate.enabled", 0);
    auto old = p.parameters.copyState();
    for (int i = old.getNumChildren(); --i >= 0;)
        if (old.getChild(i).getProperty("id").toString().startsWith("cleaner."))
            old.removeChild(i, nullptr);
    set(p, "cleaner.fastEnabled", 1);
    set(p, "cleaner.fastReduction", 33);
    set(p, "cleaner.fastThreshold", -31);
    juce::MemoryBlock saved;
    p.getStateInformation(saved);
    TeaVoxProcessor recalled;
    recalled.setStateInformation(saved.getData(), int(saved.getSize()));
    require(recalled.parameters.getRawParameterValue("cleaner.fastEnabled")->load() == 1 &&
                recalled.parameters.getRawParameterValue("cleaner.fastReduction")->load() == 33,
            "Cleaner settings did not survive project recall");
    juce::MemoryBlock legacy;
    if (auto xml = old.createXml())
        juce::AudioProcessor::copyXmlToBinary(*xml, legacy);
    recalled.setStateInformation(legacy.getData(), int(legacy.getSize()));
    require(recalled.parameters.getRawParameterValue("cleaner.fastEnabled")->load() == 0,
            "Old project inherited enabled cleaner");
    p.prepareToPlay(48000, 128);
    juce::AudioBuffer<float> b(2, 128);
    double phase = 0;
    for (int block = 0; block < 1000; ++block) {
        for (int i = 0; i < 128; ++i) {
            phase += 2 * juce::MathConstants<double>::pi * 1733 / 48000;
            float x = .001f * float(std::sin(phase));
            b.setSample(0, i, x);
            b.setSample(1, i, x);
        }
        process(p, b);
    }
    require(p.meterCleanerReduction.load() > 30 && b.getMagnitude(0, 128) < .00004f,
            "Live cleaner parameter did not attenuate pauses in actual processor");
    set(p, "mix", 0);
    for (int block = 0; block < (p.getLatencySamples() / 128 + 20); ++block) {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 128; ++i)
                b.setSample(c, i, .001f);
        process(p, b);
    }
    require(std::abs(b.getSample(0, 127) - .001f) < 1e-6, "Global dry mix still processed cleaner");
}
void version02SnapshotDefaultsNewModules() {
    TeaVoxProcessor p;
    auto state = p.parameters.copyState();
    for (int i = state.getNumChildren(); --i >= 0;) {
        auto id = state.getChild(i).getProperty("id").toString();
        if (id.startsWith("midi.") || id.startsWith("gate."))
            state.removeChild(i, nullptr);
    }
    set(p, "midi.enabled", 1);
    set(p, "gate.enabled", 1);
    juce::MemoryBlock data;
    if (auto xml = state.createXml())
        juce::AudioProcessor::copyXmlToBinary(*xml, data);
    p.setStateInformation(data.getData(), (int)data.getSize());
    require(p.parameters.getRawParameterValue("gate.enabled")->load() == 0 &&
                p.parameters.getRawParameterValue("midi.enabled")->load() == 0,
            "0.2 snapshot inherited newly enabled Gate/MIDI");
    require(juce::String(tea::parameterSpecs[124].id) == "eq.b7.type",
            "Existing parameter order changed");
}
void legacyAutomationOrderIsStable() {
    TeaVoxProcessor p;
    require(p.getParameters().size() == tea::ParameterCount, "Automation slots were removed");
    require(tea::GateEnabled == 125 && tea::MEnabled == 147,
            "Gate or retired MIDI automation indices shifted");
    std::uint64_t fingerprint = 14695981039346656037ull;
    for (size_t i = 0; i < 217; ++i) {
        const auto *id = tea::parameterSpecs[i].id;
        require(p.parameters.getParameter(id) == p.getParameters()[static_cast<int>(i)],
                "Host automation order changed");
        do {
            fingerprint ^= static_cast<unsigned char>(*id);
            fingerprint *= 1099511628211ull;
        } while (*id++);
    }
    require(fingerprint == 0x31e01cf9eaab7998ull, "Legacy parameter IDs or ordering changed");
}
void gateAndRetiredStateRoundTrip() {
    TeaVoxProcessor p;
    set(p, "gate.threshold", -51);
    set(p, "midi.chordChannel", 4);
    set(p, "midi.cc1.outMin", 28);
    juce::MemoryBlock state;
    p.getStateInformation(state);
    set(p, "gate.threshold", -20);
    set(p, "midi.chordChannel", 1);
    set(p, "midi.cc1.outMin", 0);
    p.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    require(std::abs(p.parameters.getRawParameterValue("gate.threshold")->load() + 51) < .01f,
            "State lost Gate parameter");
    require(std::abs(p.parameters.getRawParameterValue("midi.chordChannel")->load() - 4) < .01f,
            "State lost retired chord channel");
    require(std::abs(p.parameters.getRawParameterValue("midi.cc1.outMin")->load() - 28) < .01f,
            "State lost retired CC remapping");
}
void profileLifecycle(const juce::String &nativePath = {}) {
    const auto now = [] { return juce::Time::getMillisecondCounterHiRes(); };
    for (int i = 0; i < 5; ++i) {
        const auto begin = now();
        auto p = std::make_unique<TeaVoxProcessor>();
        const auto constructed = now();
        p->prepareToPlay(48000, 512);
        const auto prepared = now();
        std::unique_ptr<juce::AudioProcessorEditor> editor(p->createEditor());
        const auto created = now();
        auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
        const auto painted = now();
        editor.reset();
        p.reset();
        const auto destroyed = now();
        std::cout << "PROFILE run=" << i << " construct_ms=" << constructed - begin
                  << " prepare_ms=" << prepared - constructed << " editor_ms=" << created - prepared
                  << " first_paint_ms=" << painted - created << " destroy_ms=" << destroyed - painted
                  << " total_ms=" << destroyed - begin << "\n";
    }
    if (nativePath.isEmpty())
        return;
    juce::AudioPluginFormatManager manager;
    auto format = std::make_unique<juce::VST3PluginFormat>();
    auto *scanner = format.get();
    manager.addFormat(std::move(format));
    juce::OwnedArray<juce::PluginDescription> descriptions;
    const auto begin = now();
    scanner->findAllTypesForFile(descriptions, nativePath);
    const auto scanned = now();
    require(descriptions.size() == 1, "Native profiling scan failed");
    juce::String error;
    auto instance = manager.createPluginInstance(*descriptions[0], 48000, 512, error);
    const auto loaded = now();
    require(instance != nullptr, "Native profiling load failed");
    std::unique_ptr<juce::AudioProcessorEditor> editor(instance->createEditorAndMakeActive());
    const auto created = now();
    auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
    const auto painted = now();
    std::cout << "VST_PROFILE scan_ms=" << scanned - begin << " load_ms=" << loaded - scanned
              << " editor_ms=" << created - loaded << " first_paint_ms=" << painted - created
              << " parameters=" << instance->getParameters().size() << "\n";
}
void benchmark() {
    for (double sr : {44100.0, 48000.0})
        for (int block : {64, 128, 512}) {
            TeaVoxProcessor p;
            p.setCurrentProgram(4);
            p.prepareToPlay(sr, block);
            juce::AudioBuffer<float> b(2, block);
            juce::MidiBuffer midi;
            auto start = juce::Time::getMillisecondCounterHiRes();
            const auto cpuStart = std::clock();
            double phase = 0;
            int samples = 0;
            for (int j = 0; j < static_cast<int>(sr * 3 / block); ++j) {
                for (int i = 0; i < block; ++i) {
                    phase += 2 * juce::MathConstants<double>::pi * 155 / sr;
                    float y = .25f * std::sin(phase) + .1f * std::sin(phase * 2);
                    b.setSample(0, i, y);
                    b.setSample(1, i, y);
                }
                p.processBlock(b, midi);
                samples += block;
            }
            double ms = juce::Time::getMillisecondCounterHiRes() - start;
            const double cpuMs = 1000.0 * (std::clock() - cpuStart) / CLOCKS_PER_SEC;
            std::cout << "BENCH sample_rate=" << sr << " block=" << block
                      << " process_cpu_percent=" << cpuMs / (samples / sr * 1000) * 100
                      << " wall_budget_percent=" << ms / (samples / sr * 1000) * 100
                      << " latency_samples=" << p.getLatencySamples() << "\n";
        }
}
void validateVST(const juce::String &path) {
    juce::AudioPluginFormatManager manager;
    auto format = std::make_unique<juce::VST3PluginFormat>();
    auto *scanner = format.get();
    manager.addFormat(std::move(format));
    juce::OwnedArray<juce::PluginDescription> descriptions;
    scanner->findAllTypesForFile(descriptions, path);
    require(descriptions.size() == 1, "VST3 scan did not find TeaVox+");
    juce::String error;
    auto instance = manager.createPluginInstance(*descriptions[0], 48000, 128, error);
    if (!instance)
        throw std::runtime_error(("VST3 instantiation failed: " + error).toStdString());
    require(instance->getParameters().size() == tea::ParameterCount + 2,
            "VST3 changed automation slots or wrapper bypass/program parameters");
    require(instance->acceptsMidi(), "VST3 lost incoming TeaTune MIDI targets");
    require(instance->getParameters().size() <= 256,
            "VST3 contains thousands of unused MIDI controller parameters");
    for (double sr : {44100., 48000., 96000., 192000.}) {
        instance->prepareToPlay(sr, 1024);
        const int delay = instance->getLatencySamples();
        require(delay > 0, "VST3 did not report latency");
        int position = 0, peakAt = -1;
        float peak = 0;
        for (int block = 0; block < 32; ++block) {
            juce::AudioBuffer<float> b(2, 512);
            b.clear();
            if (block == 0)
                b.setSample(0, 0, .5f);
            juce::MidiBuffer midi;
            instance->processBlock(b, midi);
            for (int i = 0; i < 512; ++i, ++position) {
                const auto v = b.getSample(0, i);
                require(std::isfinite(v), "VST3 rendered nonfinite output");
                if (std::abs(v) > peak) {
                    peak = std::abs(v);
                    peakAt = position;
                }
            }
        }
        require(peakAt == delay && std::abs(peak - .5f) < .0001f,
                "Loaded VST3 broke bypass latency or gain");
        instance->releaseResources();
    }
    juce::MemoryBlock state;
    instance->getStateInformation(state);
    require(state.getSize() > 100, "Loaded VST3 did not serialize state");
    instance->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    require(!instance->producesMidi(), "Native VST3 still advertises MIDI output");
    for (auto *param : instance->getParameters())
        if (param->getName(128) == "MIDI enabled")
            param->setValueNotifyingHost(1);
    instance->prepareToPlay(48000, 512);
    double phase = 0;
    for (int j = 0; j < 200; ++j) {
        juce::AudioBuffer<float> b(2, 512);
        juce::MidiBuffer midi;
        for (int i = 0; i < 512; ++i) {
            phase += 2 * juce::MathConstants<double>::pi * 220 / 48000;
            float x = static_cast<float>(.25 * std::sin(phase));
            b.setSample(0, i, x);
            b.setSample(1, i, x);
        }
        instance->processBlock(b, midi);
        require(midi.isEmpty(), "Loaded VST3 emitted retired voice-to-MIDI output");
    }
    instance->releaseResources();
    std::cout << "PASS native VST3 scanner, instantiation, " << instance->getParameters().size()
              << " parameters, 44.1/48/96/192k audio and state\n";
}
} // namespace
int main(int argc, char **argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    try {
        if (argc == 4 && juce::String(argv[1]) == "--insert-button") {
            insertButtonCheck(juce::File(argv[2]), juce::File(argv[3]));
            return 0;
        }
        if (argc > 2 && juce::String(argv[1]) == "--render-cleaner") {
            TeaVoxProcessor p;
            std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
            showVocalCleaner(p, *editor);
            juce::Component *panel = nullptr;
            auto &desktop = juce::Desktop::getInstance();
            for (int i = 0; i < desktop.getNumComponents(); ++i)
                if (auto *window = dynamic_cast<juce::DialogWindow *>(desktop.getComponent(i)))
                    if (window->getContentComponent() &&
                        window->getContentComponent()->getName() == "Vocal cleaner")
                        panel = window->getContentComponent();
            require(panel != nullptr, "Cleaner dialog missing");
            auto image = panel->createComponentSnapshot(panel->getLocalBounds(), true, 1.5f);
            juce::File out(argv[2]);
            out.getParentDirectory().createDirectory();
            require(!out.exists() || out.deleteFile(), "Cannot replace cleaner screenshot");
            auto stream = out.createOutputStream();
            require(stream != nullptr, "Cannot write cleaner screenshot");
            juce::PNGImageFormat png;
            require(png.writeImageToStream(image, *stream), "Cleaner screenshot failed");
            std::cout << "RENDER " << out.getFullPathName() << "\n";
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--migration-test") {
            retiredMidiStateIsInert();
            std::cout << "PASS retired TeaMIDI state is inert\n";
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--profile") {
            require(argc == 3, "Pass the full path to TeaVOX Open.vst3");
            profileLifecycle(argv[2]);
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--profile-editor") {
            profileLifecycle();
            return 0;
        }
        if (argc > 1 && juce::String(argv[1]) == "--new-tests") {
            int failures = 0;
            for (auto test : {gateIntegration, retiredMidiStateIsInert, legacyAutomationOrderIsStable})
                try {
                    test();
                    std::cout << "PASS new integration\n";
                } catch (const std::exception &e) {
                    ++failures;
                    std::cerr << "FAIL " << e.what() << "\n";
                }
            return failures ? 1 : 0;
        }
        insertCleanerProcessorFlow();
        std::cout << "PASS insert capture, automatic replay, project recall and host bypass\n";
        cleanerEditorLifetime();
        std::cout << "PASS cleaner closes safely when DAW destroys editor/processor\n";
        cleanerStateAndProcessing();
        std::cout << "PASS B2 cleaner recall, legacy defaults and live processing\n";
        retiredMidiStateIsInert();
        std::cout << "PASS retired TeaMIDI state has no audio or MIDI effect\n";
        legacyAutomationOrderIsStable();
        std::cout << "PASS all 217 legacy automation IDs and indices\n";
        gateAndRetiredStateRoundTrip();
        std::cout << "PASS Gate and retired parameter state round trip\n";
        version02SnapshotDefaultsNewModules();
        std::cout << "PASS 0.2 sessions default Gate/MIDI disabled\n";
        gateIntegration();
        std::cout << "PASS integrated TeaGate attenuation\n";
        legacyStateDoesNotInheritNewEffects();
        std::cout << "PASS legacy sessions default newly added effects\n";
        hostResetClearsPendingEffects();
        std::cout << "PASS host reset clears old echoes/tails\n";
        effectVisualizers();
        std::cout << "PASS stage graphs and direct stereo edits\n";
        controlInfoHelp();
        std::cout << "PASS explicit info and accessible control help without hover popups\n";
        hostTempoAndAutomationRemainLive();
        std::cout << "PASS host tempo and gain automation with stable controls\n";
        equalizerDirectControls();
        std::cout << "PASS direct EQ node drag, wheel, keyboard and retained gain range\n";
        stateRecall();
        std::cout << "PASS state recall and invalid state\n";
        spatialRoutingControlsAndRecall();
        std::cout << "PASS full routing UI, throw edits, expanded catalog and spatial state recall\n";
        reorderedLatencyAndActualProcessing();
        std::cout << "PASS arbitrary chain latency and audible processing order\n";
        presetCoverage();
        std::cout << "PASS artist presets preserve song key\n";
        bypassAlignment();
        std::cout << "PASS reported bypass latency\n";
        finiteVariableBlocks();
        std::cout << "PASS sample rates, blocks and finite audio\n";
        mixAlignment();
        std::cout << "PASS dry/wet alignment\n";
        hostBypassDoesNotReplayOldAudio();
        std::cout << "PASS host bypass resumes without stale audio\n";
        hostBypassUsesUngainedInput();
        std::cout << "PASS host bypass returns ungained input\n";
        userPresetRoundTrip();
        std::cout << "PASS user preset save/load\n";
        timedMidiIsBlockIndependent();
        std::cout << "PASS sample-positioned MIDI across block sizes\n";
        activeSatResumeIsContinuous();
        std::cout << "PASS active saturation resumes continuously\n";
        midiReleaseDuringBypass();
        std::cout << "PASS MIDI release during host bypass\n";
        sysExIsIgnored();
        std::cout << "PASS large SysEx ignored\n";
        livePitchWhenEditorIsOpen();
        std::cout << "PASS real pitch metering while editor open\n";
        liveEQSpectrumFollowsAudio();
        std::cout << "PASS real input/output EQ analyzer frames\n";
        newEffectsProduceAudibleOutput();
        std::cout << "PASS new delay/reverb in complete chain\n";
        advancedDisclosureRetainsControls();
        std::cout << "PASS essentials/advanced control reachability and parameter preservation\n";
        if (argc > 1 && juce::String(argv[1]) == "--benchmark")
            benchmark();
        if (argc > 2 && juce::String(argv[1]) == "--validate")
            validateVST(argv[2]);
        if (argc > 2 && juce::String(argv[1]) == "--export-presets") {
            TeaVoxProcessor p;
            juce::File folder = juce::File::getCurrentWorkingDirectory().getChildFile(argv[2]);
            folder.createDirectory();
            for (int i = 0; i < p.getNumPrograms(); ++i) {
                p.setCurrentProgram(i);
                require(p.saveUserPreset(folder.getChildFile(
                            juce::File::createLegalFileName(p.getProgramName(i)) + ".teavox")),
                        "Factory preset export failed");
            }
            std::cout << "EXPORTED " << p.getNumPrograms() << " factory presets\n";
        }
        if (argc > 2 && juce::String(argv[1]) == "--render") {
            TeaVoxProcessor p;
            p.prepareToPlay(48000, 512);
            std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
            editor->setSize(1120, 740);
            editor->addToDesktop(juce::ComponentPeer::windowIsTemporary);
            editor->setVisible(true);
            juce::File output = juce::File::getCurrentWorkingDirectory().getChildFile(argv[2]);
            output.getParentDirectory().createDirectory();
            const auto capture = [&](const juce::File &destination) {
                auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.5f);
                require(!destination.existsAsFile() || destination.deleteFile(),
                        "Could not replace preview");
                auto stream = destination.createOutputStream();
                require(stream != nullptr, "Could not create preview");
                juce::PNGImageFormat png;
                require(png.writeImageToStream(image, *stream), "Preview render failed");
                std::cout << "RENDER " << destination.getFullPathName() << "\n";
            };
            const auto bottom = [&](const juce::String &name) {
                const auto find = [&](auto &&self, juce::Component &c) -> juce::Viewport * {
                    if (auto *v = dynamic_cast<juce::Viewport *>(&c))
                        return v;
                    for (auto *child : c.getChildren())
                        if (child->isVisible())
                            if (auto *found = self(self, *child))
                                return found;
                    return nullptr;
                };
                if (auto *viewport = find(find, *editor)) {
                    if (auto *content = viewport->getViewedComponent()) {
                        viewport->setViewPosition(0, content->getHeight());
                        capture(output.getSiblingFile(name + "-bottom.png"));
                        viewport->setViewPosition(0, 0);
                    }
                }
            };
            capture(output.getSiblingFile("Overview-initial.png"));
            editor->setSize(896, 592);
            capture(output.getSiblingFile("Overview-initial-896.png"));
            editor->setSize(1120, 740);
            const auto showOverview = [&](auto &&self, juce::Component &c) -> bool {
                if (auto *b = dynamic_cast<juce::Button *>(&c); b && b->getButtonText() == "Overview") {
                    b->onClick();
                    return true;
                }
                for (auto *child : c.getChildren())
                    if (self(self, *child))
                        return true;
                return false;
            };
            require(showOverview(showOverview, *editor), "Missing Overview tab");
            capture(output);
            for (const auto *page : {"TeaTune", "TeaComp", "TeaSat", "TeaDeEss", "TeaVerb", "TeaDelay",
                                     "TeaDrive", "TeaEQ", "TeaGate", "Tealy"}) {
                const auto select = [&](auto &&self, juce::Component &component) -> bool {
                    if (auto *button = dynamic_cast<juce::Button *>(&component);
                        button && button->getButtonText() == page) {
                        if (button->onClick)
                            button->onClick();
                        return true;
                    }
                    for (auto *child : component.getChildren())
                        if (self(self, *child))
                            return true;
                    return false;
                };
                require(select(select, *editor), "Missing module tab");
                const auto disclose = [&](auto &&self, juce::Component &c) -> juce::Button * {
                    if (auto *b = dynamic_cast<juce::Button *>(&c);
                        b && b->getComponentID() == "advanced.controls" && b->isVisible())
                        return b;
                    for (auto *child : c.getChildren())
                        if (auto *b = self(self, *child))
                            return b;
                    return nullptr;
                };
                if (auto *advanced = disclose(disclose, *editor)) {
                    capture(output.getSiblingFile(juce::String(page) + "-essentials.png"));
                    editor->setSize(896, 592);
                    capture(output.getSiblingFile(juce::String(page) + "-essentials-896.png"));
                    editor->setSize(1120, 740);
                    if (!advanced->getToggleState())
                        advanced->onClick();
                }
                capture(output.getSiblingFile(juce::String(page) + ".png"));
                if (juce::String(page) == "TeaVerb" || juce::String(page) == "TeaDelay") {
                    juce::MemoryBlock previous;
                    p.getStateInformation(previous);
                    const bool verb = juce::String(page) == "TeaVerb";
                    set(p, verb ? "verb.enabled" : "delay.enabled", 1);
                    set(p, verb ? "verb.spectralDuck" : "delay.duck", 85);
                    if (verb) {
                        set(p, "verb.widthLow", 50);
                        set(p, "verb.widthMid", 115);
                        set(p, "verb.widthHigh", 155);
                    } else
                        set(p, "delay.throwEnabled", 1);
                    editor->setVisible(true);
                    juce::AudioBuffer<float> buffer(2, 512);
                    juce::MidiBuffer midi;
                    double time = 0;
                    for (int block = 0; block < 180; ++block) {
                        for (int i = 0; i < 512; ++i) {
                            time += 1. / 48000;
                            const float value =
                                .24f *
                                float(std::sin(time * 2 * juce::MathConstants<double>::pi * 180) +
                                      .5 * std::sin(time * 2 * juce::MathConstants<double>::pi * 1300) +
                                      .2 * std::sin(time * 2 * juce::MathConstants<double>::pi * 5200));
                            buffer.setSample(0, i, value);
                            buffer.setSample(1, i, value);
                        }
                        midi.clear();
                        p.processBlock(buffer, midi);
                    }
                    juce::Thread::sleep(55);
                    juce::Timer::callPendingTimersSynchronously();
                    capture(output.getSiblingFile(juce::String(page) + "-live.png"));
                    p.setStateInformation(previous.getData(), int(previous.getSize()));
                }
                if (juce::String(page) == "Tealy") {
                    const auto component = [&](auto &&self, juce::Component &c,
                                               const juce::String &id) -> juce::Component * {
                        if (c.getComponentID() == id)
                            return &c;
                        for (auto *child : c.getChildren())
                            if (auto *result = self(self, *child, id))
                                return result;
                        return nullptr;
                    };
                    auto *prompt =
                        dynamic_cast<juce::TextEditor *>(component(component, *editor, "tealy.prompt"));
                    auto *ask = dynamic_cast<juce::Button *>(component(component, *editor, "tealy.ask"));
                    if (auto *speak = dynamic_cast<juce::ToggleButton *>(
                            component(component, *editor, "tealy.speakReplies")))
                        speak->setToggleState(false, juce::dontSendNotification);
                    require(prompt && ask, "Missing Tealy recording controls");
                    const auto *initial = component(component, *editor, "tealy.welcome");
                    if (initial && initial->isVisible()) {
                        auto *provider = dynamic_cast<juce::ComboBox *>(
                            component(component, *editor, "tealy.provider"));
                        require(provider, "Missing provider selector");
                        provider->setSelectedId(5, juce::sendNotificationSync);
                        capture(output.getSiblingFile("Tealy-custom-setup.png"));
                        provider->setSelectedId(1, juce::sendNotificationSync);
                        auto *skip =
                            dynamic_cast<juce::Button *>(component(component, *editor, "tealy.offline"));
                        require(skip && skip->onClick, "Missing offline setup bypass");
                        skip->onClick();
                        require(select(select, *editor), "Tealy unavailable after setup bypass");
                    }
                    prompt->setText("Yeezus Kanye grit, tight and dry");
                    ask->onClick();
                    capture(output.getSiblingFile("Tealy-suggestion.png"));
                    editor->setSize(896, 592);
                    capture(output.getSiblingFile("Tealy-896.png"));
                    editor->setSize(1120, 740);
                    prompt->setText("make it better");
                    ask->onClick();
                    capture(output.getSiblingFile("Tealy-followup.png"));
                    const auto online = [&](auto &&self, juce::Component &c) -> bool {
                        if (auto *combo = dynamic_cast<juce::ComboBox *>(&c);
                            combo && combo->getName() == "Tealy connection mode") {
                            combo->setSelectedId(2, juce::sendNotificationSync);
                            return true;
                        }
                        for (auto *child : c.getChildren())
                            if (self(self, *child))
                                return true;
                        return false;
                    };
                    require(online(online, *editor), "Missing Tealy online mode");
                    ask->onClick();
                    capture(output.getSiblingFile("Tealy-connection.png"));
                }
                if (juce::String(page) == "TeaGate")
                    bottom("TeaGate");
                if (juce::String(page) == "TeaGate") {
                    set(p, "gate.enabled", 1);
                    set(p, "gate.threshold", -32);
                    juce::AudioBuffer<float> signal(2, 512);
                    juce::MidiBuffer midi;
                    double phase = 0;
                    const auto feed = [&](float level, int blocks) {
                        for (int block = 0; block < blocks; ++block) {
                            for (int i = 0; i < 512; ++i) {
                                phase += 2 * juce::MathConstants<double>::pi * 220 / 48000;
                                float x = level * static_cast<float>(std::sin(phase) +
                                                                     .25 * std::sin(phase * 5));
                                signal.setSample(0, i, x);
                                signal.setSample(1, i, x);
                            }
                            midi.clear();
                            p.processBlock(signal, midi);
                            if (block % 5 == 0) {
                                juce::Thread::sleep(55);
                                juce::Timer::callPendingTimersSynchronously();
                            }
                        }
                    };
                    feed(.2f, 80);
                    capture(output.getSiblingFile("TeaGate-live.png"));
                    feed(.0005f, 100);
                    capture(output.getSiblingFile("TeaGate-closed.png"));
                    for (const auto &size : {juce::Point<int>{896, 592}, juce::Point<int>{1680, 1110}}) {
                        editor->setSize(size.x, size.y);
                        capture(output.getSiblingFile("TeaGate-" + juce::String(size.x) + ".png"));
                    }
                    editor->setSize(1120, 740);
                }
                if (juce::String(page) == "TeaTune" || juce::String(page) == "TeaEQ") {
                    set(p, "tune.enabled", 1);
                    set(p, "tune.speed", 0);
                    set(p, "eq.enabled", 1);
                    set(p, "eq.b4.gain", 9);
                    set(p, "eq.b4.freq", 1000);
                    juce::AudioBuffer<float> signal(2, 512);
                    juce::MidiBuffer midi;
                    double phase = 0;
                    for (int block = 0; block < 100; ++block) {
                        for (int i = 0; i < 512; ++i) {
                            phase += 2 * juce::MathConstants<double>::pi * 220 / 48000;
                            const float x = (float)(.15 * std::sin(phase) + .06 * std::sin(phase * 5) +
                                                    .025 * std::sin(phase * 13));
                            signal.setSample(0, i, x);
                            signal.setSample(1, i, x);
                        }
                        p.processBlock(signal, midi);
                        if (block % 5 == 0) {
                            juce::Thread::sleep(55);
                            juce::Timer::callPendingTimersSynchronously();
                        }
                    }
                    capture(output.getSiblingFile(juce::String(page) + "-live.png"));
                    if (juce::String(page) == "TeaEQ") {
                        const auto findSlider = [&](auto &&self, juce::Component &c) -> juce::Slider * {
                            if (auto *slider = dynamic_cast<juce::Slider *>(&c);
                                slider && slider->getName() == "EQ band 1 gain")
                                return slider;
                            for (auto *child : c.getChildren())
                                if (child->isVisible())
                                    if (auto *slider = self(self, *child))
                                        return slider;
                            return nullptr;
                        };
                        if (auto *slider = findSlider(findSlider, *editor)) {
                            juce::TooltipWindow tip(editor.get(), 600);
                            tip.setLookAndFeel(&slider->getLookAndFeel());
                            tip.displayTip(editor->localPointToGlobal(juce::Point<int>{430, 360}),
                                           slider->getTooltip());
                            capture(output.getSiblingFile("TeaEQ-tooltip.png"));
                            tip.hideTip();
                            tip.setLookAndFeel(nullptr);
                        }
                    }
                    editor->setSize(896, 592);
                    capture(output.getSiblingFile(juce::String(page) + "-896.png"));
                    editor->setSize(1120, 740);
                    for (int block = 0; block < 100; ++block) {
                        signal.clear();
                        p.processBlock(signal, midi);
                        if (block % 5 == 0) {
                            juce::Thread::sleep(55);
                            juce::Timer::callPendingTimersSynchronously();
                        }
                    }
                    capture(output.getSiblingFile(juce::String(page) + "-silence.png"));
                }
            }
        }
        std::cout << "ALL PROCESSOR TESTS PASSED\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL " << e.what() << "\n";
        return 1;
    }
}
