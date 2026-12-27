#include <cstddef>
#include "ThrowCurve.h"
#include <array>
#include <cassert>
#include <limits>
#include <iostream>
int main() {
    using namespace tea;
    assert(throwStepAt(-1) == 0 && throwStepAt(0) == 0 && throwStepAt(.5f) == 8 && throwStepAt(1) == 15);
    assert(throwStepAt(std::numeric_limits<float>::quiet_NaN()) == 0);
    assert(throwValueAt(0) == 100 && throwValueAt(1) == 0 && throwValueAt(.5f) == 50);
    std::array<float, 16> values{};
    paintThrowSegment(0, 0, 15, 100,
                      [&](int step, float value) { values[static_cast<std::size_t>(step)] = value; });
    for (int i = 0; i < 16; ++i)
        assert(std::abs(values[static_cast<std::size_t>(i)] - 100.f * i / 15) < .001f);
    paintThrowSegment(15, 100, 0, 0,
                      [&](int step, float value) { values[static_cast<std::size_t>(step)] = value; });
    assert(values[0] == 0 && values[15] == 100 && values[8] > 53 && values[8] < 54);
    paintThrowSegment(4, 90, 4, 25,
                      [&](int step, float value) { values[static_cast<std::size_t>(step)] = value; });
    assert(values[4] == 25);
    std::cout << "PASS throw drawing clamps edges, fills fast drags in both directions, and updates "
                 "single steps\n";
}
