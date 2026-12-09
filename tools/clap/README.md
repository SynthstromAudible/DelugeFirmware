# The float instrument as a desktop CLAP plugin

`deluge-float.clap` is the firmware's float instrument (`src/instruments/float`, the warp engine) behind the same CLAP
adapter the firmware hosts instruments through (`src/plugin/clap/make_plugin.h`), built for the desktop at its native
word size.

## Build

```sh
cmake -S tools/clap -B build-clap -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang
cmake --build build-clap
```

It reuses the test trees' library setup (`tests/support/cmake/libs.cmake`), so the DSP, synth, plugin and float
instrument libraries build exactly as the specs build them, position-independent.

## Validate

```sh
clap-validator validate build-clap/deluge-float.clap
```

clap-validator (free-audio/clap-validator) checks the lifecycle, events, params, state and process calls. The plugin
passes every test it runs; the skipped ones are extensions it does not offer (preset discovery, 64-bit audio, audio
port configurations, input ports).

## Load in a desktop host

Copy `build-clap/deluge-float.clap` to `~/.clap/` (Linux) and rescan plugins in the host. The plugin plays notes and
MPE (tuning, brightness, pressure) and publishes the warp row's params, a layer's level and pan.

What a desktop host lacks: the Deluge's own extensions. Without `deluge.resources` a wavetable oscillator is silent (no
table is loaded); without `deluge.budget-host` every note is admitted; without `deluge.memory` the pools come from the C
library. Its saved state (`clap.state`) is the state tree and the param values as JSON.
