# Phase distortion in the complex engine

## What it is

It distorts the phase of the oscillator as it's being rendered. Instead of a phasor or whatever it's a phasor processed
through a couple functions.

    h = x + L · lean(x)                            the symmetry
    f = h + (a / r) · (step(r · h) − r · h)        the bends

`step(θ)` is a smooth staircase approximation with one stair a cycle of θ, and each stair is a smooth step. With the
amount a at 1, f is a staircase of r stairs a cycle. At 0 it's h. In between it's a mix of the two, and both only rise,
so f only rises.

### Why that smooth step

It's the lowest order polynomial whose first and second derivatives are 0 at both ends. Same reasoning for the lean. The
derivatives being smooth means we can get away without any extra antialiasing.

### Why the symmetry is a lean of the whole cycle

Tilting each bend, so that it starts fast and ends slow, is close to inaudible on a saw. Leaning the cycle makes some
bends quicker and others slower, which changes the balance of the harmonics. At even ratios a sine has no even ones
without it.

The lean is two parabolas, `u (1 − |u|)` with u from -1 to 1 over the cycle. They meet at the same slope, so the phase's
speed is continuous, though its acceleration isn't. A quintic whose second derivative is continuous too was tried first.
Surprisingly it sounded about the same despite this function theoretically aliasing. 

For a saw and a sine it's centred on the wave's zero crossings, so it adds no DC. There it would leave a square exactly
as it was, because a square's edges are all that a phase distortion can move. So a square's is a quarter of a cycle on,
which makes it a pulse width, with a pulse's DC. Unfortunately a whole number of bends with no symmetry doesn't change a
plain square, I don't have a good solution beyond "don't do that".

## Ratios between whole numbers

The bends have their own phase, at the ratio times the oscillator's pitch. At 2.01 they drift slowly through the cycle.
Working them out from the oscillator's phase would instead leave a jump at each wrap that needs more correcting.

It also means that sweeping the ratio doesn't click. The cost is that the bends could end up anywhere so the voice
starts them in step with the oscillator (`bendsInStep()`), and they keep moving while the level is 0.

Their increment wraps past the sample rate, where the other warpers' drop an octave to stay below Nyquist. So a glide
down from a high note leaves whole bends where they'd have been without it.

## High notes

A bend that's over in a few samples aliases. Two things hold that back, both worked out once a block:

- The sharpness is limited so that a bend takes at least 8 samples, at the lean's fastest.
- Once even the gentlest bend can't have that, the amount falls as the inverse square of the pitch.

At full amount and sharpness a sine's inharmonic part stays at least 66 dB below the sound, from 55 Hz to 3.5 kHz at
ratios of 1, 2, 5 and 16, against 69 dB for the plain sine. A plain saw's is 27 to 44 dB below. Under one gentle bend
it's within 3 dB of that. One bend at its sharpest is the worst case, at 23 to 33 dB below.

## Cost

It makes the offsets an FM warper would (`warp.h`), so the oscillators and their band limiting are the same code.

| | Cycles |
| --- | --- |
| Phase distortion, timbre at 0 | 1210 |
| Phase distortion, with timbre | 1954 |
| FM's modulator | 1937 |

The phases are kept in 32 bits, so that rounding never moves f backwards by enough to matter, and the curves are worked
out in 16, eight samples to a vector. With timbre at 0 a loop without the lean is used, as that's over a third of the work.
