#include "TealyCharacter.h"
#if !JUCE_MAC
namespace tea {
namespace {
class Character final : public TealyCharacter {
  public:
    void update(const juce::String &next, float amplitude) override {
        state = next;
        level = amplitude;
        repaint();
    }
    void paint(juce::Graphics &g) override {
        const auto r = getLocalBounds().toFloat().reduced(32);
        g.setColour(juce::Colour(0xff304a35));
        g.fillRoundedRectangle(r, 20);
        g.setColour(juce::Colour(0xffb8f36b));
        const auto c = r.getCentre();
        g.fillEllipse(c.x - 30, c.y - 18, 8, 12);
        g.fillEllipse(c.x + 22, c.y - 18, 8, 12);
        g.fillRoundedRectangle(c.x - 16, c.y + 12, 32, 3 + 16 * tealyMouthOpening(state, level), 4);
    }

  private:
    juce::String state;
    float level = 0;
};
} // namespace
std::unique_ptr<TealyCharacter> makeTealyCharacter() {
    return std::make_unique<Character>();
}
struct TealyDesktopPet::Impl {};
TealyDesktopPet::TealyDesktopPet(std::function<void(const juce::String &)>)
    : impl(std::make_unique<Impl>()) {}
TealyDesktopPet::~TealyDesktopPet() = default;
void TealyDesktopPet::show(bool) {}
bool TealyDesktopPet::isVisible() const {
    return false;
}
void TealyDesktopPet::update(const juce::String &, float) {}
} // namespace tea
#endif
