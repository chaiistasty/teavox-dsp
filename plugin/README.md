# TeaVOX Open

This is the optional JUCE host integration. The core libraries build independently. The open edition uses its own identifiers, including VST3 code `Tvop`, so existing TeaVOX+ sessions keep their original plug-in assignment.

### Build on macOS

From the repository root with CMake 3.22+, an Apple C++17 toolchain and the macOS SDK installed, run the following.

```sh
git clone --depth 1 --branch 9.0.4 https://github.com/juce-framework/JUCE.git ../JUCE
cmake -S . -B build-open -DCMAKE_BUILD_TYPE=Release \
  -DTEAVOX_PLUGINS=ON -DJUCE_ROOT="$PWD/../JUCE"
cmake --build build-open --parallel 2
ctest --test-dir build-open --output-on-failure
```

With a single-configuration generator, look under `build-open/plugin/TeaVOXOpen_artefacts/Release/` for VST3, AU and Standalone. The build never copies plug-ins into system or user directories. For a VST3 scan and state check use the built-in test host.

```sh
build-open/plugin/open_test_Plugin --validate "$PWD/build-open/plugin/TeaVOXOpen_artefacts/Release/VST3/TeaVOX Open.vst3"
```

Run the host tests in a desktop session. They exercise the editor and virtual MIDI. On Intel macOS the release build passed 16 core checks and five JUCE checks. A separate VST3 scan instantiated the processor, checked 252 host parameters including wrapper slots, and exercised audio and state at 44.1, 48, 96 and 192 kHz. The AU and standalone targets compiled. Other hosts and architectures need separate testing. Non-Apple builds use libcurl 7.85+ and the relevant JUCE platform dependencies.

### Optional features

- **Tealy** supports typed offline controls. Using an online provider sends prompt text and parameter context to the selected service and may incur provider charges. No provider keys ship with this code. Avoid sensitive project details in prompts.
- **Voice** is opt-in. Add `-DTEAVOX_VOICE=ON` on macOS to build the separate on-device speech helper. OS language support and microphone permissions vary. The neural speech and Whisper integrations are present in source with model-dependent paths disabled.
- **Cleanup** includes the real-time expander and the offline capture and replacement code. Offline neural processing needs a compatible external DeepFilterNet executable. The build does not fetch or package that executable. On macOS the panel looks for `Contents/Resources/deep-filter` in the bundle. Keep cleaned takes with the project when moving sessions.
- **Presets** come from the compiled factory catalogue. Artist names describe references for settings. They imply no endorsement and include no artist audio.

The [source notice](../NOTICE) and [dependency notes](../THIRD_PARTY.md) cover this edition. Report the actual host, buffer size and sample rate when filing an issue.
