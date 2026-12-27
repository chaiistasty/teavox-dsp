#include "PluginEditor.h"
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}
juce::ComboBox *findPreset(juce::Component &component) {
    if (auto *box = dynamic_cast<juce::ComboBox *>(&component);
        box && box->getName() == "Factory preset")
        return box;
    for (auto *child : component.getChildren())
        if (auto *box = findPreset(*child))
            return box;
    return nullptr;
}
void tickBeforeDispatch() {
    // Simulate a busy UI: the timer is due when the queued combo notification runs.
    juce::Thread::sleep(65);
    juce::Timer::callPendingTimersSynchronously();
}
void deliverSelection(juce::ComboBox &box) {
    // onChange is exactly the delayed JUCE notification handler. Calling it here
    // makes timer-before-notification ordering deterministic without a nested loop.
    require(bool(box.onChange), "Preset selection handler missing");
    box.onChange();
}
} // namespace
int main() {
    try {
        juce::ScopedJuceInitialiser_GUI gui;
        TeaVoxProcessor processor;
        std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
        auto *box = findPreset(*editor);
        require(box != nullptr, "Factory preset selector missing");
        require(processor.getNumPrograms() >= 24, "Expanded factory preset catalog missing");
        for (int index = 1; index < processor.getNumPrograms(); ++index) {
            box->setSelectedId(index + 1, juce::sendNotificationAsync);
            require(processor.getCurrentProgram() != index, "Selection was unexpectedly synchronous");
            tickBeforeDispatch();
            deliverSelection(*box);
            require(processor.getCurrentProgram() == index,
                    "Timer discarded a single preset selection before its queued callback");
            require(box->getSelectedId() == index + 1, "Applied preset label disagrees with processor");
        }
        // A host change must update the UI; an older pending UI notification must
        // not apply stale settings after the host has changed programs.
        box->setSelectedId(3, juce::sendNotificationAsync);
        processor.setCurrentProgram(6);
        tickBeforeDispatch();
        require(box->getSelectedId() == 7, "Host-selected preset did not synchronize");
        auto *threshold = processor.parameters.getParameter("comp.threshold");
        threshold->setValueNotifyingHost(threshold->convertTo0to1(-13));
        deliverSelection(*box);
        require(processor.getCurrentProgram() == 6, "Stale UI callback overwrote host selection");
        require(std::abs(processor.parameters.getRawParameterValue("comp.threshold")->load() + 13) <
                    .01f,
                "Stale UI callback reapplied a preset after host automation");
        // A host change arriving before the UI timer must win as well.
        box->setSelectedId(2, juce::sendNotificationAsync);
        processor.setCurrentProgram(8);
        deliverSelection(*box);
        require(processor.getCurrentProgram() == 8 && box->getSelectedId() == 9,
                "Queued UI selection overwrote a newer host program");
        // Native ComboBox deliberately does not notify for the same item. The
        // explicit Reload action restores that factory snapshot in one click.
        const auto reload = [&](auto &&self, juce::Component &c) -> juce::Button * {
            if (auto *b = dynamic_cast<juce::Button *>(&c); b && b->getButtonText() == "Reload")
                return b;
            for (auto *child : c.getChildren())
                if (auto *b = self(self, *child))
                    return b;
            return nullptr;
        };
        const int selected = processor.getCurrentProgram();
        processor.setCurrentProgram(selected);
        const float factory = processor.parameters.getRawParameterValue("comp.threshold")->load();
        threshold->setValueNotifyingHost(threshold->convertTo0to1(factory > -30 ? -44 : -12));
        auto *reset = reload(reload, *editor);
        require(reset && reset->onClick, "Missing Reload preset action");
        reset->onClick();
        require(std::abs(processor.parameters.getRawParameterValue("comp.threshold")->load() - factory) <
                    .01f,
                "Reload did not restore selected factory settings");
        std::cout << "PASS single-click preset selection across timer interleavings, all twelve "
                     "presets, and host synchronization\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
