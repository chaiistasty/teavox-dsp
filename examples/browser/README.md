# Stereo pitch test

This version of [the C++ example](../probe.cpp) runs the same PitchEngine in WebAssembly. It measures one second of a synthetic stereo signal and plots its first 20 milliseconds. Switch the routing to invert one channel. Adding the two signals would lose the tone, while channel selection can still find it.

## Run locally

Install [WASI SDK 35](https://github.com/WebAssembly/wasi-sdk/releases/tag/wasi-sdk-35), Node.js 22+ and Python 3. Run these commands from the repository root.

```sh
export WASI_SDK_PATH=/path/to/extracted/wasi-sdk
sh examples/browser/build.sh
node examples/browser/test.mjs
python3 -m http.server 8080 --bind 127.0.0.1 --directory build-browser
```

Open [the local page](http://127.0.0.1:8080/). The module is loaded as a WASI reactor. Its exported functions communicate through numeric parameters and two in-memory input buffers. It gets no filesystem, microphone or network access.

## Reproduce a case

**Copy test link** encodes frequency, routing, sample rate and block size in the URL. **Download input WAV** writes exactly the same input samples in a 32-bit float stereo WAV. Compare the waveforms with the [Audio Null Test](https://github.com/chaiistasty/studio-skills/tree/main/skills/audio-null-test) helper. Changing only the block size should leave the input identical.

The Node test checks a 220 Hz right-only reference against the native result, verifies every exported sample and then runs 375 combinations covering silence, phase cancellation, input routing and partial blocks. The displayed latency is the audio delay in samples divided by the sample rate and converted to milliseconds.
