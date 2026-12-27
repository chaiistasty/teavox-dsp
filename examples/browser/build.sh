#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
out=build-browser
mkdir -p "$out"
"${WASI_SDK_PATH:?Set WASI_SDK_PATH to the extracted WASI SDK directory}/bin/clang++" \
  -std=c++17 -O3 -fno-exceptions -mexec-model=reactor -Iinclude -Iinclude/teavox \
  examples/browser/probe.cpp src/PitchEngine.cpp -Wl,--strip-all -o "$out/pitch.wasm"
cp examples/browser/index.html examples/browser/style.css examples/browser/app.mjs \
  examples/browser/engine.mjs plugin/fonts/space-mono-*.ttf plugin/fonts/OFL.txt \
  LICENSE NOTICE examples/browser/wasi-notices.txt "$out/"
