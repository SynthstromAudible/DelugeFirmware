# Band limiting FM'd saws and squares in the complex engine

A design note on `band_limit_recorded()` in `src/dsp/fixed/osc/analog/driver.h`: how a saw or square's edges are found
and corrected when its phase is moved by the FM warper, and why it's done by testing every sample.

The figures are modelled Cortex-A9 cycles for a 128-sample block, averaged over three blocks: an instruction trace run
through an approximate in-order model with no cache misses. They're good for comparing, but aren't hardware timings.
They're for one oscillator with timbre, colour and shape at 0, and an FM modulator at ratio 2 with no feedback.

## The problem

A saw or square jumps at its edges, and a jump between two samples aliases. The engine corrects the sample either side
of each jump (a polyBLEP), so it has to know which steps cross an edge, and how far through the step the edge is.

Without FM the phase is a straight line, so the next edge is found by division and there's no search
(`band_limit_ramp()`). With FM the phase speeds up, slows down and can run backwards, so one edge can be crossed several
times in a row.

## What it does

1. **Record.** As the oscillator renders, it leaves the phase each sample was read at in a buffer.
2. **Find, 8 samples at a time** (`mark_crossings()`). Every step is tested against two edges at once, a square's two
   for example, leaving a byte of flags per sample. Nothing is branched on.
3. **Collect.** Only the flagged samples are visited. Each crossing is queued, up to 16.
4. **Correct, 4 crossings at a time** (`CrossingBatch::flush()`). How far through its step each edge was, and the two
   corrections, are worked out for four crossings side by side.

The 8 and the 4 count different things. The 8 are neighbouring samples. The 4 are crossings, from anywhere in the block.
The search runs on every sample, so it uses two vectors side by side to keep NEON from waiting on its own results.
Crossings are rarer, so they're done one vector at a time.

## Why the crossings aren't worked out in advance

The phase is a line plus depth × sine(modulator's phase). Where that meets an edge has no formula. It would take
repeated guesses per edge, and care not to miss any when the phase turns round and crosses the same edge again. The
modulator's feedback, and a depth that ramps across the block, make it harder still.

A table wouldn't do either. The pattern depends on ratio, depth, the modulator's shape and the pitch, all of which can
be modulated, and it only repeats at simple ratios.

The phase at every sample is needed anyway to read the wave, so testing it is cheap: about 600 cycles a block for a saw
and 800 for a square when nothing crosses. A solver hasn't been built to compare.

## Why it doesn't skip ahead

It used to. From the modulator's depth and pitch it worked out the fastest the phase could move, and jumped the samples
that couldn't reach an edge. That's very cheap when the bound is low. In deep FM the bound is so high that it could
hardly skip, and it tested nearly every sample, one at a time, on the core.

Finding and correcting the edges, skipping → testing every step. The level knob goes up to a swing of 0.625 cycles,
and patch cables can take it further:

| Swing, cycles | Saw, 55 Hz | Square, 55 Hz | Saw, 440 Hz | Square, 440 Hz | Square, 1760 Hz |
| --- | --- | --- | --- | --- | --- |
| 0 | 104 → 592 | 178 → 770 | 296 → 701 | 463 → 865 | 1647 → 1201 |
| 0.25 | 135 → 592 | 256 → 770 | 594 → 701 | 1062 → 865 | 3456 → 1201 |
| 0.5 | 429 → 695 | 645 → 851 | 1560 → 894 | 3022 → 1324 | 8915 → 2932 |
| 1 | 392 → 695 | 964 → 873 | 2542 → 1098 | 4956 → 1728 | 12544 → 4508 |
| 2 | 712 → 722 | 1675 → 1021 | 4082 → 1551 | 8074 → 2580 | 10198 → 3595 |
| 8 | 2284 → 1058 | 4770 → 1687 | 4238 → 1720 | 8648 → 3080 | 9026 → 3170 |

So light FM on low notes costs more than it did, by up to about 600 cycles, or 11% of the FM'd oscillator. In return the
worst cases of the correcting cost about a third of what they did. The worst case is what decides how many voices fit,
and testing every step needs no bound to be kept right as the warper changes.

Keeping both and choosing by the bound would win back the light, low notes, at the price of a second search to maintain
and the bound with it.

## Does the cost depend on depth?

The search doesn't. The number of crossings does, so the correcting does. From no depth to a swing of 2 cycles, the
whole FM'd oscillator goes from 5280 to 6134 cycles for a saw at 440 Hz, where it went from 4965 to 8754.

## Would a lower maximum depth make it faster?

Only at the depths it took away. A patch already within the limit would have as many crossings as before, and the search
costs the same whatever the limit. Most of an FM'd oscillator is its modulator's sine and its own samples, which don't
depend on depth.

## Where it's used

Only for saws and squares under FM. A sine has no edges, and unwarped, synced and ring modulated oscillators step from
edge to edge.
