#include "PluginEditor.h"
#include <array>
#include <cmath>
#include <vector>
#include <limits>
#include "TeaEQ.h"
#include "TealyPage.h"
#include "EffectIcons.h"
#include "TeaCRTData.h"
#include "ThrowCurve.h"
#include "ChainRouting.h"
#include "TeaSaturationCurves.h"
#include "VocalCleanerPanel.h"

namespace {
constexpr int canvasW = 1120, canvasH = 740;
const juce::Colour chassis{0xff080d09}, light{0xff18271b}, shadow{0xff304a35};
const juce::Colour ink{0xffe4f5df}, muted{0xff9bb49c}, accent{0xffb8f36b}, accentDark{0xff557f3f};
const juce::Colour phosphor{0xffb8f36b}, panelFace{0xff101a12};
const std::array<juce::Colour, 7> eqBandColours{juce::Colour(0xffdc526e), juce::Colour(0xffe58c51),
                                                juce::Colour(0xffd0b35f), juce::Colour(0xff75b582),
                                                juce::Colour(0xff55b4c4), juce::Colour(0xff7889dc),
                                                juce::Colour(0xffb47bcc)};
constexpr int pageCount = 11, moduleCount = 9;
const std::array<juce::String, pageCount> pageNames{"Overview", "TeaTune", "TeaComp",  "TeaDeEss",
                                                    "TeaSat",   "TeaVerb", "TeaDelay", "TeaDrive",
                                                    "TeaEQ",    "TeaGate", "Tealy"};

juce::Font face(float size, bool bold = false) {
    // Reuse resolved system faces instead of repeatedly resolving a named family.
    static const auto regular =
        juce::Typeface::createSystemTypefaceFor(juce::Font(juce::FontOptions(14.0f)));
    static const auto strong =
        juce::Typeface::createSystemTypefaceFor(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    return juce::Font(juce::FontOptions(bold ? strong : regular).withHeight(size));
}

// Static instrument chrome stays cached; CRT texture never runs on the audio thread.
void panel(juce::Graphics &g, juce::Rectangle<float> r, float radius = 12.0f, bool inset = false) {
    juce::ColourGradient finish(inset ? juce::Colour(0xff060b07) : juce::Colour(0xff19251b), r.getX(),
                                r.getY(), inset ? juce::Colour(0xff101a11) : panelFace, r.getX(),
                                r.getBottom(), false);
    g.setGradientFill(finish);
    g.fillRoundedRectangle(r, juce::jmin(radius, 3.0f));
    g.setColour(shadow);
    g.drawRoundedRectangle(r.reduced(0.5f), juce::jmin(radius, 3.0f), 1.0f);
    if (r.getWidth() > 190 && r.getHeight() > 90) {
        g.setColour(accent.withAlpha(.28f));
        g.drawLine(r.getX() + 1, r.getY() + 11, r.getX() + 1, r.getY() + 1);
        g.drawLine(r.getX() + 1, r.getY() + 1, r.getX() + 11, r.getY() + 1);
        g.drawLine(r.getRight() - 11, r.getBottom() - 1, r.getRight() - 1, r.getBottom() - 1);
        g.drawLine(r.getRight() - 1, r.getBottom() - 1, r.getRight() - 1, r.getBottom() - 11);
    }
}

juce::Image makeBackdrop() {
    juce::Image image(juce::Image::RGB, canvasW * 2, canvasH * 2, true);
    juce::Graphics g(image);
    g.fillAll(chassis);
    g.addTransform(juce::AffineTransform::scale(2));
    juce::ColourGradient caseFinish(juce::Colour(0xff202c21), 0, 0, juce::Colour(0xff080d09), 0, 740,
                                    false);
    g.setGradientFill(caseFinish);
    g.fillRoundedRectangle({12, 12, 1096, 716}, 10);
    g.setColour(shadow);
    g.drawRoundedRectangle({12, 12, 1096, 716}, 10, 1);
    g.setColour(juce::Colour(0xff080d09));
    g.fillRoundedRectangle({20, 20, 1080, 700}, 7);
    g.setColour(accent.withAlpha(.035f));
    for (int y = 18; y < 87; y += 3)
        g.drawHorizontalLine(y, 24, 1096);
    g.setColour(accent);
    g.fillRect(30, 22, 3, 51);
    return image;
}

juce::Font measurementFace(float size) {
    static const auto mono = juce::Typeface::createSystemTypefaceFor(
        TeaCRTData::spacemonoregular_ttf, TeaCRTData::spacemonoregular_ttfSize);
    return juce::Font(juce::FontOptions(mono).withHeight(size));
}

void text(juce::Graphics &g, juce::String s, juce::Rectangle<int> r, float size, juce::Colour colour,
          bool bold = false, juce::Justification alignment = juce::Justification::centredLeft) {
    g.setFont(face(size, bold));
    g.setColour(colour);
    g.drawText(s, r, alignment, true);
}

void measurement(juce::Graphics &g, const juce::String &value, juce::Rectangle<int> r, float size,
                 juce::Colour colour, juce::Justification alignment = juce::Justification::centredLeft) {
    g.setFont(measurementFace(size));
    g.setColour(colour);
    g.drawText(value, r, alignment, true);
}

class TeaLook final : public juce::LookAndFeel_V4 {
  public:
    TeaLook() {
        setColour(juce::Slider::textBoxTextColourId, ink);
        setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour(juce::Slider::textBoxOutlineColourId, shadow);
        setColour(juce::ComboBox::backgroundColourId, panelFace);
        setColour(juce::ComboBox::textColourId, ink);
        setColour(juce::ComboBox::outlineColourId, shadow);
        setColour(juce::ComboBox::arrowColourId, accent);
        setColour(juce::PopupMenu::backgroundColourId, panelFace);
        setColour(juce::PopupMenu::textColourId, ink);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, juce::Colour(0xff263d24));
        setColour(juce::PopupMenu::highlightedTextColourId, ink);
        setColour(juce::TextEditor::backgroundColourId, chassis);
        setColour(juce::TextEditor::textColourId, ink);
        setColour(juce::TextEditor::highlightColourId, accent.withAlpha(0.22f));
        setColour(juce::TextEditor::highlightedTextColourId, ink);
        setColour(juce::TextEditor::focusedOutlineColourId, accent);
        setColour(juce::TooltipWindow::backgroundColourId, panelFace);
        setColour(juce::TooltipWindow::textColourId, ink);
        setColour(juce::TooltipWindow::outlineColourId, shadow);
        setColour(juce::ScrollBar::backgroundColourId, chassis);
        setColour(juce::ScrollBar::thumbColourId, shadow.brighter(0.3f));
    }

    juce::Label *createSliderTextBox(juce::Slider &slider) override {
        auto *value = juce::LookAndFeel_V4::createSliderTextBox(slider);
        value->setTooltip({});
        value->setDescription(slider.getDescription());
        value->onEditorShow = [value] {
            if (auto *editor = value->getCurrentTextEditor())
                editor->setTooltip({});
        };
        return value;
    }

    juce::Font getComboBoxFont(juce::ComboBox &) override { return face(13.0f, true); }
    juce::Font getTextButtonFont(juce::TextButton &, int) override { return face(13.0f, true); }
    juce::Font getLabelFont(juce::Label &) override { return face(13.0f); }
    juce::Font getPopupMenuFont() override { return face(14.0f); }

    void drawLabel(juce::Graphics &g, juce::Label &label) override {
        if (dynamic_cast<juce::Slider *>(label.getParentComponent()) == nullptr) {
            juce::LookAndFeel_V4::drawLabel(g, label);
            return;
        }
        const bool eqGain = (bool)label.getParentComponent()->getProperties()["eqGain"];
        const auto r = label.getLocalBounds().toFloat().reduced(0.6f);
        g.setColour(chassis);
        g.fillRoundedRectangle(r, 5);
        g.setColour(shadow);
        g.drawRoundedRectangle(r, 5, 1);
        if (!label.isBeingEdited())
            measurement(g, label.getText(), label.getLocalBounds().reduced(eqGain ? 1 : 4, 0),
                        eqGain ? 9.5f : 12.0f, ink, juce::Justification::centred);
    }

    void drawRotarySlider(juce::Graphics &g, int x, int y, int w, int h, float value, float startAngle,
                          float endAngle, juce::Slider &slider) override {
        const float diameter = (float)juce::jmin(w, h) - 24.0f;
        const auto r = juce::Rectangle<float>((float)x, (float)y, (float)w, (float)h)
                           .withSizeKeepingCentre(diameter, diameter);
        const auto centre = r.getCentre();
        const auto radius = r.getWidth() / 2.0f;
        const auto angle = startAngle + value * (endAngle - startAngle);
        juce::Path track, arc;
        track.addCentredArc(centre.x, centre.y, radius + 5, radius + 5, 0, startAngle, endAngle, true);
        g.setColour(shadow);
        g.strokePath(track, juce::PathStrokeType(2.0f));
        arc.addCentredArc(centre.x, centre.y, radius + 5, radius + 5, 0, startAngle, angle, true);
        g.setColour(accent);
        g.strokePath(arc, juce::PathStrokeType(2.8f, juce::PathStrokeType::curved,
                                               juce::PathStrokeType::rounded));
        // Machined graphite cap: raised rim, knurled edge and a recessed face.
        juce::ColourGradient shadowFinish(juce::Colours::black.withAlpha(.58f), centre.x,
                                          centre.y + radius + 5, juce::Colours::transparentBlack,
                                          centre.x, centre.y - radius, true);
        g.setGradientFill(shadowFinish);
        g.fillEllipse(r.expanded(4).translated(0, 3));
        juce::ColourGradient rim(juce::Colour(0xff80977d), r.getX(), r.getY(), juce::Colour(0xff122015),
                                 r.getRight(), r.getBottom(), false);
        g.setGradientFill(rim);
        g.fillEllipse(r);
        for (int tooth = 0; tooth < 44; ++tooth) {
            const float t = tooth * juce::MathConstants<float>::twoPi / 44;
            const auto v = juce::Point<float>(std::sin(t), -std::cos(t));
            g.setColour(juce::Colours::black.withAlpha(.35f));
            g.drawLine({centre + v * (radius - 1), centre + v * (radius - 3.5f)}, .8f);
        }
        const auto cap = r.reduced(4);
        juce::ColourGradient finish(juce::Colour(0xff354739), cap.getX(), cap.getY(),
                                    juce::Colour(0xff101a12), cap.getRight(), cap.getBottom(), false);
        g.setGradientFill(finish);
        g.fillEllipse(cap);
        g.setColour(juce::Colour(0xff849b7b).withAlpha(.4f));
        g.drawEllipse(cap.reduced(.5f), .8f);
        const auto end = centre + juce::Point<float>(std::sin(angle), -std::cos(angle)) * (radius - 8);
        const auto start =
            centre + juce::Point<float>(std::sin(angle), -std::cos(angle)) * (radius * 0.37f);
        g.setColour(juce::Colours::black.withAlpha(.6f));
        g.drawLine({start.translated(1, 1), end.translated(1, 1)}, 3.5f);
        g.setColour(accent);
        g.drawLine({start, end}, 2.5f);
        if (slider.hasKeyboardFocus(true)) {
            g.setColour(phosphor);
            g.drawEllipse(r.expanded(10), 1.2f);
        }
    }

    void drawLinearSlider(juce::Graphics &g, int x, int y, int w, int h, float position, float minimum,
                          float maximum, juce::Slider::SliderStyle style,
                          juce::Slider &slider) override {
        if (!(bool)slider.getProperties()["eqGain"]) {
            juce::LookAndFeel_V4::drawLinearSlider(g, x, y, w, h, position, minimum, maximum, style,
                                                   slider);
            return;
        }
        const auto colour = slider.findColour(juce::Slider::thumbColourId);
        const float cx = (float)x + (float)w * 0.5f, zero = (float)y + (float)h * 0.5f;
        g.setColour(shadow);
        g.fillRoundedRectangle(cx - 2, (float)y, 4, (float)h, 2);
        g.setColour(colour.withAlpha(0.55f));
        g.fillRoundedRectangle(cx - 2, juce::jmin(position, zero), 4, std::abs(position - zero) + 1, 2);
        g.setColour(muted.withAlpha(0.6f));
        g.drawHorizontalLine(juce::roundToInt(zero), cx - 8, cx + 8);
        const juce::Rectangle<float> thumb(cx - 9, position - 4, 18, 8);
        g.setColour(light);
        g.fillRoundedRectangle(thumb, 2);
        g.setColour(colour);
        g.drawRoundedRectangle(thumb.reduced(0.5f), 2, 1);
        g.drawHorizontalLine(juce::roundToInt(position), cx - 5, cx + 5);
        if (slider.hasKeyboardFocus(true)) {
            g.setColour(phosphor);
            g.drawRoundedRectangle(thumb.expanded(2), 3, 1);
        }
    }

    void drawComboBox(juce::Graphics &g, int width, int height, bool down, int, int, int, int,
                      juce::ComboBox &) override {
        auto r = juce::Rectangle<float>(1, 1, (float)width - 2, (float)height - 2);
        panel(g, r.reduced(0, 1), 9, true);
        if (down) {
            g.setColour(accent.withAlpha(0.08f));
            g.fillRoundedRectangle(r, 9);
        }
        juce::Path arrow;
        arrow.startNewSubPath((float)width - 23, (float)height * 0.46f);
        arrow.lineTo((float)width - 19, (float)height * 0.57f);
        arrow.lineTo((float)width - 15, (float)height * 0.46f);
        g.setColour(muted);
        g.strokePath(arrow, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded));
    }
    void positionComboBoxText(juce::ComboBox &combo, juce::Label &label) override {
        label.setBounds(12, 1, combo.getWidth() - 44, combo.getHeight() - 2);
        label.setFont(face(12.5f, true));
    }
    void drawButtonBackground(juce::Graphics &g, juce::Button &b, const juce::Colour &, bool over,
                              bool down) override {
        const auto r = b.getLocalBounds().toFloat().reduced(1);
        if (!b.isEnabled()) {
            g.beginTransparencyLayer(0.4f);
            over = false;
            down = false;
        }
        const bool active = b.getToggleState();
        const bool tab = (bool)b.getProperties()["moduleTab"];
        g.setColour(active ? juce::Colour(0xff263d24)
                           : (down ? chassis : (over ? juce::Colour(0xff213722) : light)));
        g.fillRoundedRectangle(r, 3.0f);
        g.setColour(active ? accent.withAlpha(0.75f) : shadow);
        g.drawRoundedRectangle(r.reduced(0.5f), 3.0f, 1);
        if (tab && active) {
            g.setColour(accent);
            g.fillRect(r.withHeight(2).withY(r.getBottom() - 2));
        }
        if (b.hasKeyboardFocus(true)) {
            g.setColour(phosphor);
            g.drawRoundedRectangle(r.reduced(0.5f), 7, 1.4f);
        }
        if (!b.isEnabled())
            g.endTransparencyLayer();
    }
    void drawButtonText(juce::Graphics &g, juce::TextButton &b, bool, bool) override {
        const auto colour = b.isEnabled() ? (b.getToggleState() ? accent : ink) : muted.withAlpha(0.5f);
        if (b.getProperties().contains("effectIcon")) {
            tea_icons::draw(g, (int)b.getProperties()["effectIcon"], {8, 10, 16, 16}, colour);
            text(g, b.getButtonText(), b.getLocalBounds().withTrimmedLeft(29).withTrimmedRight(3), 11.5f,
                 colour, true, juce::Justification::centredLeft);
        } else
            text(g, b.getButtonText(), b.getLocalBounds().reduced(8, 0), 12.5f, colour, true,
                 juce::Justification::centred);
    }
    void drawToggleButton(juce::Graphics &g, juce::ToggleButton &b, bool over, bool) override {
        if (!b.isEnabled()) {
            g.beginTransparencyLayer(0.4f);
            over = false;
        }
        auto r = b.getLocalBounds();
        const auto track =
            juce::Rectangle<float>((float)r.getX() + 3, (float)r.getCentreY() - 9, 34, 18);
        g.setColour(b.getToggleState() ? juce::Colour(0xff424d18) : shadow);
        g.fillRoundedRectangle(track, 9);
        const auto knob = juce::Rectangle<float>(track.getX() + (b.getToggleState() ? 19 : 3),
                                                 track.getY() + 3, 12, 12);
        g.setColour(b.getToggleState() ? phosphor : muted);
        g.fillEllipse(knob);
        const auto caption = b.getButtonText() == "Enabled"
                                 ? (b.getToggleState() ? "Active" : "Bypassed")
                                 : b.getButtonText();
        text(g, caption, r.withTrimmedLeft(46), 11.5f, b.getToggleState() ? ink : muted, true);
        if (over || b.hasKeyboardFocus(true)) {
            g.setColour(accent);
            g.drawRoundedRectangle(r.toFloat().reduced(0.5f), 6, 1);
        }
        if (!b.isEnabled())
            g.endTransparencyLayer();
    }
};

// Parameter-ID help is shared by rotary controls, selected-band editors and EQ faders.
juce::String parameterHelp(juce::String id) {
    if (id.startsWith("eq.b"))
        id = "eq.band." + id.fromLastOccurrenceOf(".", false, false);
    if (id.startsWith("sat.b") && id != "sat.bands")
        id = "sat.band." + id.fromLastOccurrenceOf(".", false, false);
    if (id.startsWith("sat.cross"))
        id = "sat.crossover";
    struct Entry {
        const char *id;
        const char *description;
    };
    static constexpr Entry entries[]{
        {"inputGain", "Adjusts level before the entire vocal chain. Raise it to drive the detectors and "
                      "distortion harder; lower it for more headroom."},
        {"outputGain", "Adjusts final level after the processed/dry blend. Lower it to prevent overload "
                       "or match loudness without changing earlier processing."},
        {"mix", "Blends the input with the complete processed chain: 0% dry, 100% processed. Lower "
                "values retain more of the original vocal."},
        {"chainOrder", "Reorders compression, de-essing and saturation. Gate, pitch correction and EQ "
                       "stay before them; Drive, Delay and Reverb follow."},
        {"tune.enabled", "Enables TeaTune pitch correction, transposition and added vibrato. Bypass "
                         "preserves the live pitch display without applying the effect."},
        {"tune.key", "Sets the root for the selected musical scale. Custom note buttons use absolute "
                     "note names; Chromatic allows every semitone."},
        {"tune.scale", "Chooses allowed correction notes. Chromatic allows all notes; Custom uses the "
                       "note buttons. Match the song to avoid unwanted target notes."},
        {"tune.customMask", "Includes or excludes absolute pitch classes from the Custom scale. An "
                            "empty Custom scale leaves note correction neutral."},
        {"tune.midi", "Uses a held incoming MIDI note as the correction target. With no held target, "
                      "correction returns to the selected key and scale."},
        {"tune.speed", "Sets how quickly pitch correction reaches its target. Lower milliseconds give a "
                       "faster, more abrupt lock; higher values allow smoother pitch movement."},
        {"tune.amount", "Scales pitch correction and the transpose offset. 0% leaves both neutral; 100% "
                        "applies the full requested correction. Added vibrato is separate."},
        {"tune.humanize",
         "Reduces correction when input is within 35 cents of its target. Higher values retain more "
         "small pitch variations; larger errors still receive correction."},
        {"tune.transpose", "Offsets the correction target by semitones: positive raises pitch, negative "
                           "lowers it. The audible offset is scaled by Correction amount."},
        {"tune.tracking",
         "Sets pitch-detection tolerance. Higher values accept less periodic input more readily; lower "
         "values demand clearer periodicity and may lose breathy notes."},
        {"tune.vibrato",
         "Adds a regular pitch oscillation to detected voiced audio. Higher cents create deeper "
         "vibrato; 0 adds none. This is separate from natural input vibrato."},
        {"tune.vibratoRate", "Sets the speed of added vibrato in cycles per second. Higher values "
                             "oscillate faster; it has no audible effect when Vibrato depth is zero."},
        {"comp.enabled", "Enables TeaComp dynamic compression. Bypass removes its gain reduction, "
                         "makeup gain and parallel blend from the chain."},
        {"comp.threshold", "Sets the level where compression begins. Lower thresholds compress more of "
                           "the vocal; higher values mainly catch louder peaks."},
        {"comp.ratio", "Sets compression strength above threshold. Higher ratios allow less level "
                       "increase; Limit uses a strong 100:1 ratio."},
        {"comp.attack", "Sets how quickly gain reduction builds. Shorter times catch transients; longer "
                        "times let more of the initial attack through."},
        {"comp.release", "Sets how quickly gain reduction recovers. Shorter times recover between "
                         "words; longer times smooth changes but can hold the vocal down."},
        {"comp.knee", "Softens the transition into compression around threshold. Hard engages abruptly; "
                      "Medium and Soft spread the onset over a wider level range."},
        {"comp.makeup", "Adds gain to the compressed signal before its parallel blend. Raise it to "
                        "restore lost level; compare loudness to avoid mistaking louder for better."},
        {"comp.mix", "Blends uncompressed and compressed audio within TeaComp. 0% is uncompressed; 100% "
                     "includes full compression and makeup gain."},
        {"comp.type", "Chooses the detector source. New measures input level; Old feeds the compressed "
                      "signal back into the detector, changing the compression response."},
        {"comp.thrust",
         "Changes detector frequency emphasis. Medium and Loud progressively reduce low-frequency "
         "dominance and emphasize higher frequencies; they do not directly EQ the audio."},
        {"comp.link", "Links channel gain-reduction decisions. 100% follows the louder detector in all "
                      "channels; lower values allow more independent stereo movement."},
        {"deess.enabled", "Enables TeaDeEss sibilance control. Bypass removes its reduction and "
                          "detector-listen output from the chain."},
        {"deess.frequency", "Sets the sibilance detector cutoff and split-processing crossover. Raise "
                            "it to focus on higher hiss; lower it to include more vocal brightness."},
        {"deess.threshold", "Sets the sibilance level that triggers reduction. Lower values catch more "
                            "sounds and can dull the vocal; higher values target stronger sibilance."},
        {"deess.range", "Caps the maximum de-essing attenuation in dB. Higher values allow stronger "
                        "suppression; lower values limit how much brightness can be removed."},
        {"deess.mode", "Split reduces the high-frequency portion while retaining the low portion. Wide "
                       "reduces the entire vocal when sibilance triggers the detector."},
        {"deess.filter", "Chooses the detector's listening band. High-pass includes frequencies above "
                         "the cutoff; Band-pass further limits the upper detector range."},
        {"deess.listen", "Outputs the sibilance detector signal so you can tune its frequency and "
                         "filter. Turn off to hear the processed vocal again."},
        {"deess.ratio", "Sets reduction strength once sibilance exceeds threshold. Higher values "
                        "suppress more strongly, up to the Max reduction limit."},
        {"deess.attack", "Sets how quickly the detector follows rising sibilance. Shorter times catch "
                         "sharp consonants; longer times let more of their onset pass."},
        {"deess.release", "Sets how quickly the detector falls after sibilance. Longer times smooth "
                          "recovery but can keep following sounds attenuated."},
        {"sat.enabled", "Enables TeaSat multiband saturation and band-level shaping. Bypass returns "
                        "this stage to its unprocessed input."},
        {"sat.bands", "Sets the number of active saturation bands, starting from the lowest band. More "
                      "bands enable more crossovers and separate distortion settings."},
        {"sat.drive", "Adds drive to every active saturation band. Higher values push each nonlinear "
                      "curve harder and increase harmonic coloration."},
        {"sat.mix", "Blends the original signal with the complete multiband saturation result. Lower "
                    "values retain more clean vocal; 0% bypasses the saturation blend."},
        {"sat.crossover",
         "Sets an active boundary between saturation bands. Raising it assigns more low-frequency "
         "content below that boundary; active crossovers are sorted by frequency."},
        {"sat.band.drive", "Adds drive to the selected band on top of Global drive. Higher values "
                           "produce stronger distortion in that frequency range."},
        {"sat.band.mix",
         "Sets how much nonlinear coloration is applied within the selected band. Lower values retain "
         "more unshaped band signal; drive also controls the effective coloration."},
        {"sat.band.level",
         "Adjusts the selected band's level after its shaping, before the bands recombine. Use it to "
         "rebalance the tone without changing that band's drive."},
        {"sat.band.style",
         "Chooses the selected band's nonlinear shaping curve. Tape, Tube, Transformer, Soft Clip, "
         "Fold, Bitcrush and Rectify create different harmonic textures."},
        {"verb.enabled", "Enables TeaVerb reverberation. Bypass fades out the reverb contribution and "
                         "clears its stored tail."},
        {"verb.size", "Changes the reverb network's internal delay lengths. Higher values produce a "
                      "larger space impression; Decay separately controls tail duration."},
        {"verb.decay", "Sets the reverb network's nominal decay time. Higher seconds sustain the tail "
                       "longer; lower values keep phrases clearer."},
        {"verb.predelay", "Delays the reverberant signal before it enters the room network. Higher "
                          "milliseconds separate vocal onset from the reverb; dry audio is unchanged."},
        {"verb.damping", "Sets the high-frequency cutoff in the reverb feedback. Lower frequencies "
                         "darken repeated reflections; higher frequencies keep the tail brighter."},
        {"verb.lowcut", "Removes lows from the signal feeding the reverb. Raise it to reduce rumble and "
                        "muddy tails while retaining the dry vocal's low frequencies."},
        {"verb.width", "Scales the stereo difference in the reverb return. 0% collapses the return to "
                       "mono; values above 100% exaggerate its stereo spread."},
        {"verb.duck", "Reduces reverb return level while input is loud. Higher values leave more room "
                      "for active vocals and reveal the tail as input falls."},
        {"verb.mix", "Blends dry audio and the reverb return. 0% is dry; 100% is the reverberant "
                     "signal. Higher settings place the vocal further into the space."},
        {"delay.enabled", "Enables TeaDelay repeats. Bypass fades out the delay contribution and clears "
                          "the stored repeats."},
        {"delay.time", "Sets spacing between repeats in milliseconds when Host sync is off. Higher "
                       "values create longer gaps; synced delay uses Beat division instead."},
        {"delay.feedback", "Feeds delayed audio back for further repeats. Higher percentages sustain "
                           "more repeats; high values can build a dense tail."},
        {"delay.mix", "Blends dry audio and delayed repeats. 0% is dry; 100% is the delay return, with "
                      "its filtering and ducking."},
        {"delay.mode", "Stereo keeps channel repeats separate. Ping Pong exchanges channels between "
                       "repeats; Tape adds feedback saturation and gentle pitch modulation."},
        {"delay.division", "Sets repeat spacing as a musical note value when Host sync is on. Longer "
                           "note values create wider gaps at the same session tempo."},
        {"delay.lowcut", "Removes low frequencies from the delay return and feedback. Raise it for "
                         "thinner, less muddy repeats; dry audio is unchanged."},
        {"delay.highcut", "Removes high frequencies from the delay return and feedback. Lower it for "
                          "darker repeats that recede behind the dry vocal."},
        {"delay.duck", "Reduces delay-return level while input is loud. Higher values keep repeats "
                       "behind active vocals and let them emerge between phrases."},
        {"delay.sync", "Uses host tempo and Beat division for repeat spacing. Turn off to use Delay "
                       "time in milliseconds; unavailable host tempo falls back to 120 BPM."},
        {"drive.enabled", "Enables TeaDrive distortion, tone filtering and output trim. Bypass removes "
                          "this stage's processed contribution."},
        {"drive.amount", "Raises level into the distortion curve. Higher drive increases saturation or "
                         "clipping; use Output trim to keep comparisons at similar loudness."},
        {"drive.tone", "Sets the low-pass cutoff after distortion. Lower frequencies soften bright "
                       "harmonics; higher frequencies preserve more edge."},
        {"drive.bias", "Offsets the waveform within the distortion curve to create asymmetry. Zero is "
                       "centered; positive and negative offsets alter the harmonic balance."},
        {"drive.output", "Adjusts the distorted signal's level before its parallel blend. Lower it to "
                         "compensate for drive; it does not change distortion intensity."},
        {"drive.mix", "Blends clean audio with the distorted, tone-filtered and trimmed signal. Lower "
                      "percentages retain more of the original vocal."},
        {"drive.style", "Chooses the distortion curve and harmonic character. Drive controls how hard "
                        "that curve is pushed; Tone filters the result afterward."},
        {"eq.enabled", "Enables all seven EQ filters. Bypass leaves their settings and nominal response "
                       "visible while removing their filtering from the audio."},
        {"eq.band.freq", "Sets the selected band's center frequency or cutoff. Higher Hz moves the "
                         "affected range upward; the exact shape depends on Filter type."},
        {"eq.band.gain", "Boosts with positive dB and cuts with negative dB. Applies to Bell, Low Shelf "
                         "and High Shelf; pass, Notch and Off types ignore gain. Range is +/-24 dB."},
        {"eq.band.q", "Sets bandwidth or resonance. Higher Q narrows Bell/Notch shapes and increases "
                      "cutoff/shelf resonance; extreme values can create ringing."},
        {"eq.band.type", "Chooses Bell, Low Shelf, High Shelf, High-pass, Low-pass, Notch or Off. Pass "
                         "and Notch use frequency and Q; gain applies only to Bell and shelves."},
        {"gate.enabled", "Enables TeaGate noise expansion, parallel mix and output trim before pitch "
                         "correction. Bypass retains the latency-aligned unprocessed signal."},
        {"gate.threshold",
         "Sets the manual opening level. Higher thresholds reject more quiet sound but may cut soft "
         "words; Adaptive mode replaces this with noise floor plus margin."},
        {"gate.hysteresis",
         "Sets how far below the opening threshold the detector must fall before closing can begin. "
         "Higher dB reduces chatter and keeps the gate open longer."},
        {"gate.range", "Caps attenuation while the gate is closed. Higher dB makes gaps quieter; lower "
                       "values retain more room tone instead of fully suppressing it."},
        {"gate.ratio", "Sets expansion strength below threshold. 1:1 adds no gating attenuation; higher "
                       "ratios reduce quiet sound more sharply, up to Floor / range."},
        {"gate.knee", "Softens the expansion curve around threshold when the gate is closed. Higher dB "
                      "widens the transition; 0 gives a hard knee."},
        {"gate.attack", "Sets how quickly attenuation is removed when the gate opens. Lower "
                        "milliseconds preserve word onsets; slower opening can soften or lose them."},
        {"gate.hold", "Keeps the gate open after level falls below the hysteresis boundary. Higher "
                      "milliseconds bridge short gaps but allow more noise between words."},
        {"gate.release", "Sets how quickly attenuation builds after the gate closes. Longer times fade "
                         "endings gently; shorter times suppress gaps faster but may sound abrupt."},
        {"gate.lookahead",
         "Lets detection lead the delayed audio by up to 20 ms, helping preserve onsets. Higher values "
         "anticipate more; reported gate latency remains fixed."},
        {"gate.margin", "Adds dB above the learned noise floor to set Adaptive threshold. Higher "
                        "margins reject more noise but require louder vocals to open the gate."},
        {"gate.adaptive", "Sets threshold from the estimated noise floor plus Noise margin instead of "
                          "manual Threshold. The noise estimate updates while the gate is closed."},
        {"gate.learn", "Continuously learns the detector signal as noise, even while the gate is open. "
                       "Enable during noise-only input, then disable before singing."},
        {"gate.highpass", "Removes lows from the detector, not the normal audio path. Raise it so "
                          "rumble and plosives are less likely to open the gate."},
        {"gate.lowpass",
         "Removes highs from the detector, not the normal audio path. Lower it so hiss is less likely "
         "to open the gate; excessive filtering can miss useful vocal detail."},
        {"gate.detector", "Peak follows brief level peaks; RMS averages energy over about 10 ms. Peak "
                          "catches onsets readily; RMS is smoother on sustained sound."},
        {"gate.link", "Links channel detection toward the louder side. 100% makes stereo channels open "
                      "and close together; lower values allow more independent gating."},
        {"gate.keyGain",
         "Adjusts detector level before its filters without changing normal audio level. Higher gain "
         "opens the gate more easily; it also affects learned noise and Listen output."},
        {"gate.external", "Uses the host's external sidechain as the gate detector. If no usable "
                          "sidechain is supplied, the detector falls back to the vocal input."},
        {"gate.listen", "Replaces gated audio with the filtered detector signal for tuning. Gate "
                        "Parallel mix and Output trim still apply; turn off to hear the vocal again."},
        {"gate.mix", "Blends unprocessed and gated audio within TeaGate. 0% retains the original input; "
                     "100% applies full gating or the Listen signal."},
        {"gate.output", "Adjusts TeaGate output after its parallel blend, before the rest of the chain. "
                        "Raise it for more level into later stages; bypass removes this trim."}};
    for (const auto &entry : entries)
        if (id == entry.id)
            return entry.description;
    if (id == "verb.spectralDuck")
        return "Reduces reverb only in the low, middle or high range where the live vocal is present. "
               "Raise it for clarity without pushing the entire tail down.";
    if (id == "verb.tailEq")
        return "Enables an independent high-pass, low-pass and bell equalizer on the wet reverb return. "
               "The dry vocal remains unchanged.";
    if (id == "verb.tailLowcut")
        return "Removes low frequencies from the reverb tail when Tail EQ is enabled. Raise it to "
               "reduce muddy room energy without thinning the dry vocal.";
    if (id == "verb.tailHighcut")
        return "Removes high frequencies from the reverb tail when Tail EQ is enabled. Lower it for a "
               "darker, softer space; the dry vocal remains unchanged.";
    if (id == "verb.tailBellFreq")
        return "Sets the center of the wet-tail bell EQ. Sweep it to find ringing or masking, then "
               "adjust Tail bell gain and Q. Enable Tail EQ to hear it.";
    if (id == "verb.tailBellGain")
        return "Boosts or cuts the selected frequency in the wet reverb return. Use a small cut to make "
               "room for the vocal. Enable Tail EQ to hear it.";
    if (id == "verb.tailBellQ")
        return "Controls the width of the wet-tail bell EQ. Higher Q narrows the correction; lower Q "
               "shapes a broader range. Enable Tail EQ to hear it.";
    if (id.startsWith("verb.width"))
        return "Controls stereo width in this range of the reverb return. 0% is mono, 100% retains the "
               "stereo image and 200% widens it. Crossovers are 250 Hz and 2.5 kHz.";
    if (id == "delay.throwEnabled")
        return "Feeds new vocal into the delay only where the drawn envelope is above zero. Echoes "
               "already in the delay keep ringing. The envelope follows host position while playing.";
    if (id == "delay.throwLength")
        return "Sets how many four-beat bars the sixteen-step throw envelope covers. Host play position "
               "sets its phase; standalone uses the fallback tempo.";
    return {};
}

void setSliderHelp(juce::Slider &slider, const juce::String &help) {
    slider.setTooltip({});
    slider.setDescription(help);
    // JUCE copies this when it creates the value Label; also update an existing one after state changes.
    for (auto *child : slider.getChildren())
        if (auto *value = dynamic_cast<juce::Label *>(child)) {
            value->setTooltip({});
            value->setDescription(help);
            if (auto *editor = value->getCurrentTextEditor()) {
                editor->setTooltip({});
                editor->setDescription(help);
            }
        }
}

class TipButton final : public juce::Button {
  public:
    TipButton() : Button("Control tip") { setWantsKeyboardFocus(true); }
    void setTip(const juce::String &value) {
        tip = value;
        setDescription(value);
    }
    void paintButton(juce::Graphics &g, bool over, bool down) override {
        const auto r = getLocalBounds().toFloat().reduced(1);
        g.setColour(over || down ? accent : muted);
        g.drawEllipse(r, 1);
        const float cx = r.getCentreX();
        g.fillEllipse(cx - 1, r.getY() + 3, 2, 2);
        g.fillRect(cx - 1, r.getY() + 7, 2.f, 5.f);
        if (hasKeyboardFocus(true)) {
            g.setColour(accent);
            g.drawRect(getLocalBounds(), 1);
        }
    }
    void clicked() override {
        if (tip.isEmpty())
            return;
        bubble = std::make_unique<juce::BubbleMessageComponent>();
        bubble->setColour(juce::BubbleComponent::backgroundColourId, panelFace);
        bubble->setColour(juce::BubbleComponent::outlineColourId, accent);
        getTopLevelComponent()->addAndMakeVisible(*bubble);
        juce::AttributedString message;
        message.append(tip, face(13), ink);
        bubble->showAt(this, message, 12000, true, false);
    }

  private:
    juce::String tip;
    std::unique_ptr<juce::BubbleMessageComponent> bubble;
};

struct Control final : juce::Component, juce::SettableTooltipClient {
    enum Kind { dial, choice, toggle };
    Control(juce::AudioProcessorValueTreeState &state, juce::String id, juce::String caption,
            Kind type = dial, juce::String suffix = {}, juce::String tip = {})
        : label(std::move(caption)), kind(type) {
        setName(label);
        const auto mappedHelp = parameterHelp(id);
        const auto help = mappedHelp.isNotEmpty() ? mappedHelp : tip;
        jassert(help.isNotEmpty());
        setDescription(help);
        info.setTip(help);
        info.setName("About " + label);
        addAndMakeVisible(info);
        if (kind == dial) {
            addAndMakeVisible(slider);
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            // Explicit colours also cover labels created before the control inherits this editor's look.
            slider.setColour(juce::Slider::textBoxTextColourId, ink);
            slider.setColour(juce::Slider::textBoxBackgroundColourId, chassis);
            slider.setColour(juce::Slider::textBoxOutlineColourId, shadow);
            slider.setColour(juce::Slider::textBoxHighlightColourId, accent.withAlpha(0.3f));
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 110, 23);
            slider.setTextValueSuffix(suffix);
            slider.setNumDecimalPlacesToDisplay(1);
            slider.setPopupMenuEnabled(true);
            slider.setWantsKeyboardFocus(true);
            slider.setName(label);
            setSliderHelp(slider,
                          help + " Drag to adjust; double-click to reset; Shift for fine adjustment.");
            if (auto *parameter = state.getParameter(id))
                slider.setDoubleClickReturnValue(
                    true, parameter->convertFrom0to1(parameter->getDefaultValue()));
            sliderAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                state, id, slider);
        } else if (kind == choice) {
            addAndMakeVisible(combo);
            combo.setName(label);
            combo.setDescription(help);
            combo.setWantsKeyboardFocus(true);
            if (auto *parameter = dynamic_cast<juce::AudioParameterChoice *>(state.getParameter(id)))
                combo.addItemList(parameter->choices, 1);
            comboAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                state, id, combo);
        } else {
            addAndMakeVisible(button);
            button.setButtonText(label);
            button.setName(label);
            button.setDescription(help);
            button.setWantsKeyboardFocus(true);
            buttonAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
                state, id, button);
        }
    }
    void paint(juce::Graphics &g) override {
        if (kind != toggle)
            text(g, label, {0, 0, getWidth() - 22, 24}, 12, muted, true, juce::Justification::centred);
    }
    void resized() override {
        info.setBounds(getWidth() - 19, 5, 14, 14);
        if (kind == dial)
            slider.setBounds(getLocalBounds().withTrimmedTop(25));
        else if (kind == choice)
            combo.setBounds(12, juce::jmax(30, (getHeight() - 33) / 2), getWidth() - 24, 35);
        else {
            if (getHeight() >= 76) {
                button.setBounds(
                    getLocalBounds().reduced(7, 0).withSizeKeepingCentre(getWidth() - 14, 36));
            } else {
                const auto switchArea = getLocalBounds().withTrimmedLeft(7).withTrimmedRight(29);
                button.setBounds(switchArea.withSizeKeepingCentre(switchArea.getWidth(), 36));
                info.setBounds(getWidth() - 19, getHeight() / 2 - 7, 14, 14);
            }
        }
    }
    juce::String label;
    Kind kind;
    juce::Slider slider;
    juce::ComboBox combo;
    juce::ToggleButton button;
    TipButton info;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sliderAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> comboAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> buttonAttachment;
};

juce::String noteName(float midi) {
    if (!std::isfinite(midi) || midi < 0)
        return "--";
    static const char *names[]{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const auto n = juce::jlimit(0, 127, (int)std::round(midi));
    return juce::String(names[n % 12]) + juce::String(n / 12 - 1);
}

class PitchInstrument final : public juce::Component {
  public:
    void update(float detected, float corrected, float strength) {
        const auto clean = [](float value) {
            return std::isfinite(value) && value >= 0.0f && value <= 127.0f ? value : -1.0f;
        };
        detected = clean(detected);
        corrected = clean(corrected);
        strength = std::isfinite(strength) ? juce::jlimit(0.0f, 1.0f, strength) : 0.0f;
        // One-cent resolution is more precise than the rendered scale; don't repaint on subpixel noise.
        detected = detected < 0 ? -1.0f : std::round(detected * 100.0f) / 100.0f;
        if (detected == pitch && corrected == target && std::abs(strength - confidence) < 0.02f)
            return;
        pitch = detected;
        target = corrected;
        confidence = strength;
        setDescription(pitch < 0 ? "No voiced input"
                                 : "Detected " + noteName(pitch) + ", target " + noteName(target));
        if (isVisible())
            repaint();
    }
    void resized() override {
        shell = juce::Image(juce::Image::RGB, getWidth() * 2, getHeight() * 2, true);
        juce::Graphics g(shell);
        g.addTransform(juce::AffineTransform::scale(2.0f));
        g.fillAll(chassis);
        panel(g, getLocalBounds().toFloat().reduced(2), 12, true);
        // The static raster texture belongs only to the pitch measurement monitor.
        for (int y = 12; y < 237; y += 4) {
            g.setColour(phosphor.withAlpha(0.025f));
            g.drawHorizontalLine(y, 12, (float)getWidth() - 12);
        }
        text(g, "Live pitch", {19, 15, 180, 22}, 13, ink, true);
        const int left = 27, right = getWidth() - 27;
        for (int tick = -5; tick <= 5; ++tick) {
            const int x = left + (right - left) * (tick + 5) / 10;
            g.setColour(tick == 0 ? phosphor.withAlpha(0.7f) : shadow);
            g.drawVerticalLine(x, 196, tick == 0 ? 212.0f : 204.0f);
        }
        measurement(g, "-100", {left - 5, 215, 54, 16}, 10, muted);
        measurement(g, "0 ct", {getWidth() / 2 - 27, 215, 54, 16}, 10, muted,
                    juce::Justification::centred);
        measurement(g, "+100", {right - 49, 215, 54, 16}, 10, muted, juce::Justification::centredRight);
        g.setColour(shadow);
        g.drawHorizontalLine(243, 19, (float)getWidth() - 19);
        text(g, "TRACKING", {19, 250, 110, 16}, 9, muted, true);
    }
    void paint(juce::Graphics &g) override {
        g.drawImage(shell, getLocalBounds().toFloat());
        const bool voiced = pitch >= 0;
        const float cents = voiced ? (pitch - (target >= 0 ? target : std::round(pitch))) * 100.0f : 0;
        measurement(g, voiced ? noteName(pitch) : "--", {20, 47, getWidth() - 40, 81}, 72,
                    voiced ? phosphor : muted, juce::Justification::centred);
        measurement(
            g, voiced ? (cents > 0.5f ? "+" : "") + juce::String(cents, 0) + " ct" : "AWAITING VOICE",
            {20, 132, getWidth() - 40, 24}, voiced ? 20.0f : 12.0f, voiced ? phosphor : muted,
            juce::Justification::centred);
        text(g, target >= 0 && voiced ? "Target  " + noteName(target) : "Sing or play a vocal",
             {20, 166, getWidth() - 40, 19}, 11, muted, false, juce::Justification::centred);
        if (voiced) {
            const float x =
                27 + ((float)getWidth() - 54) * (juce::jlimit(-100.0f, 100.0f, cents) + 100) / 200;
            g.setColour(phosphor);
            g.fillRoundedRectangle(x - 2, 192, 4, 19, 2);
        }
        for (int i = 0; i < 10; ++i) {
            g.setColour(voiced && confidence >= ((float)i + 0.5f) / 10.0f ? phosphor : shadow);
            g.fillRoundedRectangle((float)getWidth() - 116 + (float)i * 9, 255, 6, 5, 1);
        }
        paintKeyboard(g, {17, 280, getWidth() - 34, 39});
    }

  private:
    static bool black(int n) {
        const int pc = n % 12;
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }
    void paintKeyboard(juce::Graphics &g, juce::Rectangle<int> bounds) {
        const int reference = pitch >= 0 ? juce::roundToInt(juce::jmax(pitch, target))
                                         : (target >= 0 ? juce::roundToInt(target) : 60);
        const int base = juce::jlimit(0, 9, reference / 12 - 1) * 12;
        const float whiteWidth = (float)bounds.getWidth() / 14.0f;
        const int detected = pitch >= 0 ? juce::roundToInt(pitch) : -1;
        const int aimed = target >= 0 && pitch >= 0 ? juce::roundToInt(target) : -1;
        panel(g, bounds.toFloat().expanded(3), 5, true);
        int whiteIndex = 0;
        for (int pass = 0; pass < 2; ++pass) {
            whiteIndex = 0;
            for (int n = base; n < base + 24; ++n) {
                const bool isBlack = black(n);
                if ((pass == 1) == isBlack) {
                    auto key = juce::Rectangle<float>(
                        (float)bounds.getX() +
                            ((float)whiteIndex - (isBlack ? 0.30f : 0.0f)) * whiteWidth,
                        (float)bounds.getY(), whiteWidth * (isBlack ? 0.60f : 0.96f),
                        (float)bounds.getHeight() * (isBlack ? 0.61f : 1.0f));
                    const auto top =
                        n == detected ? phosphor : (isBlack ? chassis : juce::Colour(0xff626b73));
                    g.setColour(top);
                    g.fillRoundedRectangle(key, 2);
                    if (n > 127) {
                        g.setColour(shadow.withAlpha(0.7f));
                        g.fillRoundedRectangle(key, 2);
                    }
                    g.setColour(ink.withAlpha(0.16f));
                    g.drawRoundedRectangle(key, 2, 0.6f);
                    if (n == aimed) {
                        g.setColour(n == detected ? chassis : accent);
                        g.fillEllipse(key.getCentreX() - 2.5f, key.getBottom() - 9, 5, 5);
                    }
                    if (!isBlack && n % 12 == 0)
                        text(g, noteName((float)n), key.toNearestInt().withTrimmedTop(23), 8,
                             n == detected ? chassis : ink, false, juce::Justification::centred);
                }
                if (!isBlack)
                    ++whiteIndex;
            }
        }
    }
    juce::Image shell;
    float pitch = -1, target = -1, confidence = 0;
};

class EQInstrument final : public juce::Component,
                           public juce::SettableTooltipClient,
                           private juce::Timer {
  public:
    explicit EQInstrument(TeaVoxProcessor &owner) : processor(owner) {
        setName("Equalizer response and live spectrum");
        setDescription("Seven equalizer bands. Drag a node to adjust frequency and gain; scroll for Q. "
                       "Number keys select bands; arrows adjust the selected band. The full gain range "
                       "is minus 24 to plus 24 dB.");
        setTooltip(graphHelp);
        setWantsKeyboardFocus(true);
        addAndMakeVisible(helpIcon);
        helpIcon.setName("Equalizer help");
        helpIcon.setText("?", juce::dontSendNotification);
        helpIcon.setTooltip(graphHelp);
        helpIcon.setDescription(graphHelp);
        helpIcon.setJustificationType(juce::Justification::centred);
        helpIcon.setFont(measurementFace(9));
        helpIcon.setColour(juce::Label::textColourId, muted);
        for (int band = 0; band < 7; ++band) {
            const auto prefix = "eq.b" + juce::String(band + 1) + ".";
            const std::array<juce::String, 4> names{"freq", "gain", "q", "type"};
            for (int field = 0; field < 4; ++field) {
                raw[(size_t)band][(size_t)field] =
                    processor.parameters.getRawParameterValue(prefix + names[(size_t)field]);
                parameter[(size_t)band][(size_t)field] =
                    processor.parameters.getParameter(prefix + names[(size_t)field]);
            }
        }
        enabled = processor.parameters.getRawParameterValue("eq.enabled");
        inputDb.fill(-90.0f);
        outputDb.fill(-90.0f);
        lastValues.fill(std::numeric_limits<float>::quiet_NaN());
        responsePath.preallocateSpace(pointCount * 3 + 16);
        for (auto &path : bandPaths)
            path.preallocateSpace(pointCount * 3 + 16);
        inputPath.preallocateSpace(pointCount * 5 + 16);
        outputPath.preallocateSpace(pointCount * 5 + 16);
        inputTrace.preallocateSpace(pointCount * 5 + 16);
        outputTrace.preallocateSpace(pointCount * 5 + 16);
        selectedFill.preallocateSpace(pointCount * 3 + 16);
        std::array<float, fftSize> unity;
        unity.fill(1.0f);
        window.multiplyWithWindowingTable(unity.data(), fftSize);
        float sum = 0;
        for (float value : unity)
            sum += value;
        amplitudeScale = 2.0f / juce::jmax(1.0f, sum);
    }
    ~EQInstrument() override {
        stopTimer();
        endDrag();
    }
    void setActive(bool active) {
        if (active) {
            timerCallback();
            startTimerHz(20);
        } else {
            stopTimer();
            endDrag();
        }
    }
    void setSelectedBand(int band) {
        band = juce::jlimit(0, 6, band);
        if (selected == band)
            return;
        endDrag();
        selected = band;
        repaint();
        if (onBandSelected)
            onBandSelected(selected);
    }
    std::function<void(int)> onBandSelected;
    void resized() override {
        helpIcon.setBounds(getWidth() - 92, 1, 15, 14);
        grid = juce::Image(juce::Image::RGB, getWidth() * 2, getHeight() * 2, true);
        juce::Graphics g(grid);
        g.addTransform(juce::AffineTransform::scale(2.0f));
        auto all = getLocalBounds().toFloat();
        g.setColour(chassis);
        g.fillRoundedRectangle(all, 4);
        g.setColour(shadow);
        g.drawRoundedRectangle(all.reduced(0.5f), 4, 1.0f);
        const auto r = plotBounds();
        for (float frequency :
             {20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f, 20000.0f}) {
            const float x = frequencyX(frequency);
            g.setColour(muted.withAlpha(0.09f));
            g.drawVerticalLine(juce::roundToInt(x), r.getY(), r.getBottom());
            const auto caption = frequency >= 1000 ? juce::String(frequency / 1000.0f, 0) + "k"
                                                   : juce::String((int)frequency);
            measurement(g, caption,
                        {juce::roundToInt(x) - 18, juce::roundToInt(r.getBottom()) + 5, 36, 15}, 9,
                        muted, juce::Justification::centred);
        }
        for (int gain = -24; gain <= 24; gain += 6) {
            const float y = gainY((float)gain);
            g.setColour(muted.withAlpha(gain == 0 ? 0.32f : 0.09f));
            g.drawHorizontalLine(juce::roundToInt(y), r.getX(), r.getRight());
            measurement(g, (gain > 0 ? "+" : "") + juce::String(gain),
                        {1, juce::roundToInt(y) - 7, 25, 14}, 8, muted, juce::Justification::centred);
        }
        for (int db : {0, -30, -60, -90})
            measurement(g, juce::String(db),
                        {getWidth() - 26, juce::roundToInt(spectrumY((float)db)) - 7, 25, 14}, 8, muted,
                        juce::Justification::centred);
        const auto key = muted;
        text(g, "EQ dB", {34, 2, 65, 13}, 8, key, true);
        text(g, "INPUT", {118, 2, 47, 13}, 8, muted, true);
        text(g, "OUTPUT", {177, 2, 58, 13}, 8, phosphor, true);
        text(g, "dBFS", {getWidth() - 66, 2, 40, 13}, 8, key, true, juce::Justification::centredRight);
        g.setColour(muted.withAlpha(0.7f));
        g.drawEllipse(static_cast<float>(getWidth() - 90), 2.0f, 12.0f, 12.0f, 0.8f);
        lastValues.fill(std::numeric_limits<float>::quiet_NaN());
        readResponse();
        buildSpectrumPaths();
    }
    void paint(juce::Graphics &g) override {
        g.drawImage(grid, getLocalBounds().toFloat());
        const auto r = plotBounds();
        {
            juce::Graphics::ScopedSaveState clipped(g);
            g.reduceClipRegion(r.toNearestInt());
            g.setColour(muted.withAlpha(0.09f * spectrumAlpha));
            g.fillPath(inputPath);
            g.setColour(phosphor.withAlpha(0.16f * spectrumAlpha));
            g.fillPath(outputPath);
            g.setColour(muted.withAlpha(0.36f * spectrumAlpha));
            g.strokePath(inputTrace, juce::PathStrokeType(1.0f, juce::PathStrokeType::curved,
                                                          juce::PathStrokeType::rounded));
            g.setColour(phosphor.withAlpha(0.64f * spectrumAlpha));
            g.strokePath(outputTrace, juce::PathStrokeType(1.25f, juce::PathStrokeType::curved,
                                                           juce::PathStrokeType::rounded));
            if (settings.band[(size_t)selected].type != 6 && isEnabled) {
                if (selectedFillBand != selected) {
                    selectedFill.clear();
                    selectedFill.addPath(bandPaths[(size_t)selected]);
                    selectedFill.lineTo(responseEndX, gainY(0));
                    selectedFill.lineTo(r.getX(), gainY(0));
                    selectedFill.closeSubPath();
                    selectedFillBand = selected;
                }
                g.setColour(eqBandColours[(size_t)selected].withAlpha(0.10f));
                g.fillPath(selectedFill);
            }
            for (int band = 0; band < 7; ++band) {
                if (settings.band[(size_t)band].type == 6)
                    continue;
                g.setColour(eqBandColours[(size_t)band].withAlpha(
                    isEnabled ? (band == selected ? 0.9f : 0.32f) : 0.18f));
                g.strokePath(bandPaths[(size_t)band],
                             juce::PathStrokeType(band == selected ? 1.5f : 1.0f,
                                                  juce::PathStrokeType::curved,
                                                  juce::PathStrokeType::rounded));
            }
            g.setColour(ink.withAlpha(isEnabled ? 0.98f : 0.35f));
            g.strokePath(responsePath, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved,
                                                            juce::PathStrokeType::rounded));
            if (sampleRate * 0.5 < 20000.0) {
                const float x = frequencyX((float)sampleRate * 0.5f);
                g.setColour(juce::Colours::black.withAlpha(0.25f));
                g.fillRect(r.withTrimmedLeft(x - r.getX()));
            }
        }
        for (int band = 0; band < 7; ++band) {
            const auto point = nodePoint(band);
            auto colour = eqBandColours[(size_t)band];
            if ((int)settings.band[(size_t)band].type == 6 || !isEnabled)
                colour = colour.withAlpha(0.42f);
            if (band == selected) {
                g.setColour(colour.withAlpha(0.20f));
                g.fillEllipse(point.x - 14, point.y - 14, 28, 28);
                g.setColour(ink);
                g.drawEllipse(point.x - 11, point.y - 11, 22, 22, 1.2f);
            }
            g.setColour(chassis);
            g.fillEllipse(point.x - 9, point.y - 9, 18, 18);
            g.setColour(colour);
            g.drawEllipse(point.x - 9, point.y - 9, 18, 18, band == hovered ? 2.5f : 1.7f);
            if (band == selected || band == hovered) {
                g.setColour(colour);
                g.fillEllipse(point.x - 8, point.y - 8, 16, 16);
            }
            text(g, nodeLabels[(size_t)band],
                 {juce::roundToInt(point.x) - 9, juce::roundToInt(point.y) - 9, 18, 18}, 10,
                 band == selected || band == hovered ? chassis : colour, true,
                 juce::Justification::centred);
        }
        if (dragging || hovered >= 0 || hasKeyboardFocus(true)) {
            const int band = hovered >= 0 && !dragging ? hovered : selected;
            const auto point = nodePoint(band);
            auto badge = juce::Rectangle<float>(
                juce::jlimit(r.getX(), juce::jmax(r.getX(), r.getRight() - 174.0f), point.x - 87.0f),
                point.y - 35.0f, 174, 22);
            if (badge.getY() < r.getY() + 2)
                badge.setY(point.y + 15);
            g.setColour(panelFace);
            g.fillRoundedRectangle(badge, 3);
            g.setColour(eqBandColours[(size_t)band].withAlpha(0.7f));
            g.drawRoundedRectangle(badge.reduced(0.5f), 3, 1);
            measurement(g, bandReadout(band), badge.toNearestInt().reduced(6, 0), 9, ink,
                        juce::Justification::centred);
        }
        if (hasKeyboardFocus(true)) {
            g.setColour(accent);
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1), 4, 1.0f);
        }
    }
    void focusGained(FocusChangeType) override { repaint(); }
    void focusLost(FocusChangeType) override {
        endDrag();
        repaint();
    }
    void mouseMove(const juce::MouseEvent &event) override {
        const auto band = bandAt(event.position);
        setMouseCursor(band >= 0 ? juce::MouseCursor::DraggingHandCursor
                                 : juce::MouseCursor::NormalCursor);
        setTooltip(band >= 0
                       ? "Band " + juce::String(band + 1) + ": " + bandReadout(band) + ". " + graphHelp
                       : graphHelp);
        if (hovered != band) {
            hovered = band;
            repaint();
        }
    }
    void mouseExit(const juce::MouseEvent &) override {
        if (hovered >= 0) {
            hovered = -1;
            setTooltip(graphHelp);
            repaint();
        }
    }
    void mouseDown(const juce::MouseEvent &event) override {
        const int band = bandAt(event.position);
        if (band < 0)
            return;
        grabKeyboardFocus();
        setSelectedBand(band);
        endDrag();
        dragging = true;
        dragOrigin = event.position;
        originNode = nodePoint(selected);
        for (int field : {0, 1})
            if (auto *p = parameter[(size_t)selected][(size_t)field])
                p->beginChangeGesture();
    }
    void mouseDrag(const juce::MouseEvent &event) override {
        if (!dragging)
            return;
        const auto position = event.mods.isShiftDown()
                                  ? originNode + (event.position - dragOrigin) * 0.15f
                                  : event.position;
        write(selected, 0, xFrequency(position.x));
        write(selected, 1, yGain(position.y));
        readResponse();
        repaint();
    }
    void mouseUp(const juce::MouseEvent &) override { endDrag(); }
    void mouseWheelMove(const juce::MouseEvent &event, const juce::MouseWheelDetails &wheel) override {
        const int band = bandAt(event.position);
        if (band >= 0)
            setSelectedBand(band);
        if (!plotBounds().contains(event.position) || wheel.deltaY == 0)
            return;
        auto *p = parameter[(size_t)selected][2];
        if (p == nullptr)
            return;
        const float q = raw[(size_t)selected][2]->load(std::memory_order_relaxed);
        p->beginChangeGesture();
        write(
            selected, 2,
            juce::jlimit(0.1f, 18.0f,
                         q * std::pow(2.0f, wheel.deltaY * (event.mods.isShiftDown() ? 0.35f : 2.0f))));
        p->endChangeGesture();
        readResponse();
        repaint();
    }
    bool keyPressed(const juce::KeyPress &key) override {
        const auto c = key.getTextCharacter();
        if (c >= '1' && c <= '7') {
            setSelectedBand((int)c - (int)'1');
            return true;
        }
        int field = -1;
        float value = 0;
        const int code = key.getKeyCode();
        const float direction =
            code == juce::KeyPress::leftKey || code == juce::KeyPress::downKey ? -1.0f : 1.0f;
        const bool fine = key.getModifiers().isShiftDown();
        if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey) {
            field = 0;
            value = settings.band[(size_t)selected].frequencyHz *
                    std::pow(2.0f, direction / (fine ? 120.0f : 12.0f));
        }
        if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey) {
            field = 1;
            value = settings.band[(size_t)selected].gainDb + direction * (fine ? 0.1f : 0.5f);
        }
        if (field < 0)
            return false;
        auto *p = parameter[(size_t)selected][(size_t)field];
        if (p == nullptr)
            return false;
        endDrag();
        p->beginChangeGesture();
        write(selected, field, value);
        p->endChangeGesture();
        readResponse();
        repaint();
        return true;
    }

  private:
    static constexpr int fftSize = 2048, pointCount = 512;
    juce::Rectangle<float> plotBounds() const {
        return {28, 17, (float)getWidth() - 56, (float)getHeight() - 41};
    }
    float frequencyX(float f) const {
        const auto r = plotBounds();
        return r.getX() +
               r.getWidth() * std::log(juce::jlimit(20.0f, 20000.0f, f) / 20.0f) / std::log(1000.0f);
    }
    float xFrequency(float x) const {
        const auto r = plotBounds();
        return 20.0f * std::pow(1000.0f, juce::jlimit(0.0f, 1.0f, (x - r.getX()) / r.getWidth()));
    }
    float gainY(float gain) const {
        const auto r = plotBounds();
        return r.getCentreY() - juce::jlimit(-24.0f, 24.0f, gain) / 48.0f * r.getHeight();
    }
    float yGain(float y) const {
        const auto r = plotBounds();
        return juce::jlimit(-24.0f, 24.0f, (r.getCentreY() - y) * 48.0f / r.getHeight());
    }
    juce::String bandReadout(int band) const {
        const auto &b = settings.band[(size_t)band];
        const auto hz = b.frequencyHz >= 1000 ? juce::String(b.frequencyHz / 1000.0f, 2) + "kHz"
                                              : juce::String(b.frequencyHz, 0) + "Hz";
        return hz + "  " + (b.gainDb >= 0 ? "+" : "") + juce::String(b.gainDb, 1) + "dB  Q" +
               juce::String(b.q, 2);
    }
    float spectrumY(float db) const {
        const auto r = plotBounds();
        return r.getY() + (0.0f - juce::jlimit(-90.0f, 0.0f, db)) / 90.0f * r.getHeight();
    }
    juce::Point<float> nodePoint(int band) const {
        const auto &b = settings.band[(size_t)band];
        return {frequencyX(b.frequencyHz), gainY(b.gainDb)};
    }
    int bandAt(juce::Point<float> position) const {
        int nearest = -1;
        float distance = 20.0f;
        for (int band = 0; band < 7; ++band) {
            const auto d = position.getDistanceFrom(nodePoint(band));
            if (d < distance) {
                distance = d;
                nearest = band;
            }
        }
        return nearest;
    }
    void endDrag() {
        if (!dragging)
            return;
        for (int field : {0, 1})
            if (auto *p = parameter[(size_t)selected][(size_t)field])
                p->endChangeGesture();
        dragging = false;
    }
    void write(int band, int field, float value) {
        if (auto *p = parameter[(size_t)band][(size_t)field])
            p->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, p->convertTo0to1(value)));
    }
    bool readResponse() {
        bool changed = false;
        for (int band = 0; band < 7; ++band) {
            std::array<float, 4> values;
            for (int field = 0; field < 4; ++field) {
                values[(size_t)field] =
                    raw[(size_t)band][(size_t)field]->load(std::memory_order_relaxed);
                if (lastValues[(size_t)band * 4 + (size_t)field] != values[(size_t)field])
                    changed = true;
                lastValues[(size_t)band * 4 + (size_t)field] = values[(size_t)field];
            }
            auto &b = settings.band[(size_t)band];
            b.frequencyHz = values[0];
            b.gainDb = values[1];
            b.q = values[2];
            b.type = (int)values[3];
        }
        const bool nextEnabled = enabled->load(std::memory_order_relaxed) > 0.5f;
        if (nextEnabled != isEnabled) {
            isEnabled = nextEnabled;
            changed = true;
        }
        const double rate = processor.getSampleRate() > 100.0 ? processor.getSampleRate() : 48000.0;
        if (rate != sampleRate) {
            sampleRate = rate;
            changed = true;
        }
        if (!changed)
            return false;
        settings.enabled = true; // Show the nominal filter curve while a bypassed module is dimmed.
        responsePath.clear();
        for (auto &path : bandPaths)
            path.clear();
        bool started = false;
        selectedFillBand = -1;
        responseEndX = plotBounds().getX();
        std::array<tea::EqParameters, 7> individual;
        for (int band = 0; band < 7; ++band) {
            individual[(size_t)band] = settings;
            for (int other = 0; other < 7; ++other)
                if (other != band)
                    individual[(size_t)band].band[(size_t)other].type = 6;
        }
        for (int i = 0; i < pointCount; ++i) {
            const double frequency = 20.0 * std::pow(1000.0, (double)i / (pointCount - 1));
            if (frequency >= sampleRate * 0.5)
                break;
            const float magnitude = tea::TeaEQ::magnitudeAt(settings, sampleRate, frequency);
            const float gain = std::isfinite(magnitude)
                                   ? juce::Decibels::gainToDecibels(juce::jmax(1.0e-8f, magnitude))
                                   : 0;
            const auto point =
                juce::Point<float>(frequencyX((float)frequency),
                                   plotBounds().getCentreY() - gain / 48.0f * plotBounds().getHeight());
            responseEndX = point.x;
            for (int band = 0; band < 7; ++band) {
                const float m = tea::TeaEQ::magnitudeAt(individual[(size_t)band], sampleRate, frequency);
                const float db =
                    std::isfinite(m) ? juce::Decibels::gainToDecibels(juce::jmax(1.0e-8f, m)) : 0;
                const auto bp = juce::Point<float>(point.x, plotBounds().getCentreY() -
                                                                db / 48.0f * plotBounds().getHeight());
                if (!started)
                    bandPaths[(size_t)band].startNewSubPath(bp);
                else
                    bandPaths[(size_t)band].lineTo(bp);
            }
            if (!started) {
                responsePath.startNewSubPath(point);
                started = true;
            } else
                responsePath.lineTo(point);
        }
        return true;
    }
    void buildSpectrumPaths() {
        const auto r = plotBounds();
        // A five-point weighted envelope removes FFT bucket steps. Quadratic
        // midpoints keep the trace inside its samples without cubic overshoot.
        const auto build = [&](const std::array<float, pointCount> &bins, juce::Path &fill,
                               juce::Path &trace) {
            trace.clear();
            fill.clear();
            std::array<juce::Point<float>, pointCount> points;
            for (int i = 0; i < pointCount; ++i) {
                float db = 0;
                for (int offset = -2; offset <= 2; ++offset)
                    db += bins[(size_t)juce::jlimit(0, pointCount - 1, i + offset)] *
                          (3.0f - static_cast<float>(std::abs(offset)));
                points[(size_t)i] = {r.getX() + r.getWidth() * static_cast<float>(i) / (pointCount - 1),
                                     spectrumY(db / 9.0f)};
            }
            trace.startNewSubPath(points.front());
            for (int i = 1; i < pointCount; ++i)
                trace.quadraticTo(points[(size_t)i - 1],
                                  (points[(size_t)i - 1] + points[(size_t)i]) * 0.5f);
            trace.lineTo(points.back());
            fill.addPath(trace);
            fill.lineTo(r.getRight(), r.getBottom());
            fill.lineTo(r.getX(), r.getBottom());
            fill.closeSubPath();
        };
        build(inputDb, inputPath, inputTrace);
        build(outputDb, outputPath, outputTrace);
    }

    void timerCallback() override {
        bool changed = readResponse();
        const bool ready = processor.readEQFrame(inputFrame, outputFrame);
        bool active = false;
        if (ready) {
            std::fill(fftInput.begin(), fftInput.end(), 0.0f);
            std::fill(fftOutput.begin(), fftOutput.end(), 0.0f);
            for (int i = 0; i < fftSize; ++i) {
                const float in = std::isfinite(inputFrame[(size_t)i]) ? inputFrame[(size_t)i] : 0.0f;
                const float out = std::isfinite(outputFrame[(size_t)i]) ? outputFrame[(size_t)i] : 0.0f;
                fftInput[(size_t)i] = in;
                fftOutput[(size_t)i] = out;
                active = active || std::abs(in) > 1.0e-5f || std::abs(out) > 1.0e-5f;
            }
            if (active) {
                window.multiplyWithWindowingTable(fftInput.data(), fftSize);
                window.multiplyWithWindowingTable(fftOutput.data(), fftSize);
                fft.performFrequencyOnlyForwardTransform(fftInput.data());
                fft.performFrequencyOnlyForwardTransform(fftOutput.data());
            }
            lastFrameMs = juce::Time::getMillisecondCounterHiRes();
        }
        const bool stale = juce::Time::getMillisecondCounterHiRes() - lastFrameMs > 180.0;
        if (ready || stale) {
            const float nextAlpha = active ? 1.0f : juce::jmax(0.20f, spectrumAlpha * 0.84f);
            bool spectraChanged = std::abs(nextAlpha - spectrumAlpha) > 0.005f;
            spectrumAlpha = nextAlpha;
            for (int i = 0; i < pointCount; ++i) {
                float in = -90, out = -90;
                if (ready && active) {
                    const double lo =
                        20.0 * std::pow(1000.0, (double)juce::jmax(0, i - 1) / (pointCount - 1));
                    const double hi = 20.0 * std::pow(1000.0, (double)juce::jmin(pointCount - 1, i + 1) /
                                                                  (pointCount - 1));
                    const int first = juce::jmax(1, (int)std::floor(lo * fftSize / sampleRate));
                    const int last = juce::jmin(fftSize / 2, (int)std::ceil(hi * fftSize / sampleRate));
                    float inPeak = 0, outPeak = 0;
                    for (int bin = first; bin <= last; ++bin) {
                        inPeak = juce::jmax(inPeak, fftInput[(size_t)bin]);
                        outPeak = juce::jmax(outPeak, fftOutput[(size_t)bin]);
                    }
                    in = juce::jlimit(-90.0f, 0.0f,
                                      juce::Decibels::gainToDecibels(inPeak * amplitudeScale, -90.0f));
                    out = juce::jlimit(-90.0f, 0.0f,
                                       juce::Decibels::gainToDecibels(outPeak * amplitudeScale, -90.0f));
                }
                const auto smooth = [](float current, float wanted) {
                    const float next = current + (wanted - current) * (wanted > current ? 0.55f : 0.18f);
                    return std::abs(next - wanted) < 0.05f ? wanted : next;
                };
                const float nextInput = smooth(inputDb[(size_t)i], in),
                            nextOutput = smooth(outputDb[(size_t)i], out);
                spectraChanged = spectraChanged || std::abs(nextInput - inputDb[(size_t)i]) > 0.03f ||
                                 std::abs(nextOutput - outputDb[(size_t)i]) > 0.03f;
                inputDb[(size_t)i] = nextInput;
                outputDb[(size_t)i] = nextOutput;
            }
            if (spectraChanged) {
                buildSpectrumPaths();
                changed = true;
            }
        }
        if (changed)
            repaint();
    }
    TeaVoxProcessor &processor;
    juce::dsp::FFT fft{11};
    juce::dsp::WindowingFunction<float> window{fftSize, juce::dsp::WindowingFunction<float>::hann,
                                               false};
    std::array<float, fftSize> inputFrame{}, outputFrame{};
    std::array<float, fftSize * 2> fftInput{}, fftOutput{};
    std::array<float, pointCount> inputDb{}, outputDb{};
    std::array<float, 28> lastValues{};
    std::array<std::array<std::atomic<float> *, 4>, 7> raw{};
    std::array<std::array<juce::RangedAudioParameter *, 4>, 7> parameter{};
    std::atomic<float> *enabled = nullptr;
    tea::EqParameters settings;
    juce::Path responsePath, inputPath, outputPath, inputTrace, outputTrace, selectedFill;
    juce::Label helpIcon;
    std::array<juce::Path, 7> bandPaths;
    juce::Image grid;
    const std::array<juce::String, 7> nodeLabels{"1", "2", "3", "4", "5", "6", "7"};
    juce::Point<float> dragOrigin, originNode;
    double sampleRate = 48000.0, lastFrameMs = 0;
    const juce::String graphHelp{
        "Drag a numbered band to adjust frequency and gain. Scroll for bandwidth (Q). Shift makes fine "
        "adjustments. Number keys select bands; arrows adjust them. Gain spans -24 to +24 dB."};
    float amplitudeScale = 1.0f, spectrumAlpha = 0.20f, responseEndX = 0;
    int selected = 0, hovered = -1, selectedFillBand = -1;
    bool dragging = false, isEnabled = true;
};

// The seven permanent faders share the same parameters as the selected-band editor and graph.
class EQGainBank final : public juce::Component {
  public:
    explicit EQGainBank(juce::AudioProcessorValueTreeState &state) {
        setName("Equalizer band gain faders");
        lastTypes.fill(-1);
        for (int band = 0; band < 7; ++band) {
            auto &slider = faders[(size_t)band];
            const auto prefix = "eq.b" + juce::String(band + 1) + ".";
            types[(size_t)band] = state.getRawParameterValue(prefix + "type");
            slider.setName("EQ band " + juce::String(band + 1) + " gain");
            slider.getProperties().set("eqGain", true);
            slider.setSliderStyle(juce::Slider::LinearVertical);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 34, 20);
            slider.setColour(juce::Slider::thumbColourId, eqBandColours[(size_t)band]);
            slider.setColour(juce::Slider::textBoxTextColourId, ink);
            slider.setColour(juce::Slider::textBoxBackgroundColourId, chassis);
            slider.setColour(juce::Slider::textBoxOutlineColourId, shadow);
            slider.setWantsKeyboardFocus(true);
            slider.setPopupMenuEnabled(true);
            slider.setDoubleClickReturnValue(true, 0);
            addAndMakeVisible(slider);
            attachments[(size_t)band] =
                std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                    state, prefix + "gain", slider);
            slider.setNumDecimalPlacesToDisplay(1);
            slider.textFromValueFunction = [](double value) { return juce::String(value, 1); };
            slider.updateText();
        }
        tick();
    }
    void tick() {
        for (int band = 0; band < 7; ++band) {
            const int type = (int)types[(size_t)band]->load(std::memory_order_relaxed);
            if (type == lastTypes[(size_t)band])
                continue;
            lastTypes[(size_t)band] = type;
            auto &slider = faders[(size_t)band];
            const bool available = type < 3;
            slider.setEnabled(available);
            slider.setAlpha(available ? 1.0f : 0.32f);
            setSliderHelp(slider,
                          "Band " + juce::String(band + 1) + ". " + parameterHelp("eq.b1.gain") +
                              (available ? " Double-click to reset; Shift for fine adjustment."
                                         : " This fader is unavailable for the current filter type."));
        }
    }
    void resized() override {
        chrome = juce::Image(juce::Image::RGB, getWidth() * 2, getHeight() * 2, true);
        juce::Graphics g(chrome);
        g.addTransform(juce::AffineTransform::scale(2));
        g.fillAll(chassis);
        panel(g, getLocalBounds().toFloat(), 11);
        text(g, "Band gain", {11, 6, 110, 17}, 11, ink, true);
        measurement(g, "+24 / -24 dB", {117, 6, getWidth() - 128, 17}, 9, muted,
                    juce::Justification::centredRight);
        const float width = (float)(getWidth() - 14) / 7.0f;
        for (int band = 0; band < 7; ++band) {
            const float x = 7 + width * (float)band;
            const float centre = x + width * 0.5f;
            g.setColour(eqBandColours[(size_t)band]);
            g.fillEllipse(centre - 8, 29, 16, 16);
            text(g, juce::String(band + 1), {(int)centre - 8, 28, 16, 18}, 10, chassis, true,
                 juce::Justification::centred);
            faders[(size_t)band].setBounds(juce::roundToInt(x), 48, juce::roundToInt(width),
                                           getHeight() - 58);
        }
    }
    void paint(juce::Graphics &g) override { g.drawImage(chrome, getLocalBounds().toFloat()); }

  private:
    std::array<juce::Slider, 7> faders;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 7> attachments;
    std::array<std::atomic<float> *, 7> types{};
    std::array<int, 7> lastTypes{};
    juce::Image chrome;
};

#include "StageGraphs.h"
#include "ExtendedPages.h"
#include "SpatialPages.h"
#include "RoutingStrip.h"

} // namespace

struct TeaVoxEditor::Interface final : juce::Component, private juce::Timer {
    explicit Interface(TeaVoxProcessor &p) : processor(p) {
        setLookAndFeel(&look);
        preset.setName("Factory preset");
        preset.setTooltip(
            "Choose an original vocal-chain starting point. Set key and scale for your song.");
        for (int i = 0; i < processor.getNumPrograms(); ++i)
            preset.addItem(processor.getProgramName(i), i + 1);
        observedProgram = processor.getCurrentProgram();
        preset.setSelectedId(observedProgram + 1, juce::dontSendNotification);
        preset.onChange = [this] {
            // A newer host program wins over an older queued UI selection.
            const int current = processor.getCurrentProgram();
            if (current != observedProgram) {
                observedProgram = current;
                preset.setSelectedId(current + 1, juce::dontSendNotification);
                return;
            }
            const int selected = preset.getSelectedId() - 1;
            if (selected >= 0 && selected != observedProgram) {
                processor.setCurrentProgram(selected);
                observedProgram = processor.getCurrentProgram();
            }
        };
        addAndMakeVisible(preset);
        routing = std::make_unique<RoutingStrip>(processor.parameters);
        addAndMakeVisible(*routing);
        routing->onChange = [this] {
            if (page == 0) {
                resized();
                rebuildSurface();
                repaint();
            }
        };
        setupButton(recommended, "Recommended", [this] { routing->recommended(); });
        recommended.setTooltip("Restore Gate > Tune > EQ > Comp > DeEss > Sat > Drive > Delay > Verb. "
                               "This is a starting point: move any stage to suit the vocal.");
        pageTip.setTip(
            "A useful vocal order is Gate, Tune, EQ, Comp, DeEss, Sat, Drive, Delay, Reverb. Clean the "
            "source first, control its dynamics, then add character and space. De-essing before "
            "compression can help sharp consonants; after compression can catch newly exposed "
            "sibilance. Move any stage to explore. There is no single best order for every voice.");
        addAndMakeVisible(pageTip);
        setupButton(load, "Load", [this] { choosePreset(false); });
        setupButton(save, "Save", [this] { choosePreset(true); });
        setupButton(settingsButton, "Source", [] {
            juce::URL("https://github.com/chaiistasty/teavox-dsp").launchInDefaultBrowser();
        });
        setupButton(talk, "Talk to Tealy", [this] { selectTab(10); });
        talk.setTooltip("Describe a vocal sound or talk to Tealy. Review a chain before applying it; "
                        "Undo restores the previous settings.");
        setupButton(reload, "Reload", [this] {
            if (preset.getSelectedId() > 0)
                processor.setCurrentProgram(preset.getSelectedId() - 1);
        });
        reload.setTooltip("Restore the currently named factory preset, replacing manual edits. "
                          "Selecting a different preset applies it immediately.");
        setupButton(advanced, "Advanced", [this] {
            advancedPages[(size_t)page] = !advancedPages[(size_t)page];
            updateDisclosure();
            resized();
            rebuildSurface();
            repaint();
        });
        advanced.setComponentID("advanced.controls");
        advanced.setTooltip(
            "Show or hide expert controls. Hidden controls keep their values and continue processing.");
        const auto &names = pageNames;
        for (int i = 0; i < pageCount; ++i) {
            setupButton(tabs[(size_t)i], names[(size_t)i], [this, i] { selectTab(i); });
            tabs[(size_t)i].setTooltip("Show " + names[(size_t)i] + " controls");
            tabs[(size_t)i].getProperties().set("moduleTab", true);
            tabs[(size_t)i].getProperties().set("effectIcon", i);
        }
        const std::array<juce::String, moduleCount> ids{"tune.enabled",  "comp.enabled", "deess.enabled",
                                                        "sat.enabled",   "verb.enabled", "delay.enabled",
                                                        "drive.enabled", "eq.enabled",   "gate.enabled"};
        for (int i = 0; i < moduleCount; ++i) {
            enables[(size_t)i] = std::make_unique<Control>(processor.parameters, ids[(size_t)i],
                                                           "Enabled", Control::toggle, juce::String(),
                                                           "Enable " + names[(size_t)i + 1]);
            addAndMakeVisible(*enables[(size_t)i]);
            setupButton(open[(size_t)i], "Open controls", [this, i] { selectTab(i + 1); });
        }
        add(0, "inputGain", "Input", Control::dial, " dB");
        add(0, "outputGain", "Output", Control::dial, " dB");
        add(0, "mix", "Parallel mix", Control::dial, " %");
        const std::array<juce::String, 12> noteLabels{"C",  "C#", "D",  "D#", "E",  "F",
                                                      "F#", "G",  "G#", "A",  "A#", "B"};
        for (int i = 0; i < 12; ++i) {
            auto &b = customNotes[(size_t)i];
            setupButton(b, noteLabels[(size_t)i], [this, i] {
                const auto mask =
                    (int)processor.parameters.getRawParameterValue("tune.customMask")->load();
                if (customMaskAttachment)
                    customMaskAttachment->setValueAsCompleteGesture((float)(mask ^ (1 << i)));
            });
            b.setClickingTogglesState(true);
            b.setTooltip("Include " + noteLabels[(size_t)i] +
                         " in the Custom scale (absolute pitch class)");
            b.setName("Custom scale " + noteLabels[(size_t)i]);
        }
        if (auto *parameter = processor.parameters.getParameter("tune.customMask")) {
            customMaskAttachment = std::make_unique<juce::ParameterAttachment>(
                *parameter,
                [this](float value) {
                    for (int i = 0; i < 12; ++i)
                        customNotes[(size_t)i].setToggleState(((int)value & (1 << i)) != 0,
                                                              juce::dontSendNotification);
                },
                nullptr);
            customMaskAttachment->sendInitialUpdate();
        }
        bandSelector.setName("Saturation band to edit");
        bandSelector.setTooltip("Choose a band to edit its drive, blend, level and distortion style. "
                                "Band count determines which bands process audio.");
        for (int i = 1; i <= 6; ++i)
            bandSelector.addItem("Band " + juce::String(i), i);
        bandSelector.setSelectedId(1, juce::dontSendNotification);
        bandSelector.onChange = [this] { bindBand(); };
        addChildComponent(bandSelector);
        eqBandSelector.setName("Equalizer band to edit");
        eqBandSelector.setTooltip(
            "Select one of seven equalizer bands. You can also click a node in the response graph.");
        eqBandSelector.setWantsKeyboardFocus(true);
        for (int i = 1; i <= 7; ++i)
            eqBandSelector.addItem("Band " + juce::String(i), i);
        eqBandSelector.setSelectedId(1, juce::dontSendNotification);
        eqBandSelector.onChange = [this] { bindEQBand(); };
        addChildComponent(eqBandSelector);
        addChildComponent(instrument);
        instrument.setName("Live pitch instrument");
        setSize(canvasW, canvasH);
        selectTab(0);
        processor.editorVisible.store(true, std::memory_order_relaxed);
        timerCallback();
        startTimerHz(20);
    }

    ~Interface() override {
        stopTimer();
        processor.editorVisible.store(false, std::memory_order_relaxed);
        processor.eqAnalyzerVisible.store(false, std::memory_order_relaxed);
        if (eqInstrument)
            eqInstrument->setActive(false);
        chooser.reset();
        setLookAndFeel(nullptr);
    }

    void setupButton(juce::TextButton &button, const juce::String &caption,
                     std::function<void()> action) {
        button.setButtonText(caption);
        button.setName(caption);
        button.setComponentID(caption);
        button.setWantsKeyboardFocus(true);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void ensurePage(int next) {
        if ((next == 2 || next == 3 || next == 4 || next == 7) && !stageGraphs[(size_t)next]) {
            const char *kind = next == 2 ? "comp" : next == 3 ? "deess" : next == 4 ? "sat" : "drive";
            stageGraphs[(size_t)next] = std::make_unique<StageGraph>(processor, kind);
            addChildComponent(*stageGraphs[(size_t)next]);
        }
        if (next == 10) {
            if (!tealyPage) {
                tealyPage = std::make_unique<TealyPage>(processor);
                tealyPage->onContinueOffline = [this] { selectTab(0); };
                tealyPage->onOpenRequested = [this] { selectTab(10); };
                addChildComponent(*tealyPage);
            }
            return;
        }
        if (next == 5 || next == 6) {
            auto &target = next == 5 ? verbPage : delayPage;
            if (!target) {
                target = std::make_unique<SpatialPage>(processor, next == 6);
                addChildComponent(*target);
            }
            return;
        }
        if (next == 9) {
            if (!gatePage) {
                gatePage = std::make_unique<ExtendedGatePage>(processor);
                addChildComponent(*gatePage);
            }
            return;
        }
        if (next == 0 || !controls[(size_t)next].empty() || (next == 8 && eqInstrument))
            return;
        if (next == 1) {
            add(1, "tune.key", "Key", Control::choice);
            add(1, "tune.scale", "Scale", Control::choice);
            add(1, "tune.speed", "Retune speed", Control::dial, " ms");
            add(1, "tune.amount", "Correction", Control::dial, " %");
            add(1, "tune.humanize", "Humanize", Control::dial, " %");
            add(1, "tune.transpose", "Transpose", Control::dial, " st");
            controls[1].back()->slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 23);
            add(1, "tune.tracking", "Tracking", Control::dial, " %");
            add(1, "tune.vibrato", "Vibrato depth", Control::dial, " ct");
            add(1, "tune.vibratoRate", "Vibrato rate", Control::dial, " Hz");
            add(1, "tune.midi", "MIDI target", Control::toggle, {},
                "Use held MIDI notes as pitch-correction targets");
        }
        if (next == 2) {
            add(2, "comp.threshold", "Threshold", Control::dial, " dB");
            add(2, "comp.ratio", "Ratio", Control::choice);
            add(2, "comp.attack", "Attack", Control::choice);
            add(2, "comp.release", "Release", Control::dial, " ms");
            add(2, "comp.knee", "Knee", Control::choice);
            add(2, "comp.makeup", "Makeup", Control::dial, " dB");
            add(2, "comp.mix", "Parallel mix", Control::dial, " %");
            add(2, "comp.type", "Detector", Control::choice);
            add(2, "comp.thrust", "Thrust", Control::choice);
            add(2, "comp.link", "Stereo link", Control::dial, " %");
        }
        if (next == 3) {
            add(3, "deess.frequency", "Frequency", Control::dial, " Hz");
            add(3, "deess.threshold", "Threshold", Control::dial, " dB");
            add(3, "deess.range", "Max reduction", Control::dial, " dB");
            add(3, "deess.mode", "Processing", Control::choice);
            add(3, "deess.filter", "Detector filter", Control::choice);
            add(3, "deess.listen", "Listen", Control::toggle, {},
                "Monitor the sibilance detector signal");
            add(3, "deess.ratio", "Ratio", Control::dial, ":1");
            add(3, "deess.attack", "Attack", Control::dial, " ms");
            add(3, "deess.release", "Release", Control::dial, " ms");
        }
        if (next == 4) {
            add(4, "sat.bands", "Band count", Control::choice);
            add(4, "sat.drive", "Global drive", Control::dial, " dB");
            add(4, "sat.mix", "Parallel mix", Control::dial, " %");
            for (int i = 1; i <= 5; ++i)
                add(4, "sat.cross" + juce::String(i), "Split " + juce::String(i), Control::dial, " Hz");
            bindBand();
        }
        if (next == 7) {
            add(7, "drive.amount", "Drive", Control::dial, " dB");
            add(7, "drive.tone", "Tone", Control::dial, " Hz");
            add(7, "drive.bias", "Asymmetry", Control::dial);
            add(7, "drive.output", "Output trim", Control::dial, " dB");
            add(7, "drive.mix", "Parallel mix", Control::dial, " %");
            add(7, "drive.style", "Character", Control::choice);
        }
        if (next == 8) {
            eqInstrument = std::make_unique<EQInstrument>(processor);
            eqInstrument->onBandSelected = [this](int band) {
                eqBandSelector.setSelectedId(band + 1, juce::sendNotificationSync);
            };
            addChildComponent(*eqInstrument);
            eqGainBank = std::make_unique<EQGainBank>(processor.parameters);
            addChildComponent(*eqGainBank);
            bindEQBand();
        }
    }

    void bindEQBand() {
        eqBandControls.clear();
        const int band = eqBandSelector.getSelectedId();
        const auto base = "eq.b" + juce::String(band) + ".";
        const std::array<juce::String, 4> ids{"freq", "gain", "q", "type"};
        const std::array<juce::String, 4> labels{"Frequency", "Gain", "Q / resonance", "Filter type"};
        const std::array<juce::String, 4> units{" Hz", " dB", "", ""};
        for (int i = 0; i < 4; ++i) {
            auto control =
                std::make_unique<Control>(processor.parameters, base + ids[(size_t)i], labels[(size_t)i],
                                          i == 3 ? Control::choice : Control::dial, units[(size_t)i]);
            if (i == 2)
                control->slider.setNumDecimalPlacesToDisplay(2);
            if (i == 0)
                control->slider.setNumDecimalPlacesToDisplay(0);
            addChildComponent(*control);
            control->setVisible(page == 8);
            eqBandControls.push_back(std::move(control));
        }
        if (eqInstrument)
            eqInstrument->setSelectedBand(band - 1);
        resized();
    }

    void add(int page, const juce::String &id, const juce::String &label, Control::Kind kind,
             const juce::String &suffix = {}, const juce::String &tip = {}) {
        auto c = std::make_unique<Control>(processor.parameters, id, label, kind, suffix, tip);
        addChildComponent(*c);
        controls[(size_t)page].push_back(std::move(c));
    }

    void bindBand() {
        if (stageGraphs[4])
            stageGraphs[4]->setBand(juce::jmax(0, bandSelector.getSelectedId() - 1));
        bandControls.clear();
        const auto base = "sat.b" + juce::String(bandSelector.getSelectedId()) + ".";
        const std::array<juce::String, 4> ids{"drive", "mix", "level", "style"};
        const std::array<juce::String, 4> labels{"Band drive", "Band mix", "Band level", "Colour"};
        const std::array<juce::String, 4> units{" dB", " %", " dB", ""};
        for (int i = 0; i < 4; ++i) {
            auto c =
                std::make_unique<Control>(processor.parameters, base + ids[(size_t)i], labels[(size_t)i],
                                          i == 3 ? Control::choice : Control::dial, units[(size_t)i]);
            addChildComponent(*c);
            c->setVisible(page == 4);
            bandControls.push_back(std::move(c));
        }
        resized();
    }

    bool hasDisclosure() const { return page > 0 && page != 8 && page != 10; }
    bool essential(int p, size_t i) const {
        switch (p) {
        case 1:
            return i <= 5;
        case 2:
            return i < 4 || i == 5 || i == 6;
        case 3:
            return i < 4;
        case 4:
            return i < 3;
        case 5:
            return i < 4;
        case 6:
            return i < 5 || i == 8;
        case 7:
            return i == 0 || i == 1 || i == 3 || i == 4 || i == 5;
        default:
            return true;
        }
    }
    void updateDisclosure() {
        const bool expanded = advancedPages[(size_t)page];
        advanced.setVisible(hasDisclosure());
        advanced.setToggleState(expanded, juce::dontSendNotification);
        for (size_t i = 0; i < controls[(size_t)page].size(); ++i)
            controls[(size_t)page][i]->setVisible(page == 0 || expanded || essential(page, i));
        bandSelector.setVisible(page == 4 && expanded);
        for (auto &c : bandControls)
            c->setVisible(page == 4 && expanded);
        if (page == 9 && gatePage)
            gatePage->setAdvanced(expanded);
        if (page == 5 && verbPage)
            verbPage->setAdvanced(expanded);
        if (page == 6 && delayPage)
            delayPage->setAdvanced(expanded);
    }

    void selectTab(int next) {
        page = juce::jlimit(0, pageCount - 1, next);
        ensurePage(page);
        for (int i = 0; i < pageCount; ++i) {
            tabs[(size_t)i].setToggleState(i == page, juce::dontSendNotification);
            for (auto &c : controls[(size_t)i])
                c->setVisible((i == 0 && page != 10) || i == page);
        }
        for (int i = 0; i < moduleCount; ++i) {
            enables[(size_t)i]->setVisible(page == 0 || page == i + 1);
            open[(size_t)i].setVisible(page == 0);
        }
        routing->setVisible(page == 0);
        talk.setVisible(page == 0);
        recommended.setVisible(page == 0);
        for (auto &button : customNotes)
            button.setVisible(page == 1);
        instrument.setVisible(page == 1);
        bandSelector.setVisible(page == 4);
        for (auto &c : bandControls)
            c->setVisible(page == 4);
        eqBandSelector.setVisible(page == 8);
        for (auto &c : eqBandControls)
            c->setVisible(page == 8);
        if (eqInstrument)
            eqInstrument->setVisible(page == 8);
        if (eqGainBank)
            eqGainBank->setVisible(page == 8);
        if (gatePage)
            gatePage->setVisible(page == 9);
        if (verbPage)
            verbPage->setVisible(page == 5);
        if (delayPage)
            delayPage->setVisible(page == 6);
        if (tealyPage)
            tealyPage->setVisible(page == 10);
        for (int i = 0; i < pageCount; ++i)
            if (stageGraphs[(size_t)i])
                stageGraphs[(size_t)i]->setVisible(page == i);
        updateDisclosure();
        processor.eqAnalyzerVisible.store(page == 8, std::memory_order_relaxed);
        resized();
        if (eqInstrument)
            eqInstrument->setActive(page == 8);
        timerCallback(); // Apply band/sync constraints before the first frame of a newly built page.
        rebuildSurface();
        repaint();
    }

    void resized() override {
        preset.setBounds(410, 36, 270, 35);
        reload.setBounds(687, 36, 64, 35);
        advanced.setBounds(788, 160, 126, 34);
        talk.setBounds(932, 160, 144, 34);
        load.setBounds(758, 36, 76, 35);
        save.setBounds(841, 36, 76, 35);
        settingsButton.setBounds(925, 36, 155, 35);
        for (int i = 0; i < pageCount; ++i)
            tabs[(size_t)i].setBounds(32 + i * 96, 108, 95, 36);
        routing->setBounds(32, 540, 1060, 36);
        recommended.setBounds(788, 160, 126, 34);
        pageTip.setBounds(348, 169, 17, 17);
        for (int i = 0; i < 12; ++i)
            customNotes[(size_t)i].setBounds(197 + i * 72, 546, 65, 29);
        for (int i = 0; i < moduleCount; ++i) {
            const auto order = overviewOrder();
            int slot = 0;
            for (int at = 0; at < moduleCount; ++at)
                if (order[static_cast<size_t>(at)] == i + 1)
                    slot = at;
            const int x = 32 + (slot / 3) * 356, y = 224 + (slot % 3) * 98;
            enables[(size_t)i]->setBounds(page == 0 ? x + 183 : 932, page == 0 ? y + 42 : 153,
                                          page == 0 ? 147 : 144, page == 0 ? 36 : 61);
            open[(size_t)i].setBounds(x + 14, y + 45, 150, 30);
        }
        for (int i = 0; i < 3; ++i)
            controls[0][(size_t)i]->setBounds(650 + i * 140, 588, 124, 112);
        if (page == 1) {
            auto &c = controls[1];
            c[0]->setBounds(46, 208, 148, 75);
            c[1]->setBounds(205, 208, 170, 75);
            c[2]->setBounds(49, 297, 153, 141);
            c[3]->setBounds(217, 297, 153, 141);
            c[4]->setBounds(746, 218, 150, 128);
            c[6]->setBounds(915, 218, 150, 128);
            c[7]->setBounds(746, 359, 150, 128);
            c[8]->setBounds(915, 359, 150, 128);
            c[5]->setBounds(48, 438, 153, 97);
            c[9]->setBounds(211, 447, 168, 87);
            instrument.setBounds(395, 202, 330, 334);
        } else if (page == 4) {
            for (size_t i = 0; i < controls[4].size(); ++i)
                controls[4][i]->setBounds(49 + (int)i * 128, 230, 119, 131);
            bandSelector.setBounds(61, 420, 152, 35);
            for (size_t i = 0; i < bandControls.size(); ++i)
                bandControls[i]->setBounds(271 + (int)i * 198, 390, 174, 139);
        } else if (page == 8) {
            if (eqInstrument)
                eqInstrument->setBounds(27, 203, 790, 235);
            if (eqGainBank)
                eqGainBank->setBounds(833, 203, 260, 235);
            eqBandSelector.setBounds(52, 482, 151, 35);
            for (size_t i = 0; i < eqBandControls.size(); ++i)
                eqBandControls[i]->setBounds(233 + (int)i * 210, 448, 195, 115);
        } else if (page == 5 || page == 6) {
            if (auto *spatial = (page == 5 ? verbPage : delayPage).get())
                spatial->setBounds(30, 203, 1060, 374);
        } else if (page == 9) {
            if (gatePage)
                gatePage->setBounds(30, 203, 1060, 374);
        } else if (page == 10) {
            if (tealyPage)
                tealyPage->setBounds(30, 203, 1060, 490);
        } else if (page > 0) {
            auto &list = controls[(size_t)page];
            const int columns = page == 5 ? 4 : (page == 7 ? 3 : 5);
            const int width = page == 5 ? 253 : (page == 7 ? 339 : 207);
            for (size_t i = 0; i < list.size(); ++i)
                list[i]->setBounds(50 + (int)(i % (size_t)columns) * width,
                                   236 + (int)(i / (size_t)columns) * 152, width - 21, 137);
        }
        if (hasDisclosure() && !advancedPages[(size_t)page]) {
            if (page == 1) {
                controls[1][4]->setBounds(764, 274, 142, 156);
                controls[1][5]->setBounds(923, 274, 142, 156);
            } else if (page >= 2 && page <= 7 && page != 5 && page != 6) {
                int count = 0;
                for (size_t i = 0; i < controls[(size_t)page].size(); ++i)
                    if (essential(page, i))
                        ++count;
                const int width = 1016 / juce::jmax(1, count), left = 52;
                int slot = 0;
                for (size_t i = 0; i < controls[(size_t)page].size(); ++i)
                    if (essential(page, i))
                        controls[(size_t)page][i]->setBounds(left + slot++ * width, 280, width - 16,
                                                             174);
            }
        }
        if (page == 2 || page == 3 || page == 4 || page == 7) {
            const bool expanded = advancedPages[(size_t)page];
            auto &list = controls[(size_t)page];
            if (stageGraphs[(size_t)page])
                stageGraphs[(size_t)page]->setBounds(44, 220, 292, page == 4 && expanded ? 286 : 335);
            std::vector<Control *> shown;
            for (auto &c : list)
                if (c->isVisible())
                    shown.push_back(c.get());
            if (page == 4 && expanded) {
                for (auto &c : bandControls)
                    shown.push_back(c.get());
                bandSelector.setBounds(58, 519, 264, 35);
            }
            const int count = (int)shown.size();
            const int columns = expanded ? (page == 4 ? 4 : page == 7 ? 3 : 5) : (count <= 4 ? 2 : 3);
            const int rows = (count + columns - 1) / columns;
            const int cellWidth = 728 / columns, cellHeight = 330 / juce::jmax(2, rows);
            for (int i = 0; i < count; ++i)
                shown[(size_t)i]->setBounds(352 + (i % columns) * cellWidth,
                                            225 + (i / columns) * cellHeight, cellWidth - 9,
                                            cellHeight - 9);
        }
    }

    void rebuildSurface() {
        // The Overview's labels and chassis do not contain parameter or preset values.
        // Share its immutable Retina surface across editor lifetimes and plugin instances.
        surface = makeBackdrop();
        juce::Graphics g(surface);
        g.addTransform(juce::AffineTransform::scale(2.0f));
        measurement(g, "TeaVOX Open", {46, 22, 350, 39}, 29, accent);
        text(g, "Methane Co.  /  Open source edition", {46, 65, 365, 19}, 11, muted);
        text(g, "Factory preset", {413, 15, 230, 17}, 11, muted);
        g.setColour(shadow);
        g.drawHorizontalLine(94, 32, 1088);
        tea_icons::draw(g, page, {33, 165, 24, 24}, accent);
        text(g, page == 0 ? "Your vocal, connected." : pageNames[(size_t)page], {69, 161, 300, 31}, 25,
             ink, true);
        static const std::array<juce::String, pageCount> descriptors{
            "Nine stages / One vocal",
            "Pitch & expression",
            "Weight & movement",
            "Sibilance & clarity",
            "Harmonics & texture",
            "Space & depth",
            "Rhythm & repeats",
            "Colour & character",
            "Seven-band parametric equalizer",
            "Dynamics & noise control",
            "Describe a sound. Shape your chain."};
        text(g, descriptors[(size_t)page], {380, 169, 390, 18}, 12, muted, false,
             juce::Justification::centredLeft);
        if (page == 0)
            paintOverview(g);
        else
            paintModule(g);
        if (page != 10) {
            panel(g, {30, 590, 1060, 112}, 18, true);
            text(g, "Signal & output", {52, 602, 450, 19}, 12, ink, true);
            g.setColour(shadow.withAlpha(0.6f));
            g.drawVerticalLine(628, 608, 685);
        }
    }

    void paint(juce::Graphics &g) override {
        g.drawImage(surface, getLocalBounds().toFloat());
        if (page != 10)
            paintRack(g);
        text(g, status.isEmpty() ? "TeaVOX Open  /  2.0" : status, {32, 716, 1058, 15}, 9.5f, muted);
    }

    std::array<int, moduleCount> overviewOrder() const {
        static constexpr std::array<int, 9> pages{9, 1, 8, 2, 3, 4, 7, 6, 5};
        std::array<int, moduleCount> result{};
        const auto stages = routing->current();
        for (size_t i = 0; i < stages.size(); ++i)
            result[i] = pages[static_cast<size_t>(stages[i])];
        return result;
    }
    void paintOverview(juce::Graphics &g) {
        const auto order = overviewOrder();
        const std::array<juce::String, moduleCount> hints{
            "Lock the melody.", "Hold every word.",   "Tame the edge.",
            "Shape harmonics.", "Give it space.",     "Find the rhythm.",
            "Make a mark.",     "Find your balance.", "Quiet between phrases."};
        const char *groups[] = {"FIRST STAGES", "MIDDLE STAGES", "FINAL STAGES"};
        for (int column = 0; column < 3; ++column) {
            const int x = 32 + column * 356;
            measurement(g, groups[column], {x + 14, 204, 310, 16}, 10, muted);
            panel(g, {static_cast<float>(x), 224, 344, 286}, 3);
            for (int row = 0; row < 3; ++row) {
                const int slot = column * 3 + row, module = order[static_cast<size_t>(slot)] - 1,
                          y = 224 + row * 98;
                if (row > 0) {
                    g.setColour(shadow);
                    g.drawHorizontalLine(y - 7, x + 14.f, x + 330.f);
                }
                tea_icons::draw(g, module + 1, {x + 14.f, y + 12.f, 24, 24}, accent);
                text(g, pageNames[static_cast<size_t>(module) + 1], {x + 48, y + 9, 150, 28}, 20, ink,
                     true);
                text(g, hints[static_cast<size_t>(module)], {x + 186, y + 14, 147, 20}, 10, muted);
            }
        }
        text(g, "Signal order", {35, 517, 140, 19}, 11, ink, true);
        text(g, "Drag any stage to move it. Alt + Left / Right works from the keyboard.",
             {230, 517, 845, 19}, 10, muted, false, juce::Justification::centredRight);
    }

    void paintModule(juce::Graphics &g) {
        if (page >= 9 || page == 5 || page == 6)
            return;
        if (page == 8) {
            panel(g, {30, 449, 1060, 112}, 18);
            text(g, "Selected band", {52, 454, 151, 19}, 11, ink, true);
            text(g, "Drag bands. Scroll Q.", {52, 536, 168, 17}, 9, muted);
            return;
        }
        if (page == 1) {
            panel(g, {35, 207, 345, 324}, 21);
            panel(g, {739, 207, 345, 324}, 21);
            if (!advancedPages[1])
                text(g, "Keep the melody. Shape the character.", {765, 228, 297, 24}, 12, muted);
            text(g, "CUSTOM SCALE", {40, 550, 146, 20}, 9, muted, true);
            // The central instrument owns its cached dial and changing live keyboard.
            return;
        }
        panel(g, {344, 216, 746, 345}, 3);
    }

    void meter(juce::Graphics &g, juce::Rectangle<int> r, juce::String label, float value, float maximum,
               juce::Colour colour, juce::String readout) {
        text(g, label, r.removeFromTop(20), 10, muted, true);
        auto bar = r.removeFromTop(10).toFloat();
        g.setColour(shadow);
        g.fillRoundedRectangle(bar, 3);
        g.setColour(colour);
        g.fillRoundedRectangle(
            bar.withWidth(juce::jmax(0.0f, bar.getWidth() * juce::jlimit(0.0f, 1.0f, value / maximum))),
            5);
        measurement(g, readout, r.translated(0, 4), 11, ink);
    }

    void paintRack(juce::Graphics &g) {
        const auto dbText = [](float linear) {
            return linear > 0.00001f ? juce::String(juce::Decibels::gainToDecibels(linear), 1) + " dBFS"
                                     : juce::String("-inf dBFS");
        };
        meter(g, {53, 627, 122, 59}, "INPUT", juce::Decibels::gainToDecibels(input, -60.0f) + 60, 60,
              phosphor, dbText(input));
        meter(g, {196, 627, 122, 59}, "OUTPUT", juce::Decibels::gainToDecibels(output, -60.0f) + 60, 60,
              phosphor, dbText(output));
        meter(g, {339, 627, 122, 59}, "COMP REDUCTION", compression, 24, accent,
              juce::String(compression, 1) + " dB");
        meter(g, {482, 627, 122, 59}, "DE-ESS REDUCTION", deessing, 24, accent,
              juce::String(deessing, 1) + " dB");
    }

    void choosePreset(bool saving) {
        if (chooser)
            return;
        auto directory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                             .getChildFile("Methane Co")
                             .getChildFile("TeaVOX Open presets");
        directory.createDirectory();
        chooser = std::make_unique<juce::FileChooser>(
            saving ? "Save TeaVOX Open preset" : "Load TeaVOX Open preset",
            saving ? directory.getChildFile("My Vocal.teavox") : directory, "*.teavox");
        const auto flags = juce::FileBrowserComponent::canSelectFiles |
                           (saving ? juce::FileBrowserComponent::saveMode |
                                         juce::FileBrowserComponent::warnAboutOverwriting
                                   : juce::FileBrowserComponent::openMode);
        chooser->launchAsync(flags, [safe = juce::Component::SafePointer<Interface>(this),
                                     saving](const juce::FileChooser &fc) {
            if (safe == nullptr)
                return;
            auto file = fc.getResult();
            if (file != juce::File()) {
                if (saving)
                    file = file.withFileExtension("teavox");
                const bool ok =
                    saving ? safe->processor.saveUserPreset(file) : safe->processor.loadUserPreset(file);
                safe->status = ok ? (saving ? "Saved " : "Loaded ") + file.getFileName()
                                  : "Preset " + juce::String(saving ? "save" : "load") +
                                        " failed. Choose a valid, writable preset file.";
                safe->repaint();
            }
            // Keep the chooser alive until its callback has returned.
            juce::MessageManager::callAsync([safe] {
                if (safe != nullptr)
                    safe->chooser.reset();
            });
        });
    }

    void timerCallback() override {
        const auto finite = [](float v) { return std::isfinite(v) ? v : 0.0f; };
        const auto quantized = [&finite](float value) {
            const float v = juce::jlimit(0.0f, 1000.0f, finite(value));
            return std::round(v * 10000.0f) / 10000.0f;
        };
        const auto nextInput = quantized(processor.meterInput.load(std::memory_order_relaxed));
        const auto nextOutput = quantized(processor.meterOutput.load(std::memory_order_relaxed));
        const auto nextCompression = quantized(processor.meterComp.load(std::memory_order_relaxed));
        const auto nextDeessing = quantized(processor.meterDeEss.load(std::memory_order_relaxed));
        if (nextInput != input || nextOutput != output || nextCompression != compression ||
            nextDeessing != deessing) {
            input = nextInput;
            output = nextOutput;
            compression = nextCompression;
            deessing = nextDeessing;
            repaint(49, 625, 560, 65);
        }
        pitch = processor.meterPitch.load(std::memory_order_relaxed);
        target = processor.meterTarget.load(std::memory_order_relaxed);
        if (page == 1)
            instrument.update(pitch, target, processor.meterConfidence.load(std::memory_order_relaxed));
        if (page == 4) {
            const int bands = 1 + (int)processor.parameters.getRawParameterValue("sat.bands")
                                      ->load(std::memory_order_relaxed);
            if (bands != activeBands) {
                activeBands = bands;
                for (int i = 1; i <= 6; ++i)
                    bandSelector.setItemEnabled(i, i <= bands);
                if (bandSelector.getSelectedId() > bands)
                    bandSelector.setSelectedId(1);
                for (size_t i = 3; i < controls[4].size(); ++i) {
                    const bool active = (int)i - 3 < bands - 1;
                    controls[4][i]->setEnabled(active);
                    controls[4][i]->setAlpha(active ? 1.0f : 0.36f);
                }
            }
        }
        if (stageGraphs[(size_t)page])
            stageGraphs[(size_t)page]->tick();
        if (page == 5 && verbPage)
            verbPage->tick();
        if (page == 6 && delayPage)
            delayPage->tick();
        routing->tick();
        if (page == 8 && eqGainBank)
            eqGainBank->tick();
        if (page == 9 && gatePage)
            gatePage->tick();
        // JUCE dispatches ComboBox changes asynchronously. Only synchronize a
        // new host program: comparing against the selected ID here would erase
        // a user choice before its queued onChange callback can apply it.
        const int current = processor.getCurrentProgram();
        if (current != observedProgram) {
            observedProgram = current;
            preset.setSelectedId(current + 1, juce::dontSendNotification);
        }
    }

    TeaVoxProcessor &processor;
    juce::Image surface;
    PitchInstrument instrument;
    TeaLook look;

    juce::ComboBox preset, bandSelector, eqBandSelector;
    std::unique_ptr<RoutingStrip> routing;
    TipButton pageTip;
    std::array<juce::TextButton, 12> customNotes;
    std::unique_ptr<juce::ParameterAttachment> customMaskAttachment;
    juce::TextButton load, save, reload, advanced, talk, recommended, settingsButton;
    std::array<bool, pageCount> advancedPages{};
    std::array<juce::TextButton, pageCount> tabs;
    std::array<juce::TextButton, moduleCount> open;
    std::array<std::unique_ptr<Control>, moduleCount> enables;
    std::array<std::vector<std::unique_ptr<Control>>, pageCount> controls;
    std::vector<std::unique_ptr<Control>> bandControls, eqBandControls;
    std::unique_ptr<EQInstrument> eqInstrument;
    std::unique_ptr<EQGainBank> eqGainBank;
    std::array<std::unique_ptr<StageGraph>, pageCount> stageGraphs;
    std::unique_ptr<ExtendedGatePage> gatePage;
    std::unique_ptr<SpatialPage> verbPage, delayPage;
    std::unique_ptr<TealyPage> tealyPage;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String status;
    int page = 0, activeBands = -1, observedProgram = -1;
    float input = 0, output = 0, compression = 0, deessing = 0, pitch = -1, target = -1;
};

TeaVoxEditor::TeaVoxEditor(TeaVoxProcessor &processor)
    : AudioProcessorEditor(processor), ui(std::make_unique<Interface>(processor)) {
    addAndMakeVisible(*ui);
    setResizable(true, true);
    setResizeLimits(896, 592, 1680, 1110);
    if (auto *constrainer = getConstrainer())
        constrainer->setFixedAspectRatio((double)canvasW / canvasH);
    setSize(canvasW, canvasH);
}

TeaVoxEditor::~TeaVoxEditor() = default;

void TeaVoxEditor::paint(juce::Graphics &g) {
    g.fillAll(chassis);
}

void TeaVoxEditor::resized() {
    const auto scale = juce::jmin((float)getWidth() / canvasW, (float)getHeight() / canvasH);
    ui->setTransform(juce::AffineTransform::scale(scale));
    ui->setTopLeftPosition(juce::roundToInt((getWidth() - canvasW * scale) * 0.5f),
                           juce::roundToInt((getHeight() - canvasH * scale) * 0.5f));
}
