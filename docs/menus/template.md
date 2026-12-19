Sets a sound up for a style of playing in one step. Found in the sound's Master menu, or press the Synth Mode shortcut
twice (once on sample sounds). Turn the select encoder to choose, press it to apply, or press Back to leave without applying.

The list depends on the sound's synth mode:

| Synth mode | Templates |
| --- | --- |
| Subtractive | ADSR, Drum, MPE, Sample, DX7 |
| FM, Ringmod, Complex | ADSR, Drum, MPE |
| SID | Chip, Arp, Bass, Lead, PWM, Sync, Ring, Drum, MPE |

- ADSR: envelopes 1 and 2 ADSR, with the settings and pressure/Y patch cables a new synth has.
- Drum: envelopes 1 and 2 AHD with no attack and a short hold and decay, for one-shot hits. Adds the pressure/Y
  patch cables if missing.
- MPE: envelope 1 follows pressure (volume), envelope 2 follows Y (the filter, in the default patch; the pulse width in
  the SID mode). Removes the pressure-to-volume and Y-to-filter patch cables.
- Sample: sets the sound up like a new kit row (AR envelopes, filters off, velocity cable only), then opens the sample
  browser. Switches the sound to subtractive.
- DX7: sets the sound up like a new DX7 synth (DX7 on oscillator 1, open filter, long release), then opens the DX7
  menu. Switches the sound to subtractive.

## SID templates

Each sets up a whole voice for a classic Commodore 64 technique. All of them set the LPF to the SID 6581 filter, all
the way open (low-pass, no resonance), and the HPF to the HP ladder, all the way down: next to no filtering, but both
ready for their knobs. They replace the sound's patch cables with a new synth's (velocity, pressure and Y; Y bends the
pulse width), plus the template's own.

- Chip: a 25% pulse on oscillator 1 alone, at full while the note is held, with a short release. The default: switching a
  sound to the SID mode applies it.
- Arp: Chip with a 20% pulse and the arpeggiator on, up one octave, unsynced and fast (about 20 ms a note). Hold a
  chord to play it as one voice, as C64 music did.
- Bass: a 30% pulse, mono, with the arpeggiator jumping between the note and its octave in 16ths.
- Lead: legato with a short glide between held notes, and vibrato from LFO 1 (about 6 Hz, ±0.4 semitones).
- PWM: a pulse whose width LFO 1 sweeps slowly (about 0.5 Hz).
- Sync: oscillator 2 heard, a saw a fifth up hard-synced to the silent oscillator 1, its pitch swept down by
  envelope 2 for the tearing sync sound.
- Ring: oscillator 1's triangle ring-modulated by the silent oscillator 2, tuned to an odd interval, with a long decay:
  a bell.
- Drum: one-shot (AHD) noise over a triangle two octaves down whose pitch falls quickly. Play it high for a snare, or
  set oscillator 1 to triangle for a kick.

A template sets the sound up the same way whatever it was like before, including the envelopes' curve.
