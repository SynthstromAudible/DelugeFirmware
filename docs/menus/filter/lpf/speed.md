Low-pass gate speed: how quickly the gate's cell goes dark when its light falls (resonance, in the
<string-for string="STRING_FOR_LPG">Lowpass Gate</string-for> mode, which has no resonance).

The cell lights quickly but goes dark slowly, slower the darker it gets, so as a note's envelope falls it drops quickly
at first and then tails off, getting darker as it fades.

- 0: quick (a 50 ms time constant), and the cutoff closes steeply as the cell dims. A strike loses its brightness
  well before its level and makes a percussive pluck.
- 50: slow (500 ms), and the cutoff follows the cell gently so a long tail stays clear as it rings.

With <string-for string="STRING_FOR_VCA">VCA</string-for> above 0 the note rings out after envelope 1 ends.
