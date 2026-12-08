Low-pass gate mode (morph, in the <string-for string="STRING_FOR_LPG">Lowpass Gate</string-for> mode): how much the
gate's cell controls the level as well as the cutoff.

- 0: filter only. The cell sets the cutoff alone, and the level is the sound's ordinary VCA: envelope 1 times the
  volume.
- Turning it up, the cell takes over more of the level, its cutoff falls more steeply as it does, and the filter
  opens a little: a held note keeps its level, but the cell's lag shapes how the level changes.
- 50: the cell sets nearly all of the level, with some filtering left.

In the FM synth mode, whose level is applied before the filters, the gate is a filter only, whatever this is set to.
