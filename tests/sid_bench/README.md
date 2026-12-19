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
| `sid_…` | The SID synth mode's oscillators only, band limited: `sid::render_pair()` as a voice's unison part calls it. `st`, `pt`, `ps` and `pst` are the combined waves (saw+triangle, pulse+triangle, pulse+saw, all three), on the chip named |
| `sid_saw_f6581`, `sid_saw_f8580`, `sid_saw_pulse_f6581` | One SID synth voice whole: its oscillators, then the SID filter (`dsp/filter/sid_filter.h`) at FC 512 and res 8, at the level a voice reaches the filter |
| `sid_saw_f6581_cfg`, `sid_saw_f8580_cfg` | The same, the filter set up again every block (`configure()`) with its cutoff moving, as a voice's is while an envelope, LFO or knob moves its cutoff |
| `…_b16`, `…_b13` | The same renders in calls of 16 or 13 samples: the Deluge's audio routine calls a voice with whatever's due, often 10 to 20 samples, so each call's fixed cost counts. It rounds a call to a multiple of 4 but for one cut short at a song tick, which 13 stands for |
| `fp…` | A whole chip in [reSIDfp](https://github.com/libsidplayfp/libresidfp) (libresidfp, December 2026), `SID::clock(buf, n)`, decimating (`dec`) or resampling (`res`) |

## Results

In the tables below, each figure is instructions per output sample (the `per smp` column).

**VA reference**

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `va_saw` | 8.9 | 11.7 |
| `va_saw_square` | 17.7 | 29.4 |
| `va_saw_sync` | 11.8 | 28.9 |

**The SID synth mode's oscillators** (`sid::render_pair()`, one voice's unison part), before and after the plain
waves moved onto the VA engine's driver (`src/dsp/fixed/osc/sid/cores.h`). Both versions render the same audio: the
largest difference between them is 96 dB below the signal. Noise and the combined waves still use the SID's own
renderer: they're in the next table.

| Render | 110 Hz before | 110 Hz after | 1760 Hz before | 1760 Hz after |
|---|---:|---:|---:|---:|
| `sid_saw` | 37.1 | 5.8 | 38.0 | 8.7 |
| `sid_pulse` | 37.6 | 6.0 | 39.3 | 11.8 |
| `sid_triangle` | 24.1 | 5.3 | 24.1 | 5.3 |
| `sid_saw_pulse` (both heard) | 75.6 | 12.2 | 79.0 | 23.9 |
| `sid_saw_sync` | 74.3 | 7.8 | 76.1 | 14.7 |
| `sid_triangle_ring` | 83.7 | 9.1 | 85.5 | 11.4 |

**Noise and the combined waves** (the SID's own renderer, `src/dsp/fixed/osc/sid/oscillator.cpp`)

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `sid_noise` | 34.0 | 59.8 |
| `sid_st_6581` | 77.0 | 77.3 |
| `sid_pt_8580` | 106.8 | 107.6 |
| `sid_ps_8580` | 98.1 | 99.0 |
| `sid_pst_8580` | 99.1 | 100.0 |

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

**One SID synth voice, oscillators and filter** (the 6581 filter with its distortion, fitted to reSIDfp)

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `sid_saw_f8580` | 25.1 | 28.0 |
| `sid_saw_f6581` | 46.2 | 49.0 |
| `sid_saw_pulse_f6581` (both oscillators) | 52.5 | 64.3 |
| `sid_saw_f8580_cfg` (set up every block) | 27.9 | 30.8 |
| `sid_saw_f6581_cfg` (set up every block) | 49.1 | 52.0 |

Setting the filter up (`configure()`) costs 316 instructions a call on the 6581 and 303 on the 8580 (it was 500 and 610
with the library's log2, tan and pow, and a search along the 8580's curve). A voice's filter is set up again in each
block where one of its settings has changed (`FilterSet::setConfig` skips it otherwise): with an envelope, LFO or knob
moving the cutoff, every block. Then it costs more the shorter the blocks: about 2.5 instructions a sample at the
128-sample blocks here, and twice that at 64. With the filter's settings still, nothing.

Instruction counts miss most of what the filter costs on a Deluge. Its sums run one after another, each waiting for
the last, and the A9's floating-point unit takes several cycles over each. Timed on a Deluge with its cycle counter
(8 voices, the audio routine's calls 12 to 16 samples long), the 6581's filter took 168 cycles a sample with its sums
as they were before and 143 with them as they are now, though both are 42 instructions here. The 8580's takes about 62.
Of the 6581's 168 cycles, its two divides took 23. A reciprocal estimate (NEON) in their place was slower, at 191.

**In short calls**, as the Deluge makes them

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `va_saw_b16` | 25.8 | 28.7 |
| `va_saw_b13` | 32.0 | 34.9 |
| `va_saw_square_b13` | 61.9 | 74.0 |
| `sid_saw_b16` | 23.5 | 26.4 |
| `sid_saw_b13` | 36.9 | 39.8 |
| `sid_saw_pulse_b16` | 45.7 | 57.7 |
| `sid_saw_pulse_b13` | 64.5 | 76.5 |
| `sid_pt_8580_b13` | 137.6 | 143.2 |
| `sid_saw_f6581_b13` | 80.9 | 83.8 |
| `sid_saw_f8580_b13` | 59.3 | 62.3 |

Each render's cost a call and a sample, from the same render in 128- and 16-sample calls at 110 Hz:

| Render | A call | A sample |
|---|---:|---:|
| `va_saw` | 309 | 6.4 |
| `va_saw_square` | 591 | 13.0 |
| `sid_saw` | 322 | 3.3 |
| `sid_saw_pulse` | 613 | 7.4 |
| `sid_saw_f6581` | 374 | 43.3 |

An oscillator costs about 310 instructions a call in either engine, in the VA driver they share, against a few a sample
for a plain wave's own work: in the 12 to 16-sample calls the Deluge makes with a few voices playing, most of it. A
call whose length isn't a multiple of 4 costs the SID engine more than the VA engine (`sid_saw_b13` against
`va_saw_b13`): it renders into its scratch and copies over, where the VA engine writes past the call's end. The
filter's own cost a call is small (`sid_saw_f6581` against `sid_saw`). A combined wave sums its whole cycle only in a
call its phase wraps in, unless it's synced or ringed: most short calls at a low note don't.

**A whole reSIDfp chip**

| Render | 110 Hz | 1760 Hz |
|---|---:|---:|
| `fp6581_dec_1v` | 14,463 | 14,497 |
| `fp6581_dec_1v_filter` | 14,262 | 14,296 |
| `fp6581_dec_3v_filter` | 14,811 | 14,962 |
| `fp6581_res_1v_filter` | 18,609 | 18,643 |
| `fp6581_res_3v_filter` | 19,158 | 19,309 |
| `fp8580_dec_3v_filter` | 12,844 | 12,996 |
| `fp8580_res_3v_filter` | 17,192 | 17,343 |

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
| reSIDfp: `sizeof(SID)` | 18,008 |
| reSIDfp: the first chip, with the tables all chips share | 22,105,512 |
| reSIDfp: each chip after | 99,088 |

Setting up reSIDfp's first chip (building the shared tables) takes 2.06 billion instructions: about 7 seconds on the
Deluge, before the first note.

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

- **reSIDfp is further out of reach than reSID.** Its whole chip costs 12,800–19,300 instructions a sample, two to
  three times the Deluge's whole budget, in either output method: it clocks every part every chip cycle, about 22 a
  sample, and its filter's circuit model looks up its large tables every cycle. Its setup takes 22 MB and about 7
  seconds. One SID synth voice, oscillators and filter, costs 25–64 instructions a sample, a few hundredths of one
  reSIDfp chip.

reSIDfp builds bare metal with two changes, which `run.sh` makes: its table-building threads run one after another
(`bare_threads.h`; the toolchain has no threads), and `ZeroOrderResampler::input()` takes `int32_t`, as the method it
overrides does (as `int`, it doesn't override where `int32_t` is `long`, as here). Its background noise seeds itself
from `_getentropy`, which `main.cpp` supplies.

The route the numbers point to is a SID-flavoured engine, not reSID as-is:

- Take reSID's per-voice parts: the waveform logic, the combined-waveform tables, the noise generator, the envelope and
  the filter model.
- Make the envelope's stepping arithmetic, and share the filter's tables between voices.
- Band limit the edges with the VA engine's polyBLEP rather than clocking at 1 MHz.

## Voices at the Deluge's speed (December 2026)

How many voices the SID engine plays before the firmware starts culling, measured in delugemu with its Deluge-speed
timing (`dzcache` plugin, `lean=1,timectl=1,cachesim=0,cpi=1.45`, calibrated against a Deluge). A measuring build
counted the voices every render and the culls, in 2-second windows; each song is 8 tracks of one synth, each holding
16 notes for 4 bars (128 voices offered), retriggering together every 4 bars. Averages are over 24 seconds of play,
after the first 6.

| Patch | Voices (average) | Most | Culls per 5 s |
|---|---:|---:|---:|
| SID, one pulse oscillator, no filter | 128 (all offered) | 128 | 0 |
| ...the same over 16 tracks, 256 offered | 119 | 171 | 80 soft, 3.5 hard |
| SID, pulse + saw, no filter | 113 | 128 | 7.5 soft, 1 hard |
| SID, pulse + saw, SID 8580 filter | 75 | 93 | 33 soft |
| SID, pulse + saw, SID 6581 filter | 56 | 68 | 45 soft |
| Subtractive, saw + saw, no filter | 74 | 103 | 38 soft, 1.5 hard |
| Subtractive, saw + saw, 24 dB ladder | 36 | 44 | 58 soft |

The "most" is the moment every 4 bars when the new notes start while the last ones release. On hardware expect fewer:
the emulator keeps 15–30% more voices than a Deluge at the same load (delugemu's `tools/perf/README.md`). The songs and
the measuring build's code aren't in the repository.
