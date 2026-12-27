# Dependencies and attribution

The core library uses C++17 and its standard library. TeaVOX+ source carries the [AGPL-3.0-or-later notice](NOTICE). This edition reorganizes the modules into installable libraries and separates the JUCE host project from the distribution services.

- The optional integration builds against [JUCE 9.0.4](https://github.com/juce-framework/JUCE/tree/9.0.4) using its [AGPLv3 option](https://github.com/juce-framework/JUCE/blob/9.0.4/LICENSE.md). The framework and its SDKs are external dependencies.
- The Space Mono font files are copyright 2016 The Space Mono Project Authors. Their [SIL Open Font License](plugin/fonts/OFL.txt) accompanies the unmodified files.
- Non-Apple provider transport uses [libcurl](https://curl.se/docs/copyright.html). No curl binary ships here.
- The optional integrations refer to DeepFilterNet, whisper.cpp and sherpa-onnx. Their runtimes, headers, models and voice data are external and carry their own licenses.

The browser example uses [WASI SDK 35](https://github.com/WebAssembly/wasi-sdk/releases/tag/wasi-sdk-35) to build the pitch module. The page includes [runtime notices](examples/browser/wasi-notices.txt) and links to the corresponding source.

This repository distributes source. It contains no commercial installer, game assets, DAW sessions, private recordings or artist audio. Product and artist names belong to their respective owners.
