# Integrating the engines

### Install and test a consumer

```sh
cmake --install build --prefix "$PWD/install"
cmake -S examples/consumer -B consumer -DCMAKE_PREFIX_PATH="$PWD/install"
cmake --build consumer
./consumer/probe
```

The installed package exports the same `TeaVOX::` targets as `add_subdirectory`. For a nested build, examples and tests default to off. Set `TEAVOX_TESTS` or `TEAVOX_EXAMPLES` to change this.

### Block lifecycle

1. Keep one instance per signal chain. Allocate large pitch and MIDI instances off the audio thread. The [probe](../examples/probe.cpp) uses a unique pointer.
2. Call `prepare` before processing and again when the sample rate changes. Pass the largest block you plan to send. Allocate host buffers before the callback.
3. Use the parameter structs in the public headers. Apply changes from the processor's owning thread at block boundaries. Queue edits from the UI.
4. Supply one or two writable, non-interleaved float arrays. Each must hold the requested frame count. Do not share one channel buffer between two writable channels.
5. Use `reset` on discontinuous seeks when you want to discard history. Clearing a tail and allowing it to finish are different musical choices. Preserve the object for continuous blocks.

### Units and latency

The DSP structs use linear mix values from 0 to 1. The JUCE host surface and catalogue use percentages for many of the same controls. For example, `comp.mix = 85` in a preset becomes `CompParameters::mix = 0.85f`. The mapping lives in [PluginProcessor.cpp](../plugin/PluginProcessor.cpp).

Pitch key 0 is C. Scale indices 0–5 select chromatic, major, minor, pentatonic, Dorian and custom. In custom mode the low twelve bits select absolute pitch classes starting at C. A nonnegative `midiTargetMidi` selects an explicit target. A negative detector reading means there is no current note.

Query pitch and gate latency **after preparation**. Delay a parallel dry path by the sum of active signal-path latencies and account for any external oversampling. The pitch engine can meter with correction disabled and still delays samples. The probe's 2,048 samples describe one engine at one rate. The complete plug-in reports its own latency to the host.

### Regression recipes

| Symptom | Small reproduction |
| --- | --- |
| The tuner misses one side | Run `tea_probe`. Test the same signal on left only, right only and equal-and-opposite channels. |
| Automation depends on buffer size | Replay the same sample-indexed parameter changes in 7, 127 and 512 frame partitions. Compare aligned output. |
| An old echo reappears after seek | Send an impulse, reset, then feed zeros. Inspect both channels through the longest expected tail. |
| MIDI notes hang | Inspect the event offsets and overflow flag. Call `panic` at transport teardown and send the resulting note-offs. |

When comparing host and library output, record sample rate, channel layout, block schedule, bypass state, input and output trim, dry mix and declared latency first. An offline render cannot establish a live callback deadline.
