#pragma once
#include <algorithm>

// Included inside the editor's private namespace so new pages share its controls and finish.
class PageSheet final : public juce::Component {
  public:
    void heading(juce::String label, int y) { headings.emplace_back(std::move(label), y); }
    void add(juce::AudioProcessorValueTreeState &state, const juce::String &id,
             const juce::String &label, int column, int y, Control::Kind kind = Control::dial,
             const juce::String &unit = {}) {
        if (state.getParameter(id) == nullptr)
            return;
        auto c = std::make_unique<Control>(state, id, label, kind, unit);
        c->setBounds(8 + column * 171, y, 162, 111);
        addAndMakeVisible(*c);
        controls.push_back(std::move(c));
    }
    void paint(juce::Graphics &g) override {
        if (!showHeadings) {
            text(g,
                 "Quiet between phrases. Set Threshold above the room noise, then shape the opening and "
                 "release.",
                 {18, 5, 990, 28}, 12, muted);
            return;
        }
        for (const auto &h : headings) {
            text(g, h.first, {18, h.second, 990, 20}, 10, muted, true);
            g.setColour(shadow.withAlpha(0.55f));
            g.drawHorizontalLine(h.second + 24, 18, 1008);
        }
    }
    bool showHeadings = true;
    std::vector<std::unique_ptr<Control>> controls;

  private:
    std::vector<std::pair<juce::String, int>> headings;
};

class ExtendedGatePage final : public juce::Component {
  public:
    explicit ExtendedGatePage(TeaVoxProcessor &p) : processor(p), graph(p, "gate") {
        viewport.setViewedComponent(&sheet, false);
        viewport.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport);
        addAndMakeVisible(graph);
        sheet.setSize(720, 780);
        addAndMakeVisible(cleanerButton);
        cleanerButton.setButtonText("Vocal cleaner / B2");
        cleanerButton.onClick = [this] { showVocalCleaner(processor, *this); };
        struct Field {
            const char *id;
            const char *name;
            Control::Kind kind;
            const char *unit;
        };
        const std::array<Field, 22> fields{{{"threshold", "Threshold", Control::dial, " dB"},
                                            {"hysteresis", "Hysteresis", Control::dial, " dB"},
                                            {"range", "Floor / range", Control::dial, " dB"},
                                            {"ratio", "Expansion ratio", Control::dial, ":1"},
                                            {"knee", "Soft knee", Control::dial, " dB"},
                                            {"adaptive", "Adaptive", Control::toggle, ""},
                                            {"attack", "Attack", Control::dial, " ms"},
                                            {"hold", "Hold", Control::dial, " ms"},
                                            {"release", "Release", Control::dial, " ms"},
                                            {"lookahead", "Lookahead", Control::dial, " ms"},
                                            {"margin", "Noise margin", Control::dial, " dB"},
                                            {"learn", "Learn noise", Control::toggle, ""},
                                            {"highpass", "Detector low cut", Control::dial, " Hz"},
                                            {"lowpass", "Detector high cut", Control::dial, " Hz"},
                                            {"detector", "Detector", Control::choice, ""},
                                            {"link", "Stereo link", Control::dial, " %"},
                                            {"keyGain", "Key gain", Control::dial, " dB"},
                                            {"external", "External sidechain", Control::toggle, ""},
                                            {"listen", "Listen to key", Control::toggle, ""},
                                            {"mix", "Parallel mix", Control::dial, " %"},
                                            {"output", "Output trim", Control::dial, " dB"},
                                            {"enabled", "Gate active", Control::toggle, ""}}};
        const char *categories[]{"DETECTION & EXPANSION", "ENVELOPE & ADAPTIVE FLOOR",
                                 "SIDECHAIN & STEREO", "MONITOR & OUTPUT"};
        for (int i = 0; i < (int)fields.size(); ++i) {
            const int row = i / 6, y = row * 148;
            if (i % 6 == 0)
                sheet.heading(categories[row], y);
            const auto &f = fields[(size_t)i];
            sheet.add(processor.parameters, "gate." + juce::String(f.id), f.name, i % 6, y + 30, f.kind,
                      f.unit);
        }
    }
    void setAdvanced(bool value) {
        advanced = value;
        const std::array<int, 6> essentials{0, 2, 6, 7, 8, 19};
        int slot = 0;
        const int columns = advanced ? 4 : 3, cell = 720 / columns;
        for (size_t i = 0; i < sheet.controls.size(); ++i) {
            auto &c = *sheet.controls[i];
            const bool show =
                advanced || std::find(essentials.begin(), essentials.end(), (int)i) != essentials.end();
            c.setVisible(show);
            if (show) {
                c.setBounds(4 + (slot % columns) * cell, 35 + (slot / columns) * 121, cell - 8, 116);
                ++slot;
            }
        }
        sheet.setSize(720, 35 + ((slot + columns - 1) / columns) * 121);
        sheet.showHeadings = false;
        viewport.setViewPosition(0, 0);
        repaint();
    }
    void resized() override {
        graph.setBounds(8, 94, 310, getHeight() - 154);
        cleanerButton.setBounds(20, getHeight() - 50, 286, 36);
        viewport.setBounds(328, 94, getWidth() - 328, getHeight() - 94);
    }
    void tick() {
        if (!isShowing())
            return;
        graph.tick();
        const auto clean = [](float v) {
            return std::isfinite(v) ? std::round(v * 10.0f) / 10.0f : -90.0f;
        };
        const std::array<float, 5> current{
            clean(processor.meterGateDetector.load(std::memory_order_relaxed)),
            clean(processor.meterGateThreshold.load(std::memory_order_relaxed)),
            clean(processor.meterGateNoise.load(std::memory_order_relaxed)),
            clean(processor.meterGateReduction.load(std::memory_order_relaxed)),
            processor.gateOpen.load(std::memory_order_relaxed) ? 1.0f : 0.0f};
        if (current != lastMeter) {
            lastMeter = current;
            repaint(0, 0, getWidth(), 91);
        }
    }
    void paint(juce::Graphics &g) override {
        panel(g, getLocalBounds().toFloat().reduced(2), 16, true);
        const float detector = processor.meterGateDetector.load(std::memory_order_relaxed);
        const float threshold = processor.meterGateThreshold.load(std::memory_order_relaxed);
        const float noise = processor.meterGateNoise.load(std::memory_order_relaxed);
        const float reduction = processor.meterGateReduction.load(std::memory_order_relaxed);
        const bool open = processor.gateOpen.load(std::memory_order_relaxed);
        text(g, open ? "OPEN" : "CLOSED", {20, 9, 130, 28}, 20, open ? phosphor : muted, true);
        measurement(g, "REDUCTION " + juce::String(reduction, 1) + " dB", {180, 11, 270, 22}, 11, ink);
        measurement(g, "NOISE " + juce::String(noise, 1) + " dBFS", {510, 11, 235, 22}, 11, muted);
        measurement(g, "THRESHOLD " + juce::String(threshold, 1) + " dBFS", {775, 11, 260, 22}, 11,
                    muted);
        const juce::Rectangle<float> bar(22, 45, (float)getWidth() - 44, 15);
        g.setColour(shadow);
        g.fillRoundedRectangle(bar, 7);
        const auto position = [&](float db) {
            return bar.getX() + bar.getWidth() * juce::jlimit(0.0f, 1.0f, (db + 90.0f) / 90.0f);
        };
        g.setColour(phosphor.withAlpha(open ? 0.8f : 0.35f));
        g.fillRoundedRectangle(bar.withRight(position(detector)), 7);
        g.setColour(ink);
        g.drawVerticalLine((int)position(threshold), 41, 65);
        g.setColour(muted);
        g.drawVerticalLine((int)position(noise), 45, 60);
        text(g, "-90 dBFS", {23, 65, 100, 16}, 9, muted);
        text(g, "Detector level / threshold marker", {330, 65, 400, 16}, 9, muted, false,
             juce::Justification::centred);
        text(g, "0 dBFS", {getWidth() - 126, 65, 100, 16}, 9, muted, false,
             juce::Justification::centredRight);
    }

  private:
    bool advanced = false;
    TeaVoxProcessor &processor;
    std::array<float, 5> lastMeter{-999, -999, -999, -999, -999};
    StageGraph graph;
    juce::TextButton cleanerButton;
    PageSheet sheet;
    juce::Viewport viewport;
};
