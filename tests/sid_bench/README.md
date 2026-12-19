# SID engine benchmark

This benchmark tests whether a synth engine based on [reSID](https://github.com/simonowen/resid) would be affordable
on the Deluge. reSID is Dag Lem's emulation of the C64's SID chip, version 0.16, licensed GPL v2 or later. The benchmark
measures what reSID costs to render, in each of the ways an engine could use it. It compares that cost with the complex
synth mode's oscillators (`src/dsp/fixed/osc/analog`, the "VA engine").

It is not part of the firmware, and it is not a test that CI runs.

## Running it

```sh
TOOLCHAIN=…/toolchain/current/arm-none-eabi-gcc/bin QEMU=…/qemu-system-arm tests/sid_bench/run.sh
tests/sid_bench/aliasing.py build/sid_bench/wav    # about a minute, plain Python
```

`run.sh` does the following:

- Fetches reSID and argon at pinned commits.
- Builds everything with the firmware's ARM toolchain and Release options: `-O2`, Thumb, Cortex-A9, NEON, LTO.
- Runs the result bare metal on QEMU's `vexpress-a9` board, with semihosting for its output.

Run under `-icount shift=0`, the A9's cycle counter advances one tick per guest instruction, so each render is timed by
the instructions it retires. This is the same measure delugemu ranks render cost by. It is not a count of hardware
cycles. Every render also writes a `.wav` to `build/sid_bench/wav`.

## What it renders

Each render plays one second of a held note, at 110 Hz and at 1760 Hz. The first block, which contains the note-on, is
left out of the count.

| Render | What it is |
|---|---|
| `va_saw`, `va_saw_square`, `va_saw_sync` | The VA engine's oscillators only, band limited: `render_part()` as a voice's unison part calls it |
| `parts_voice…` | One Deluge voice's share of reSID: one `Voice` (oscillator and envelope) clocked once per sample. Optionally its own `Filter`, and a second `Voice` as a sync master |
| `chip_…` | A whole `SID`, using `SID::clock(delta_t, buf, n)` in each of reSID's four sampling methods |

## Results

In the tables below, each figure is instructions per output sample (the `per smp` column).

**VA reference**

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `va_saw` | 8.8 | 11.7 |
| `va_saw_square` | 17.6 | 29.4 |
| `va_saw_sync` | 11.8 | 28.9 |

**The SID synth mode's oscillators** (`sid::render_pair()`, one voice's unison part), before and after the plain
waves moved onto the VA engine's driver (`src/dsp/fixed/osc/sid/cores.h`). Noise and the combined waves
(`sid_pst_8580`) still use the SID's own renderer, so they don't change. Both versions render the same audio: the
largest difference between them is 96 dB below the signal.

| Render | 110 Hz before | 110 Hz after | 1760 Hz before | 1760 Hz after |
|---|---:|---:|---:|---:|
| `sid_saw` | 37.1 | 5.7 | 38.0 | 8.6 |
| `sid_pulse` | 37.6 | 6.0 | 39.3 | 11.8 |
| `sid_triangle` | 24.1 | 5.2 | 24.1 | 5.2 |
| `sid_saw_pulse` (both heard) | 75.6 | 12.2 | 79.0 | 23.9 |
| `sid_saw_sync` | 74.3 | 7.8 | 76.1 | 14.7 |
| `sid_triangle_ring` | 83.7 | 9.0 | 85.5 | 11.3 |
| `sid_noise` | 55.2 | 55.2 | 71.9 | 71.9 |
| `sid_pst_8580` | 166.8 | 166.9 | 171.0 | 171.1 |

**reSID parts for one Deluge voice**

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `parts_voice` | 178 | 185 |
| `parts_voice_slowenv` (decay 750 ms) | 88 | 94 |
| `parts_voice_filter` | 276 | 283 |
| `parts_voice_filter_slowenv` | 186 | 192 |
| `parts_voice_sync_filter` | 413 | 425 |

**A whole reSID chip**

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `chip_fast_1v` | 540 | 546 |
| `chip_fast_1v_filter` | 599 | 605 |
| `chip_fast_3v_filter` | 728 | 757 |
| `chip_interp_3v_filter` | 6,154 | 6,176 |
| `chip_resamp_int_1v` | 33,305 | 33,309 |
| `chip_resamp_int_3v_filter` | 34,394 | 34,416 |
| `chip_resamp_fast_3v_filter` | 20,511 | 20,533 |

For scale: the Deluge has about 9,070 cycles per sample (400 MHz / 44.1 kHz). That is about 6,250 instructions at
delugemu's measured CPI of 1.45, and it must cover everything: every voice, every effect, and the UI.

**Memory**

| Item | Bytes |
|---|---:|
| `sizeof(SID)` | 16,896 |
| One `Voice` | 116 |
| One `Filter` (16 KB of it is two cutoff tables, which could be shared) | 16,460 |
| Chip heap, FAST / INTERPOLATE | 16,904 (the object itself) |
| Chip heap, RESAMPLE_INTERPOLATE | 171,128 |
| Chip heap, RESAMPLE_FAST | 22,782,488 |

**Aliasing**

These figures are the energy away from the note's harmonics, relative to the harmonics' energy. Lower is cleaner.

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `va_saw` (polyBLEP) | -42.8 dB | -28.7 dB |
| `parts_voice` (sampled once a sample) | -33.9 dB | -16.9 dB |
| `chip_fast_1v` | -30.3 dB | -13.2 dB |
| `chip_resamp_int_1v` | -55.0 dB | -42.4 dB |

The measure was checked on synthetic saws at 1760 Hz: a naive saw gives -12.9 dB and a polyBLEP saw -28.7 dB.

## What the results say

- **reSID's accurate modes are out of reach.** RESAMPLE_INTERPOLATE costs about 34,000 instructions a sample for one
  chip, five times the whole budget. RESAMPLE_FAST is cheaper but needs a 22.8 MB table per chip. INTERPOLATE alone
  takes about the whole budget. The cost is in clocking the chip one cycle at a time (about 22 cycles per sample) and in
  the FIR.
- **SAMPLE_FAST is affordable but aliases like a naive oscillator.** A 3-voice chip with its filter costs about 730
  instructions a sample, around 12% of the budget. Its aliasing matches a naive saw: -13 dB at 1760 Hz, against the VA
  engine's -29 dB.
- **One voice's parts cost 90–280 instructions a sample.** That range covers the envelope's rate and whether the voice
  has its own filter. It is 10–30 times the VA oscillator's instruction count, and 1.5–4.5% of the budget per voice. The
  VA figures are NEON, four samples a vector, so on hardware the gap is likely smaller than the instruction ratio. The
  aliasing is again that of a naive oscillator.
- **The envelope costs more than expected.** reSID steps its rate counter in a loop, every 9 cycles at the fastest
  rates, even while the note sustains. So decay 0 costs twice what decay 9 does. A version that works out the steps
  arithmetically would cost little.
- **Sync costs about 140 more instructions a sample.** reSID clocks to each of the master's MSB toggles, and each one
  is an integer divide, which the A9 does in software.

The route the numbers point to is a SID-flavoured engine, not reSID as-is:

- Take reSID's per-voice parts: the waveform logic, the combined-waveform tables, the noise generator, the envelope and
  the filter model.
- Make the envelope's stepping arithmetic, and share the filter's tables between voices.
- Band limit the edges with the VA engine's polyBLEP rather than clocking at 1 MHz.
