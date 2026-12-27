#include <cstddef>
#include "Parameters.h"
#include "Presets.h"
#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <string>

int main() {
    int failures = 0;
    const auto require = [&](bool condition, const std::string &message) {
        if (!condition) {
            std::cerr << message << '\n';
            ++failures;
        }
    };
    const auto &presets = tea::factoryPresets();
    const std::array<const char *, 24> names{{"Init / Blank Canvas",
                                              "Natural / Silk",
                                              "Carti / Air & Edge",
                                              "A$AP Rocky / Haze",
                                              "Ye / Soul Circuit",
                                              "Yeat / Chrome",
                                              "Ken Carson / Overdrive",
                                              "2hollis / Glass",
                                              "Hard Lock / Zero",
                                              "Travis / Night Flight",
                                              "TeaGate / Vocal Clean",
                                              "TeaGate / Hard Stop",
                                              "The Weeknd / Neon Velvet",
                                              "Drake / After Hours",
                                              "Billie Eilish / Close Whisper",
                                              "Frank Ocean / Soft Focus",
                                              "SZA / Warm Orbit",
                                              "Post Malone / Worn Halo",
                                              "T-Pain / Gold Circuit",
                                              "Don Toliver / Lunar Drift",
                                              "Juice WRLD / Melodic Ink",
                                              "Future / Pluto Glass",
                                              "Kendrick Lamar / Front Row",
                                              "Ariana Grande / Air Bloom"}};
    require(presets.size() == names.size(), "Expected 24 factory presets");
    std::map<std::string, const tea::ParameterSpec *> specs;
    for (const auto &spec : tea::parameterSpecs)
        specs.emplace(spec.id, &spec);
    std::set<std::string> uniqueNames;
    for (std::size_t i = 0; i < presets.size(); ++i) {
        const auto &preset = presets[i];
        require(uniqueNames.insert(preset.name).second, "Duplicate preset name");
        if (i < names.size())
            require(preset.name == std::string(names[i]),
                    "Preset name/order changed at " + std::to_string(i));
        require(preset.description && preset.description[0],
                std::string(preset.name) + ": missing description");
        std::set<std::string> ids;
        for (const auto &setting : preset.values) {
            const std::string label = std::string(preset.name) + ": " + setting.id;
            require(ids.insert(setting.id).second, label + " repeated");
            const auto spec = specs.find(setting.id);
            require(spec != specs.end(), label + " unknown parameter");
            if (spec == specs.end())
                continue;
            require(std::isfinite(setting.value), label + " not finite");
            require(setting.value >= spec->second->minimum && setting.value <= spec->second->maximum,
                    label + " out of range");
            if (spec->second->kind != tea::ParameterKind::Float)
                require(setting.value == std::round(setting.value), label + " requires integer value");
            require(setting.id != std::string("tune.key") && setting.id != std::string("tune.scale") &&
                        setting.id != std::string("tune.customMask"),
                    label + " must preserve song notes");
        }
    }
    const auto effective = [&](std::size_t index, const char *id) {
        for (const auto &setting : presets[index].values)
            if (std::string(setting.id) == id)
                return setting.value;
        return specs.at(id)->initial;
    };
    // Each new voice needs its own tonal, dynamic and spatial treatment.
    const std::array<const char *, 5> tone{
        {"eq.b1.freq", "eq.b2.freq", "eq.b2.gain", "eq.b5.gain", "eq.b6.gain"}};
    const std::array<const char *, 5> dynamics{
        {"comp.threshold", "comp.ratio", "comp.attack", "comp.release", "comp.mix"}};
    const std::array<const char *, 5> space{
        {"verb.decay", "verb.mix", "verb.predelay", "delay.mix", "verb.widthHigh"}};
    const auto differs = [&](std::size_t a, std::size_t b, const auto &parameters) {
        for (const auto *id : parameters)
            if (effective(a, id) != effective(b, id))
                return true;
        return false;
    };
    for (std::size_t i = 12; i < presets.size(); ++i) {
        require(effective(i, "eq.enabled") == 1 && effective(i, "comp.enabled") == 1,
                std::string(presets[i].name) + ": needs tonal and dynamic treatment");
        for (std::size_t j = 12; j < i; ++j) {
            require(differs(i, j, tone), "Artist presets share identical EQ");
            require(differs(i, j, dynamics), "Artist presets share identical dynamics");
            require(differs(i, j, space), "Artist presets share identical space");
        }
    }
    if (failures)
        return 1;
    std::cout << "Preset catalog passed: 24 presets, stable legacy order, valid unique settings and "
                 "distinct artist treatments\n";
}
