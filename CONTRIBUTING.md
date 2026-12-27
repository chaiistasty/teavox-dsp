# Contributing

Include the sample rate, block sizes, channel count and routing. Prefer a deterministic impulse, tone or noise generator over a recording. Add a failing case under `tests/` and run the README build and CTest steps. For audio-thread changes include allocation behavior, reset and bypass behavior, and partition checks. Label offline timings as offline results. Never include session files, presets from users or provider keys.

Keep the patch focused. Include a short before-and-after example and say which tests you ran. If you are proposing an API change, explain how existing callers can migrate.

Use [issues](https://github.com/chaiistasty/teavox-dsp/issues) for reproducible bugs and ideas. Please omit personal data and credentials.
