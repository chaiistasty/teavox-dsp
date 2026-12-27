# TeaVOX DSP

[![Tests](https://github.com/chaiistasty/teavox-dsp/actions/workflows/tests.yml/badge.svg)](https://github.com/chaiistasty/teavox-dsp/actions/workflows/tests.yml) · [Integration guide](docs/integration.md) · [Build the plug-in](plugin/README.md) · [AGPL-3.0-or-later](NOTICE)

I built TeaVOX to process my vocals. This edition pulls the engines out of version 2 so you can build a tuner, drive MIDI from a voice or put a de-esser in an existing signal path. The C++17 libraries need only the standard library. The optional JUCE project puts nine stages together in a working plug-in.

[![TeaVOX Open tracking a synthetic A3 in the pitch editor](docs/teatune.png)](plugin/README.md)

### Try the pitch detector

[**Open the stereo test in your browser**](https://chaiistasty.github.io/teavox-dsp/) · [View the WebAssembly example](examples/browser)

Change the routing, tone, sample rate or block size. The page runs the same C++ detector and exports its exact stereo input as a 32-bit float WAV. Try [two channels with opposite polarity](https://chaiistasty.github.io/teavox-dsp/?hz=440&rate=48000&block=127&routing=3). Summing them produces silence, yet the detector can still find A4.

The example puts a 220 Hz test tone in the **right channel only**. A detector that always reads channel zero will miss the entire signal. The probe runs at 48 kHz in blocks of 127 samples with a shorter final block. No recording, audio device or account is needed.

```sh
git clone https://github.com/chaiistasty/teavox-dsp.git
cd teavox-dsp
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
./build/tea_probe
ctest --test-dir build --output-on-failure
```

Use CMake 3.22+ and a C++17 compiler. A passing probe reports MIDI note 57 within 0.1 semitones. One Intel macOS run produced the following result.

```text
Right channel, 220 Hz at 48000 Hz
MIDI 57.001 | confidence 0.998677 | latency 2048 samples
```

### Pick an engine

| CMake target | Public API | Example use |
| --- | --- | --- |
| `TeaVOX::pitch` | [PitchEngine](include/teavox/PitchEngine.h) | Track one voice, constrain a scale or follow a MIDI target. |
| `TeaVOX::gate` | [GateEngine](include/teavox/GateEngine.h) | Key a gate from a sidechain with lookahead and hysteresis. |
| `TeaVOX::dynamics` | [TeaComp, TeaDeEss, TeaSat](include/teavox/TeaDSP.h) | Compress, control sibilance or saturate up to six bands. |
| `TeaVOX::eq` | [TeaEQ](include/teavox/TeaEQ.h) | Process seven bands and calculate a response curve for the UI. |
| `TeaVOX::effects` | [TeaVerb, TeaDelay, TeaDrive](include/teavox/TeaEffects.h) | Draw a 16-step delay send or duck the reverb tail. |
| `TeaVOX::midi` | [MidiEngine](include/teavox/MidiEngine.h) | Extract note, pitch bend, CC and trigger events from audio. |
| `TeaVOX::lite` | [teal::Chain](include/teavox/LiteDSP.h) | Use a smaller pitch, dynamics, delay and reverb chain. |

Link `TeaVOX::dsp` for all seven. The headers also include a [pause expander](include/teavox/FastCleaner.h), a [single-producer analyzer buffer](include/teavox/AnalyzerFIFO.h), [routing permutations](include/teavox/ChainRouting.h) and the [factory catalogue](include/teavox/Presets.h).

### Add it to an existing CMake project

```cmake
add_subdirectory(vendor/teavox-dsp)
target_link_libraries(my_processor PRIVATE TeaVOX::dynamics)
```

```cpp
#include <teavox/TeaDSP.h>

tea::TeaComp compressor;

// During setup
compressor.prepare(48000.0, 512);
tea::CompParameters settings;
settings.thresholdDb = -18.0f;
settings.ratio = 3.0f;
compressor.setParameters(settings);

// In the audio callback, with writable planar buffers
compressor.process(channels, channelCount, sampleCount);
```

Keep the processor alive between callbacks. Read the [integration guide](docs/integration.md) for latency, reset and parameter units. A second [sample consumer](examples/consumer/CMakeLists.txt) exercises the installed CMake package.

### Source and scope

Based on Methane Co.'s TeaVOX+ 2.0.0B2 and subsequent pitch, transition and CPU fixes in the 2.x code. **TeaVOX Open** has distinct plug-in IDs, preset storage and a separate build. It includes the JUCE editor, processor, typed assistant, cleanup integration and factory settings. Commercial distribution services, activation, update infrastructure, user sessions and model weights are outside this source release.

The detector is designed for one pitched source. Test your material before using it live. The [regression suite](tests/) covers synthetic inputs and host behavior. Live performance depends on the host, device and buffer size.

[Contribute a regression](CONTRIBUTING.md) · [Report a reproducible issue](https://github.com/chaiistasty/teavox-dsp/issues/new/choose) · [Third-party notices](THIRD_PARTY.md)
