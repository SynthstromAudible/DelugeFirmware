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
  - <string-for string="STRING_FOR_SID_6581"> SID 6581 </string-for> and
    <string-for string="STRING_FOR_SID_8580"> SID 8580 </string-for>: the Commodore 64's SID filter, as reSID
    models it, with each chip's cutoff curve. A 12dB state-variable filter whose low-pass, band-pass and high-pass can
    be mixed, as the chip's mode bits mix them.
    - Frequency is the chip's 11-bit cutoff register, run evenly across the knob, and each chip's measured curve
      turns it into the cutoff. The 6581's follows the reSIDfp emulator: about 290 Hz across the bottom sixth,
      never closing fully, then rising to the top of the range unevenly, falling back a little every sixteenth of
      the way, the most half way (11.3 kHz to 10.1 kHz) and a quarter of the way (2.5 kHz to 1.9 kHz). The 8580's
      is nearly straight, from closed to 12.5 kHz. Neither is transparent all the way up. In a kit's, audio clip's or song's own
      filter the knob spans more octaves, so the curve runs from about 7 to 43 and stays at its ends beyond.
    - Resonance is the chip's. The 6581's is mild, Q from 0.707 to 1.707; the 8580's is stronger, Q from 0.707 to
      2.59.
    - The 6581 distorts, as the real chip's filter does, matched to the reSIDfp emulator's model of it: nearly clean
      with the filter wide open, grittier the further it's closed down, and more the louder the sound going into it.
      Turning a SID synth's oscillators down cleans it up. The 8580 stays clean.
    - Morph picks the mix, crossfading between neighbours as it goes: LP at 0, LP+BP, BP, BP+HP, HP, HP+LP (a notch),
      and all three at 50. The chip's band-pass comes out inverted against its low-pass and high-pass, and the mixes
      keep that.
  - <string-for string="STRING_FOR_SVF_BAND"> SVF Bandpass </string-for>
  - <string-for string="STRING_FOR_SVF_NOTCH"> SVF Notch </string-for>

