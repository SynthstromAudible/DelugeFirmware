<string-for name="STRING_FOR_VIRTUAL_ANALOG">COMPLEX</string-for> synth mode only: what this modulator does to its own oscillator.

Can select from:
 - <string-for name="STRING_FOR_OFF">OFF</string-for>. The oscillator plays on its own.
 - <string-for name="STRING_FOR_FM">FM</string-for>. A sine at the modulator's ratio of the oscillator's pitch phase
   modulates the oscillator.
 - <string-for name="STRING_FOR_SYNC">SYNC</string-for>. Hard sync: the oscillator restarts at the note's pitch and runs
   at the modulator's ratio of it.
 - <string-for name="STRING_FOR_RINGMOD">RINGMOD</string-for>. A sine at the modulator's ratio of the oscillator's pitch
   multiplies the oscillator
 - <string-for name="STRING_FOR_PHASE_DISTORTION">PHASE DIST</string-for>. Phase distortion: smooth bends in the
   oscillator's phase, as many a cycle as the modulator's ratio.

See the [complex synth mode documentation](https://delugecommunity.com/features/complex_synth/).
