Low-pass filter mode.

Can be one of
  - <string-for string="STRING_FOR_12DB_LADDER"> 12db Ladder </string-for>
  - <string-for string="STRING_FOR_24DB_LADDER"> 24db Ladder </string-for>
  - <string-for string="STRING_FOR_DRIVE"> Drive </string-for>
  - <string-for string="STRING_FOR_LPG"> Lowpass Gate </string-for>: a vactrol low-pass gate, the sound's VCA and a
    12dB low-pass on one control. Its cell is lit by the level the note would play at (the volume, with velocity,
    aftertouch and anything else patched to it, times envelope 1), so a note gets darker as it gets quieter, and the
    cell is quick to light and slow to go dark. Frequency is the brightness with the cell fully lit (about 23 Hz to
    16 kHz in this mode), resonance becomes <string-for string="STRING_FOR_SPEED">Speed</string-for> (how quickly the
    cell goes dark, and how steeply the cutoff closes as it does) and morph
    <string-for string="STRING_FOR_VCA">VCA</string-for> (how much the cell sets the level as well as the cutoff).
    Only in synths and kit rows: a kit's, audio clip's or song's own filter doesn't offer it (a file with it there
    loads as the 12dB ladder). The default in the Complex synth mode.
  - <string-for string="STRING_FOR_SVF_BAND"> SVF Bandpass </string-for>
  - <string-for string="STRING_FOR_SVF_NOTCH"> SVF Notch </string-for>

