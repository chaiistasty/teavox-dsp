#pragma once

// Settings curves are labelled as previews. Only measured reductions and levels
// use live meters; no synthetic waveform is presented as the incoming vocal.
class StageGraph final : public juce::Component {
  public:
    StageGraph(TeaVoxProcessor &p, juce::String stage) : processor(p), kind(std::move(stage)) {
        setName(kind + " stage graph");
        setComponentID("stage.graph." + kind);
        for (const auto &spec : tea::parameterSpecs)
            if (juce::String(spec.id).startsWith(kind + "."))
                raw.push_back({spec.id, p.parameters.getRawParameterValue(spec.id),
                               std::numeric_limits<float>::quiet_NaN()});
        tick();
    }
    void tick() {
        if (!isShowing() && initialized)
            return;
        bool changed = !initialized;
        for (auto &value : raw) {
            const auto next = value.parameter->load(std::memory_order_relaxed);
            if (next != value.value) {
                value.value = next;
                changed = true;
            }
        }
        const float next = kind == "comp"    ? processor.meterComp.load(std::memory_order_relaxed)
                           : kind == "deess" ? processor.meterDeEss.load(std::memory_order_relaxed)
                           : kind == "delay" ? processor.getDelayDuckReduction()
                           : kind == "gate" ? processor.meterGateDetector.load(std::memory_order_relaxed)
                                            : 0;
        if (std::abs(next - live) > .05f) {
            live = next;
            changed = true;
        }
        initialized = true;
        if (changed) {
            setDescription(kind + " settings graph. " +
                           (kind == "comp" || kind == "deess"
                                ? "Threshold " + juce::String(v("threshold"), 1) +
                                      " dB. Measured reduction " + juce::String(live, 1) + " dB."
                                : "Preview updates with the actual effect controls."));
            repaint();
        }
    }
    void setBand(int index) {
        if (band != index) {
            band = index;
            repaint();
        }
    }
    void paint(juce::Graphics &g) override {
        panel(g, getLocalBounds().toFloat(), 3, true);
        const juce::String title = kind == "comp"    ? "Compression curve"
                                   : kind == "deess" ? "Sibilance reduction"
                                   : kind == "gate"  ? "Expansion curve"
                                   : kind == "sat"   ? "Band transfer"
                                   : kind == "drive" ? "Drive transfer"
                                   : kind == "delay" ? "Echo & ducking"
                                                     : "Reverb decay";
        text(g, title, {13, 8, getWidth() - 26, 22}, 13, ink, true);
        const auto r =
            getLocalBounds().toFloat().reduced(29, 0).withTrimmedTop(48).withTrimmedBottom(49);
        g.setColour(shadow.withAlpha(.52f));
        for (int i = 0; i <= 4; ++i) {
            g.drawHorizontalLine(juce::roundToInt(r.getY() + r.getHeight() * i / 4), r.getX(),
                                 r.getRight());
            g.drawVerticalLine(juce::roundToInt(r.getX() + r.getWidth() * i / 4), r.getY(),
                               r.getBottom());
        }
        g.setColour(accent.withAlpha(.03f));
        for (int y = juce::roundToInt(r.getY()); y < r.getBottom(); y += 3)
            g.drawHorizontalLine(y, r.getX(), r.getRight());
        juce::Path curve;
        const auto point = [&](float x, float y) {
            return juce::Point<float>(r.getX() + x * r.getWidth(),
                                      r.getBottom() - juce::jlimit(0.f, 1.f, y) * r.getHeight());
        };
        if (kind == "comp" || kind == "gate") {
            const float threshold = kind == "gate"
                                        ? processor.meterGateThreshold.load(std::memory_order_relaxed)
                                        : v("threshold");
            constexpr float ratios[]{1.5f, 2, 3, 4, 6, 10, 100};
            const float ratio =
                kind == "gate" ? v("ratio") : ratios[juce::jlimit(0, 6, (int)v("ratio"))];
            const float range = kind == "gate" ? v("range") : 0, knee = kind == "gate"
                                                                            ? v("knee")
                                                                            : (v("knee") == 0   ? 0.f
                                                                               : v("knee") == 1 ? 6.f
                                                                                                : 12.f);
            const float makeup = kind == "comp" ? v("makeup") : 0;
            const auto staticOutput = [&](float input) {
                const float above = kind == "gate" ? threshold - input : input - threshold;
                float over = juce::jmax(0.f, above);
                if (knee > 0 && above > -knee * .5f && above < knee * .5f)
                    over = (above + knee * .5f) * (above + knee * .5f) / (2 * knee);
                const float reduction =
                    kind == "gate" ? juce::jmin(range, over * (ratio - 1)) : over * (1 - 1 / ratio);
                return input - reduction + makeup;
            };
            g.setColour(muted.withAlpha(.32f));
            g.drawLine({point(0, 0), point(1, 1)}, 1);
            for (int i = 0; i <= 180; ++i) {
                const float x = i / 180.f;
                const auto pt = point(x, (staticOutput(-72 + 72 * x) + 72) / 72);
                if (i == 0)
                    curve.startNewSubPath(pt);
                else
                    curve.lineTo(pt);
            }
            const auto tx = point((threshold + 72) / 72, 0).x;
            g.setColour(accent.withAlpha(.42f));
            g.drawVerticalLine(juce::roundToInt(tx), r.getY(), r.getBottom());
            if (kind == "gate" && live > -90) {
                const auto pt = point((live + 72) / 72, (staticOutput(live) + 72) / 72);
                g.setColour(ink);
                g.fillEllipse(pt.x - 3, pt.y - 3, 6, 6);
            }
            measurement(g, "-72", {15, getHeight() - 45, 45, 14}, 9, muted);
            measurement(g, "0 dBFS", {getWidth() - 77, getHeight() - 45, 65, 14}, 9, muted,
                        juce::Justification::centredRight);
            text(g,
                 kind == "gate" ? "Target curve / live detector dot"
                                : "Steady-state target / input to output",
                 {13, getHeight() - 25, getWidth() - 26, 16}, 9, muted);
            measurement(g,
                        kind == "comp" ? "GR " + juce::String(live, 1) + " dB"
                                       : "THR " + juce::String(threshold, 1) + " dBFS",
                        {13, 30, getWidth() - 26, 16}, 10, accent);
        } else if (kind == "deess") {
            const float range = v("range"), ratio = v("ratio"), threshold = v("threshold");
            for (int i = 0; i <= 180; ++i) {
                const float x = i / 180.f,
                            gr = juce::jmin(range,
                                            juce::jmax(0.f, -60 + 60 * x - threshold) * (1 - 1 / ratio));
                const auto pt = point(x, gr / 24);
                if (i == 0)
                    curve.startNewSubPath(pt);
                else
                    curve.lineTo(pt);
            }
            measurement(
                g, juce::String(v("frequency") / 1000, 1) + " kHz / GR " + juce::String(live, 1) + " dB",
                {13, 30, getWidth() - 26, 16}, 10, accent);
            text(g, "Detector input -60 to 0 dBFS", {13, getHeight() - 42, getWidth() - 26, 16}, 9,
                 muted);
            text(g, "Reduction target 0 to 24 dB", {13, getHeight() - 25, getWidth() - 26, 16}, 9,
                 muted);
        } else if (kind == "sat" || kind == "drive") {
            const bool sat = kind == "sat";
            const auto prefix = "b" + juce::String(band + 1) + ".";
            const float drive = juce::Decibels::decibelsToGain(v(sat ? "drive" : "amount") +
                                                               (sat ? v(prefix + "drive") : 0));
            const int style = (int)v(sat ? prefix + "style" : "style");
            const float mix = v("mix") * .01f,
                        bandMix = sat ? (1.f - 1.f / drive) * v(prefix + "mix") * .01f : 1,
                        bias = sat ? 0 : v("bias"),
                        trim = juce::Decibels::decibelsToGain(v(sat ? prefix + "level" : "output"));
            const auto shape = [&](float x) {
                constexpr int mapping[]{0, 1, 0, 4, 5, 6};
                return !sat && style == 2
                           ? juce::jlimit(-1.f, 1.f, x)
                           : tea::saturationCurve(x, sat ? style : mapping[juce::jlimit(0, 5, style)],
                                                  drive);
            };
            g.setColour(muted.withAlpha(.32f));
            g.drawLine({point(0, 0), point(1, 1)}, 1);
            for (int i = 0; i <= 220; ++i) {
                const float x = -1 + i / 110.f, shaped = shape(x * drive + bias) - shape(bias),
                            out = x + mix * ((x + bandMix * (shaped - x)) * trim - x);
                const auto pt = point((x + 1) * .5f, (out + 1) * .5f);
                if (i == 0)
                    curve.startNewSubPath(pt);
                else
                    curve.lineTo(pt);
            }
            measurement(g,
                        sat ? "BAND " + juce::String(band + 1) + " / " +
                                  juce::String(v("drive") + v(prefix + "drive"), 1) + " dB"
                            : "TONE " + juce::String(v("tone") / 1000, 1) + " kHz",
                        {13, 30, getWidth() - 26, 16}, 10, accent);
            text(g, "Static waveshaping / -1 to +1", {13, getHeight() - 42, getWidth() - 26, 16}, 9,
                 muted);
            text(g, sat ? "Selected band / before crossover sum" : "Before tone filter / dry-wet blend",
                 {13, getHeight() - 25, getWidth() - 26, 16}, 9, muted);
        } else if (kind == "delay") {
            const float feedback = v("feedback") * .01f;
            const bool sync = v("sync") > .5f;
            for (int i = 0; i < 8; ++i) {
                const float x = (i + 1) / 9.f, amplitude = std::pow(feedback, float(i));
                const auto p = point(x, amplitude);
                g.setColour(accent.withAlpha(.22f));
                g.fillRect(p.x - 4, p.y, 8.f, r.getBottom() - p.y);
                g.setColour(accent);
                g.drawLine(p.x, p.y, p.x, r.getBottom(), 2);
            }
            const float h = r.getHeight() * juce::jlimit(0.f, 1.f, live / 24);
            g.setColour(ink.withAlpha(.18f));
            g.fillRect(r.withHeight(h));
            measurement(g, "LIVE DUCK  " + juce::String(live, 1) + " dB", {13, 30, getWidth() - 26, 16},
                        10, accent);
            text(g,
                 sync ? "Repeat amplitudes / host-synced"
                      : "Repeat amplitudes / " + juce::String(v("time"), 0) + " ms",
                 {13, getHeight() - 42, getWidth() - 26, 16}, 9, muted);
            text(g, "Settings preview / actual duck meter", {13, getHeight() - 25, getWidth() - 26, 16},
                 9, muted);
        } else {
            const float decay = juce::jmax(.1f, v("decay")), predelay = v("predelay") * .001f;
            for (int i = 0; i <= 200; ++i) {
                float x = i / 200.f, time = x * (decay + predelay);
                const float y = time < predelay ? 0 : std::pow(.001f, (time - predelay) / decay);
                const auto pt = point(x, y);
                if (i == 0)
                    curve.startNewSubPath(pt);
                else
                    curve.lineTo(pt);
            }
            measurement(g, "RT60 " + juce::String(decay, 1) + " s", {13, 30, getWidth() - 26, 16}, 10,
                        accent);
            text(g, "Nominal decay / predelay + RT60", {13, getHeight() - 25, getWidth() - 26, 16}, 9,
                 muted);
        }
        if (!curve.isEmpty()) {
            g.setColour(accent.withAlpha(.08f));
            g.strokePath(curve, juce::PathStrokeType(6));
            g.setColour(accent);
            g.strokePath(curve, juce::PathStrokeType(1.8f));
        }
    }

  private:
    struct Value {
        juce::String id;
        std::atomic<float> *parameter;
        float value;
    };
    float v(const juce::String &suffix) const {
        const auto id = kind + "." + suffix;
        for (const auto &value : raw)
            if (value.id == id)
                return std::isfinite(value.value) ? value.value : 0;
        return 0;
    }
    TeaVoxProcessor &processor;
    juce::String kind;
    std::vector<Value> raw;
    float live = 0;
    int band = 0;
    bool initialized = false;
};

class StereoGraph final : public juce::Component {
  public:
    explicit StereoGraph(TeaVoxProcessor &p) : processor(p) {
        setName("Three-band stereo width and live spectral ducking");
        setComponentID("verb.stereo.graph");
        setWantsKeyboardFocus(true);
        setDescription("Drag one of the three width handles up to widen or down toward mono. Left and "
                       "Right select a band; Up and Down change its width. Double-click restores 100 "
                       "percent. The shaded reduction bars measure actual spectral reverb ducking. "
                       "Crossovers are 250 hertz and 2.5 kilohertz.");
        for (int i = 0; i < 3; ++i) {
            const char *ids[]{"verb.widthLow", "verb.widthMid", "verb.widthHigh"};
            auto *parameter = processor.parameters.getParameter(ids[i]);
            attachments[i] = std::make_unique<juce::ParameterAttachment>(
                *parameter,
                [this, i](float width) {
                    widths[i] = width;
                    repaint();
                },
                nullptr);
            attachments[i]->sendInitialUpdate();
        }
        tick();
    }
    ~StereoGraph() override { finish(); }
    void tick() {
        if (!isShowing())
            return;
        auto r = processor.getSpectralDuckReduction();
        auto l = processor.getStereoLevels();
        bool changed = false;
        for (int i = 0; i < 3; ++i) {
            r[i] = std::round(r[i] * 10) * .1f;
            if (r[i] != reductions[i]) {
                reductions[i] = r[i];
                changed = true;
            }
        }
        for (int i = 0; i < 2; ++i) {
            l[i] = std::round(l[i] * 1000) * .001f;
            if (l[i] != levels[i]) {
                levels[i] = l[i];
                changed = true;
            }
        }
        if (changed)
            repaint();
    }
    void paint(juce::Graphics &g) override {
        panel(g, getLocalBounds().toFloat(), 3, true);
        text(g, "Drag stereo width", {14, 7, 225, 22}, 13, ink, true);
        measurement(g,
                    "WET L " + juce::String(juce::Decibels::gainToDecibels(levels[0], -90.f), 0) +
                        " / R " + juce::String(juce::Decibels::gainToDecibels(levels[1], -90.f), 0) +
                        " dBFS",
                    {245, 10, getWidth() - 260, 18}, 9, muted, juce::Justification::centredRight);
        const auto r = plot();
        const float cell = r.getWidth() / 3;
        for (int line = 0; line <= 4; ++line) {
            const float y = r.getY() + r.getHeight() * line / 4;
            g.setColour(shadow.withAlpha(line == 2 ? .85f : .4f));
            g.drawHorizontalLine(juce::roundToInt(y), r.getX(), r.getRight());
        }
        for (int i = 0; i < 3; ++i) {
            const float x = r.getX() + cell * (i + .5f),
                        y = r.getBottom() - r.getHeight() * widths[i] / 200;
            g.setColour(shadow);
            g.drawVerticalLine(juce::roundToInt(r.getX() + cell * i), r.getY(), r.getBottom());
            g.setColour(accent.withAlpha(.10f));
            g.fillRect(x - cell * .28f, y, cell * .56f, r.getBottom() - y);
            g.setColour(i == selected ? ink : accent);
            g.drawLine(x - cell * .28f, y, x + cell * .28f, y, 1.5f);
            g.fillEllipse(x - 5, y - 5, 10, 10);
            const char *names[]{"LOW  <250 Hz", "MID  250-2.5k", "HIGH  >2.5k"};
            measurement(g, names[i],
                        {juce::roundToInt(r.getX() + cell * i), 33, juce::roundToInt(cell), 15}, 9,
                        muted, juce::Justification::centred);
            measurement(g, juce::String(widths[i], 0) + "%",
                        {juce::roundToInt(x) - 34,
                         juce::jlimit(49, getHeight() - 60, juce::roundToInt(y) - 22), 68, 16},
                        11, ink, juce::Justification::centred);
            const auto meter =
                juce::Rectangle<float>(r.getX() + cell * i + 12, getHeight() - 40, cell - 24, 5);
            g.setColour(shadow);
            g.fillRect(meter);
            g.setColour(accent);
            g.fillRect(meter.withWidth(meter.getWidth() * juce::jlimit(0.f, 1.f, reductions[i] / 24)));
            measurement(
                g, "DUCK  " + juce::String(reductions[i], 1) + " dB",
                {juce::roundToInt(r.getX() + cell * i), getHeight() - 28, juce::roundToInt(cell), 17}, 9,
                muted, juce::Justification::centred);
        }
        measurement(g, "200", {2, 51, 26, 15}, 8, muted);
        measurement(g, "100", {2, juce::roundToInt(r.getCentreY()) - 7, 26, 15}, 8, muted);
        measurement(g, "0", {4, juce::roundToInt(r.getBottom()) - 9, 23, 15}, 8, muted);
        if (hasKeyboardFocus(true)) {
            g.setColour(accent);
            g.drawRect(getLocalBounds().reduced(1), 1);
        }
    }
    void focusGained(FocusChangeType) override { repaint(); }
    void focusLost(FocusChangeType) override {
        finish();
        repaint();
    }
    void mouseDown(const juce::MouseEvent &e) override {
        finish();
        grabKeyboardFocus();
        if (!plot().expanded(10).contains(e.position))
            return;
        selected = bandAt(e.position.x);
        attachments[selected]->beginGesture();
        dragging = true;
        adjust(e.position.y);
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        if (dragging)
            adjust(e.position.y);
    }
    void mouseUp(const juce::MouseEvent &) override { finish(); }
    void mouseDoubleClick(const juce::MouseEvent &e) override {
        finish();
        if (!plot().expanded(10).contains(e.position))
            return;
        selected = bandAt(e.position.x);
        attachments[selected]->setValueAsCompleteGesture(100);
    }
    bool keyPressed(const juce::KeyPress &key) override {
        if (key.getKeyCode() == juce::KeyPress::leftKey ||
            key.getKeyCode() == juce::KeyPress::rightKey || key.getKeyCode() == juce::KeyPress::upKey ||
            key.getKeyCode() == juce::KeyPress::downKey)
            finish();
        if (key == juce::KeyPress::leftKey) {
            selected = juce::jmax(0, selected - 1);
            repaint();
            return true;
        }
        if (key == juce::KeyPress::rightKey) {
            selected = juce::jmin(2, selected + 1);
            repaint();
            return true;
        }
        if (key.getKeyCode() == juce::KeyPress::upKey || key.getKeyCode() == juce::KeyPress::downKey) {
            const float step = key.getModifiers().isShiftDown() ? 1.f : 5.f;
            attachments[selected]->setValueAsCompleteGesture(juce::jlimit(
                0.f, 200.f,
                widths[selected] + (key.getKeyCode() == juce::KeyPress::upKey ? step : -step)));
            return true;
        }
        return false;
    }

  private:
    juce::Rectangle<float> plot() const {
        return getLocalBounds().toFloat().reduced(28, 0).withTrimmedTop(66).withTrimmedBottom(50);
    }
    int bandAt(float x) const {
        return juce::jlimit(0, 2, int((x - plot().getX()) * 3 / plot().getWidth()));
    }
    void adjust(float y) {
        const auto r = plot();
        attachments[selected]->setValueAsPartOfGesture(
            juce::jlimit(0.f, 200.f, 200 * (r.getBottom() - y) / r.getHeight()));
    }
    void finish() {
        if (dragging) {
            attachments[selected]->endGesture();
            dragging = false;
        }
    }
    TeaVoxProcessor &processor;
    std::array<std::unique_ptr<juce::ParameterAttachment>, 3> attachments;
    std::array<float, 3> widths{{100, 100, 100}}, reductions{};
    std::array<float, 2> levels{};
    int selected = 0;
    bool dragging = false;
};
