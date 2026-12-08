# Shared DSP code

The files under `core/` and `fixed/` are copied verbatim from the `next` branch (next@c6088722f), so the same
oscillator code builds on both branches. **Edit them on `next` and copy them back here**, rather than changing them
on main.

The exceptions, which are main's own:

- `CMakeLists.txt` (this directory): builds `fixed/` as `deluge_dsp_fixed`, the way main builds its `deluge_dsp`.
- `fixed/osc/analog/`: written for both branches at once. Changes made here are copied to `next`.
