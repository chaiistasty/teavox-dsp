#pragma once

class RoutingStrip final : public juce::Component {
  public:
    explicit RoutingStrip(juce::AudioProcessorValueTreeState &state) : parameters(state) {
        setName("Vocal chain order");
        setComponentID("routing.strip");
        setWantsKeyboardFocus(true);
        for (int i = 0; i < 9; ++i) {
            slots[static_cast<size_t>(i)] = std::make_unique<Slot>(*this, i);
            addAndMakeVisible(*slots[static_cast<size_t>(i)]);
        }
        tick();
    }
    tea::ChainRoute current() const {
        return parameters.getRawParameterValue("routing.custom")->load() > .5f
                   ? tea::decodeChainOrder(
                         static_cast<int>(parameters.getRawParameterValue("routing.order")->load()))
                   : tea::legacyRouting(
                         static_cast<int>(parameters.getRawParameterValue("chainOrder")->load()));
    }
    void recommended() {
        if (auto *p = parameters.getParameter("chainOrder")) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->convertTo0to1(1));
            p->endChangeGesture();
        }
        if (auto *p = parameters.getParameter("routing.custom")) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(0);
            p->endChangeGesture();
        }
        tick();
    }
    void tick() {
        const auto next = current();
        if (next == order && initialized)
            return;
        const auto previous = order;
        std::array<juce::Rectangle<int>, 9> previousBounds{};
        for (int i = 0; i < 9; ++i)
            previousBounds[i] = slots[i]->getBounds();
        animator.cancelAllAnimations(false);
        const bool animate = initialized && isShowing() && getWidth() > 0;
        order = next;
        initialized = true;
        for (int i = 0; i < 9; ++i) {
            auto &slot = *slots[i];
            slot.setName(juce::String(tea::chainStageName(order[i])) + " at chain position " +
                         juce::String(i + 1));
            if (animate) {
                int old = 0;
                for (int j = 0; j < 9; ++j)
                    if (previous[j] == order[i])
                        old = j;
                slot.setBounds(previousBounds[old]);
                animator.animateComponent(&slot, boundsFor(i), 1.f, 200, false, 1, 0);
            } else
                slot.setBounds(boundsFor(i));
            slot.repaint();
        }
        if (onChange)
            onChange();
        repaint();
    }
    void resized() override {
        animator.cancelAllAnimations(false);
        for (int i = 0; i < 9; ++i)
            slots[i]->setBounds(boundsFor(i));
    }
    void paintOverChildren(juce::Graphics &g) override {
        if (dragged < 0)
            return;
        const auto target = boundsFor(dropAt).toFloat();
        g.setColour(accent);
        g.fillRect(target.getX() - 2, 2.f, 2.f, float(getHeight() - 4));
        auto ghost = boundsFor(dragged).toFloat().withCentre(
            {juce::jlimit(ghostWidth * .5f, float(getWidth()) - ghostWidth * .5f, dragPoint.x),
             float(getHeight()) * .5f});
        g.setColour(juce::Colours::black.withAlpha(.5f));
        g.fillRoundedRectangle(ghost.translated(2, 2), 4);
        g.setColour(light.brighter(.12f));
        g.fillRoundedRectangle(ghost, 4);
        g.setColour(accent);
        g.drawRoundedRectangle(ghost.reduced(.5f), 4, 1.4f);
        text(g, tea::chainStageName(order[static_cast<size_t>(dragged)]),
             ghost.toNearestInt().reduced(9, 0), 11, ink, true, juce::Justification::centred);
    }
    bool keyPressed(const juce::KeyPress &key) override {
        if (key.getKeyCode() != juce::KeyPress::leftKey && key.getKeyCode() != juce::KeyPress::rightKey)
            return false;
        const int next =
            juce::jlimit(0, 8, selected + (key.getKeyCode() == juce::KeyPress::leftKey ? -1 : 1));
        if (key.getModifiers().isAltDown())
            move(selected, next);
        selected = next;
        slots[static_cast<size_t>(selected)]->grabKeyboardFocus();
        repaint();
        return true;
    }
    std::function<void()> onChange;

  private:
    struct Slot final : juce::Component, juce::SettableTooltipClient {
        Slot(RoutingStrip &strip, int at) : owner(strip), index(at) {
            setWantsKeyboardFocus(true);
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
            setDescription("Drag this stage to any chain position. Left/Right selects a stage; "
                           "Alt+Left/Right moves it. Moving stages changes the sound. Recommended "
                           "restores a useful vocal starting order.");
        }
        void paint(juce::Graphics &g) override {
            const bool focused = hasKeyboardFocus(true);
            const auto r = getLocalBounds().toFloat().reduced(.5f);
            g.setColour(focused ? light : panelFace);
            g.fillRoundedRectangle(r, 3);
            g.setColour(focused ? accent : shadow);
            g.drawRoundedRectangle(r, 3, 1);
            measurement(g, juce::String(index + 1), {6, 0, 18, getHeight()}, 9, muted);
            text(g, tea::chainStageName(owner.order[static_cast<size_t>(index)]),
                 {24, 0, getWidth() - 28, getHeight()}, 11, focused ? accent : ink, true);
        }
        void mouseDown(const juce::MouseEvent &) override {
            owner.selected = index;
            grabKeyboardFocus();
        }
        void mouseDrag(const juce::MouseEvent &e) override {
            if (e.getDistanceFromDragStart() < 4)
                return;
            owner.animator.cancelAllAnimations(true);
            owner.dragged = index;
            owner.dragPoint = e.getEventRelativeTo(&owner).position;
            owner.dropAt = juce::jlimit(0, 8, int(owner.dragPoint.x * 9 / owner.getWidth()));
            owner.ghostWidth = float(getWidth());
            setAlpha(.25f);
            owner.repaint();
        }
        void mouseUp(const juce::MouseEvent &e) override {
            setAlpha(1);
            owner.dragged = -1;
            owner.repaint();
            if (e.getDistanceFromDragStart() < 4)
                return;
            const auto point = e.getEventRelativeTo(&owner).position;
            if (point.y < -10 || point.y > owner.getHeight() + 10 || point.x < -10 ||
                point.x > owner.getWidth() + 10)
                return;
            const int target = juce::jlimit(0, 8, static_cast<int>(point.x * 9 / owner.getWidth()));
            owner.move(index, target);
        }
        void focusGained(FocusChangeType) override {
            owner.selected = index;
            repaint();
        }
        void focusLost(FocusChangeType) override { repaint(); }
        RoutingStrip &owner;
        int index;
    };
    juce::Rectangle<int> boundsFor(int i) const {
        const float w = float(getWidth()) / 9;
        return {juce::roundToInt(i * w), 0, juce::roundToInt(w) - 4, getHeight()};
    }
    void move(int from, int to) {
        if (from == to)
            return;
        auto next = current();
        const auto stage = next[static_cast<size_t>(from)];
        if (from < to)
            for (int i = from; i < to; ++i)
                next[static_cast<size_t>(i)] = next[static_cast<size_t>(i + 1)];
        else
            for (int i = from; i > to; --i)
                next[static_cast<size_t>(i)] = next[static_cast<size_t>(i - 1)];
        next[static_cast<size_t>(to)] = stage;
        for (const auto &setting :
             {std::pair<const char *, float>{"routing.order",
                                             static_cast<float>(tea::encodeChainOrder(next))},
              {"routing.custom", 1}}) {
            auto *p = parameters.getParameter(setting.first);
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->convertTo0to1(setting.second));
            p->endChangeGesture();
        }
        selected = to;
        tick();
        slots[static_cast<size_t>(to)]->grabKeyboardFocus();
    }
    juce::AudioProcessorValueTreeState &parameters;
    tea::ChainRoute order = tea::canonicalChainOrder;
    std::array<std::unique_ptr<Slot>, 9> slots;
    juce::ComponentAnimator animator;
    juce::Point<float> dragPoint;
    float ghostWidth = 0;
    int dragged = -1, dropAt = 0;
    int selected = 0;
    bool initialized = false;
};
