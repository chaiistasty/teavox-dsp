#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>

namespace tea {
// Shared by the in-editor character and the optional desktop companion.
inline float tealyMouthOpening(const juce::String &expression, float amplitude) noexcept {
    return expression == "speaking" ? .12f + .88f * juce::jlimit(0.f, 1.f, amplitude) : .12f;
}
class TealyCharacter : public juce::Component {
  public:
    virtual void update(const juce::String &, float speechLevel) = 0;
};
std::unique_ptr<TealyCharacter> makeTealyCharacter();
class TealyDesktopPet final {
  public:
    explicit TealyDesktopPet(std::function<void(const juce::String &)>);
    ~TealyDesktopPet();
    void show(bool);
    bool isVisible() const;
    void update(const juce::String &, float speechLevel);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace tea
