#pragma once
#include "ThrowCurve.h"

// Included inside the editor namespace to share its native controls and palette.
class ThrowEnvelope final : public juce::Component, public juce::SettableTooltipClient {
  public:
    explicit ThrowEnvelope(juce::AudioProcessorValueTreeState &state) {
        setName("Delay throw envelope");
        setComponentID("delay.throw.envelope");
        setWantsKeyboardFocus(true);
        setDescription(
            "Draw the delay send over the selected loop. Higher steps feed more vocal into the echo. "
            "Existing echoes keep ringing. Arrow keys select and adjust steps; Delete silences a step.");
        for (int i = 0; i < 16; ++i) {
            auto *parameter = state.getParameter("delay.throw" + juce::String(i + 1));
            parameters[static_cast<size_t>(i)] = parameter;
            attachments[static_cast<size_t>(i)] = std::make_unique<juce::ParameterAttachment>(
                *parameter,
                [this, i](float v) {
                    values[static_cast<size_t>(i)] = v;
                    repaint();
                },
                nullptr);
            attachments[static_cast<size_t>(i)]->sendInitialUpdate();
        }
    }
    void setPlayhead(int step) {
        if (playhead != step) {
            playhead = step;
            repaint();
        }
    }
    void paint(juce::Graphics &g) override {
        panel(g, getLocalBounds().toFloat(), 3, true);
        text(g, "Delay throw", {14, 6, 180, 24}, 14, ink, true);
        text(g, "Draw where echoes enter", {210, 9, getWidth() - 225, 20}, 11, muted, false,
             juce::Justification::centredRight);
        const auto r = plot();
        const float w = r.getWidth() / 16;
        for (int line = 1; line < 4; ++line) {
            g.setColour(shadow.withAlpha(.5f));
            g.drawHorizontalLine(juce::roundToInt(r.getY() + r.getHeight() * line / 4), r.getX(),
                                 r.getRight());
        }
        for (int i = 0; i < 16; ++i) {
            const float x = r.getX() + i * w;
            g.setColour(shadow.withAlpha(i % 4 == 0 ? .9f : .4f));
            g.drawVerticalLine(juce::roundToInt(x), r.getY(), r.getBottom());
            const auto bar = juce::Rectangle<float>(
                x + 2, r.getBottom() - r.getHeight() * values[static_cast<size_t>(i)] / 100, w - 4,
                r.getHeight() * values[static_cast<size_t>(i)] / 100);
            g.setColour(accent.withAlpha(.17f));
            g.fillRect(bar);
            g.setColour(accent);
            g.fillRect(bar.withHeight(2));
            if (i == selected && hasKeyboardFocus(true)) {
                g.setColour(ink);
                g.drawRect(juce::Rectangle<float>(x + 1, r.getY(), w - 2, r.getHeight()), 1);
            }
            if (i == playhead) {
                g.setColour(ink.withAlpha(.65f));
                g.drawVerticalLine(juce::roundToInt(x + w * .5f), r.getY(), r.getBottom());
            }
            measurement(g, juce::String(i + 1),
                        {juce::roundToInt(x), getHeight() - 20, juce::roundToInt(w), 16}, 9, muted,
                        juce::Justification::centred);
        }
    }
    void mouseDown(const juce::MouseEvent &e) override {
        grabKeyboardFocus();
        lastStep = -1;
        for (auto &a : attachments)
            a->beginGesture();
        drawing = true;
        draw(e.position);
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        if (drawing)
            draw(e.position);
    }
    void mouseUp(const juce::MouseEvent &) override { finish(); }
    ~ThrowEnvelope() override { finish(); }
    bool keyPressed(const juce::KeyPress &key) override {
        if (key == juce::KeyPress::leftKey) {
            selected = juce::jmax(0, selected - 1);
            repaint();
            return true;
        }
        if (key == juce::KeyPress::rightKey) {
            selected = juce::jmin(15, selected + 1);
            repaint();
            return true;
        }
        float v = values[static_cast<size_t>(selected)];
        if (key == juce::KeyPress::upKey)
            v += key.getModifiers().isShiftDown() ? 1.f : 5.f;
        else if (key == juce::KeyPress::downKey)
            v -= key.getModifiers().isShiftDown() ? 1.f : 5.f;
        else if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
            v = 0;
        else
            return false;
        attachments[static_cast<size_t>(selected)]->setValueAsCompleteGesture(
            juce::jlimit(0.f, 100.f, v));
        return true;
    }

  private:
    juce::Rectangle<float> plot() const {
        return getLocalBounds().toFloat().reduced(14, 0).withTrimmedTop(38).withTrimmedBottom(26);
    }
    void finish() {
        if (drawing) {
            for (auto &a : attachments)
                a->endGesture();
            drawing = false;
        }
    }
    void draw(juce::Point<float> p) {
        const auto r = plot();
        const int step = tea::throwStepAt((p.x - r.getX()) / r.getWidth());
        const float value = tea::throwValueAt((p.y - r.getY()) / r.getHeight());
        tea::paintThrowSegment(
            lastStep < 0 ? step : lastStep, lastStep < 0 ? value : lastValue, step, value,
            [this](int i, float v) { attachments[static_cast<size_t>(i)]->setValueAsPartOfGesture(v); });
        lastStep = selected = step;
        lastValue = value;
    }
    std::array<juce::RangedAudioParameter *, 16> parameters{};
    std::array<std::unique_ptr<juce::ParameterAttachment>, 16> attachments;
    std::array<float, 16> values{};
    int selected = 0, lastStep = -1, playhead = -1;
    float lastValue = 0;
    bool drawing = false;
};

class SpatialPage final : public juce::Component {
  public:
    SpatialPage(TeaVoxProcessor &p, bool isDelay)
        : processor(p), delay(isDelay), graph(p, isDelay ? "delay" : "verb") {
        viewport.setViewedComponent(&sheet, false);
        viewport.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport);
        sheet.addAndMakeVisible(graph);
        if (!delay) {
            stereo = std::make_unique<StereoGraph>(processor);
            sheet.addAndMakeVisible(*stereo);
        }
        if (delay) {
            add("delay.time", "Delay time", " ms");
            add("delay.feedback", "Feedback", " %");
            add("delay.mix", "Wet mix", " %");
            add("delay.mode", "Character", {}, Control::choice);
            add("delay.division", "Beat division", {}, Control::choice);
            add("delay.lowcut", "Low cut", " Hz");
            add("delay.highcut", "High cut", " Hz");
            add("delay.duck", "Vocal ducking", " %");
            add("delay.sync", "Host sync", {}, Control::toggle);
            add("delay.throwEnabled", "Enable throws", {}, Control::toggle);
            add("delay.throwLength", "Throw loop", {}, Control::choice);
            envelope = std::make_unique<ThrowEnvelope>(processor.parameters);
            sheet.addAndMakeVisible(*envelope);
        } else {
            add("verb.size", "Room size", " %");
            add("verb.decay", "Decay", " s");
            add("verb.predelay", "Pre-delay", " ms");
            add("verb.mix", "Wet mix", " %");
            add("verb.damping", "Damping", " Hz");
            add("verb.lowcut", "Low cut", " Hz");
            add("verb.width", "Stereo width", " %");
            add("verb.duck", "Vocal ducking", " %");
            add("verb.spectralDuck", "Spectral duck", " %");
            add("verb.tailEq", "Enable tail EQ", {}, Control::toggle);
            add("verb.tailLowcut", "Tail low cut", " Hz");
            add("verb.tailHighcut", "Tail high cut", " Hz");
            add("verb.tailBellFreq", "Tail bell frequency", " Hz");
            add("verb.tailBellGain", "Tail bell gain", " dB");
            add("verb.tailBellQ", "Tail bell Q");
            add("verb.widthLow", "Low width", " %");
            add("verb.widthMid", "Mid width", " %");
            add("verb.widthHigh", "High width", " %");
        }
        setAdvanced(false);
    }
    void setAdvanced(bool value) {
        advanced = value;
        for (auto &field : fields)
            field->setVisible(advanced);
        if (delay) {
            const int essentials[]{0, 1, 2, 3, 4, 8};
            for (int i = 0; i < 6; ++i) {
                auto &c = *fields[essentials[i]];
                c.setVisible(true);
                c.setBounds(326 + (i % 3) * 233, i < 3 ? 40 : 165, 224, i < 3 ? 126 : 75);
            }
            graph.setBounds(8, 40, 304, 180);
            fields[9]->setVisible(true);
            fields[9]->setBounds(8, 234, 155, 51);
            fields[10]->setVisible(true);
            fields[10]->setBounds(161, 235, 150, 102);
            envelope->setBounds(326, 246, 690, 117);
            if (advanced) {
                for (int i = 5; i < 8; ++i)
                    fields[i]->setBounds(8 + (i - 5) * 340, 382, 326, 127);
                sheet.setSize(1030, 520);
            } else
                sheet.setSize(1030, 369);
        } else {
            const int essentials[]{0, 1, 2, 3, 8};
            for (int i = 0; i < 5; ++i) {
                auto &c = *fields[essentials[i]];
                c.setVisible(true);
                c.setBounds(8 + i * 205, 40, 195, 126);
            }
            graph.setBounds(8, 181, 304, 180);
            stereo->setBounds(326, 181, 690, 180);
            int slot = 0;
            if (advanced) {
                for (int i = 0; i < (int)fields.size(); ++i)
                    if (std::find(std::begin(essentials), std::end(essentials), i) ==
                        std::end(essentials)) {
                        fields[i]->setBounds(8 + (slot % 6) * 171, 384 + (slot / 6) * 132, 162, 125);
                        ++slot;
                    }
            }
            sheet.setSize(1030, advanced ? 384 + ((slot + 5) / 6) * 132 : 369);
        }
        viewport.setViewPosition(0, 0);
        tick();
        repaint();
    }
    void resized() override { viewport.setBounds(getLocalBounds()); }
    void tick() {
        if (!isShowing())
            return;
        graph.tick();
        if (stereo)
            stereo->tick();
        if (!delay)
            return;
        const bool sync = processor.parameters.getRawParameterValue("delay.sync")->load() > 0.5f;
        fields[0]->setEnabled(!sync);
        fields[0]->setAlpha(sync ? .4f : 1.f);
        fields[4]->setEnabled(sync);
        fields[4]->setAlpha(sync ? 1.f : .4f);
        const bool throws =
            processor.parameters.getRawParameterValue("delay.throwEnabled")->load() > 0.5f;
        fields[10]->setEnabled(throws);
        if (envelope) {
            envelope->setEnabled(throws);
            envelope->setAlpha(throws ? 1.f : .55f);
            envelope->setPlayhead(throws ? processor.meterThrowStep.load(std::memory_order_relaxed)
                                         : -1);
        }
    }

  private:
    struct Sheet final : juce::Component {
        juce::String caption;
        void paint(juce::Graphics &g) override {
            text(g, caption, {18, 8, getWidth() - 36, 26}, 12, muted);
        }
    } sheet;
    void add(const juce::String &id, const juce::String &name, const juce::String &unit = {},
             Control::Kind kind = Control::dial) {
        auto c = std::make_unique<Control>(processor.parameters, id, name, kind, unit);
        c->setComponentID(id);
        sheet.addAndMakeVisible(*c);
        fields.push_back(std::move(c));
        sheet.caption = delay ? "Keep repeats behind your voice. Draw a throw, then enable it to send "
                                "selected moments into the delay."
                              : "Give your vocal space. Spectral ducking makes room only where your "
                                "voice occupies the tail.";
    }
    TeaVoxProcessor &processor;
    bool delay = false, advanced = false;
    juce::Viewport viewport;
    std::vector<std::unique_ptr<Control>> fields;
    std::unique_ptr<ThrowEnvelope> envelope;
    StageGraph graph;
    std::unique_ptr<StereoGraph> stereo;
};
