#include "TealyNeuralVoice.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
void check(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}
int main() {
    try {
        const float silent[]{0, 0, 0, 0}, quiet[]{.02f, -.02f, .02f, -.02f},
            loud[]{.5f, -.5f, .5f, -.5f};
        const float corrupt[]{std::numeric_limits<float>::infinity(),
                              std::numeric_limits<float>::quiet_NaN(), 0, 0};
        check(tea::neuralMouthLevel(silent, 4) == 0, "Silent speech must close the mouth");
        check(tea::neuralMouthLevel(quiet, 4) > 0 &&
                  tea::neuralMouthLevel(quiet, 4) < tea::neuralMouthLevel(loud, 4),
              "Mouth must follow actual speech amplitude");
        check(tea::neuralMouthLevel(loud, 4) <= 1 && tea::neuralMouthLevel(corrupt, 4) == 0,
              "Invalid or loud audio must produce a finite bounded mouth level");
        check(tea::neuralMouthLevel(nullptr, 0) == 0, "Empty audio must close the mouth");
        check(tea::neuralSpeakerId(tea::NeuralVoice::warm) == 5 &&
                  tea::neuralSpeakerId(tea::NeuralVoice::bright) == 0,
              "Named voices must select the intended shipped model speakers");
        std::cout << "Neural voice amplitude validation passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
