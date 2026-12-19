Type for the currently selected oscillator.

Can select from:
 - <string-for name="STRING_FOR_SINE">SINE</string-for>.
 - <string-for name="STRING_FOR_TRIANGLE">TRIANGLE</string-for>.
 - <string-for name="STRING_FOR_SQUARE">SQUARE</string-for>.
 - <string-for name="STRING_FOR_ANALOG_SQUARE">ANALOG_SQUARE</string-for>.
 - <string-for name="STRING_FOR_SAW">SAW</string-for>.
 - <string-for name="STRING_FOR_ANALOG_SAW">ANALOG_SAW</string-for>.
 - <string-for name="STRING_FOR_WAVETABLE">WAVETABLE</string-for>.
   Wavetable oscillators must have a sample loaded with the [file menu](./file_browser.md) to produce sound.
 - <string-for name="STRING_FOR_SAMPLE">SAMPLE</string-for>
   Sample oscillators must have a sample loaded with the [file menu](./file_browser.md) to produce sound. Available only
   if the oscillator type is <string-for name="STRING_FOR_SUBTRACTIVE">SUBTRACTIVE</string-for>.
 - <string-for name="STRING_FOR_INPUT">INPUT</string-for>
   Monitor of the built-in microphone. Available only if nothing is plugged in to mic or line-in inputs and the
   oscillator is in <string-for name="STRING_FOR_SUBTRACTIVE">SUBTRACTIVE</string-for> mode.
 - <string-for name="STRING_FOR_INPUT_LEFT">INPUT_LEFT</string-for>
   Monitor of the left input channel. Available only if something is plugged in to mic or line-in inputs and the
   oscillator is in <string-for name="STRING_FOR_SUBTRACTIVE">SUBTRACTIVE</string-for> mode.
 - <string-for name="STRING_FOR_INPUT_RIGHT">INPUT_RIGHT</string-for>
   Monitor of the right input channel. Available only if something is plugged in to mic or line-in inputs and the
   oscillator is in <string-for name="STRING_FOR_SUBTRACTIVE">SUBTRACTIVE</string-for> mode.
 - <string-for name="STRING_FOR_INPUT_STEREO">INPUT_STEREO</string-for>
   Monitor of both input channels. Available only if something is plugged in to mic or line-in inputs and the
   oscillator is in <string-for name="STRING_FOR_SUBTRACTIVE">SUBTRACTIVE</string-for> mode.

In <string-for name="STRING_FOR_VIRTUAL_ANALOG">COMPLEX</string-for> synth mode three types are offered with
their own controls (see the [complex synth mode documentation](https://delugecommunity.com/features/complex_synth/)):
 - <string-for name="STRING_FOR_SINE">SINE</string-for>. Uses <string-for name="STRING_FOR_COLOUR">COLOUR</string-for>
   and <string-for name="STRING_FOR_SHAPE">SHAPE</string-for>.
 - <string-for name="STRING_FOR_SQUARE">SQUARE</string-for>. Uses <string-for name="STRING_FOR_TIMBRE">TIMBRE</string-for>
   and <string-for name="STRING_FOR_COLOUR">COLOUR</string-for>.
 - <string-for name="STRING_FOR_SAW">SAW</string-for>. Uses <string-for name="STRING_FOR_TIMBRE">TIMBRE</string-for>
   and <string-for name="STRING_FOR_SHAPE">SHAPE</string-for>.

An oscillator set to any other type before the sound was switched to this mode plays as a saw.

In <string-for name="STRING_FOR_SID">SID</string-for> synth mode the SID chip's waves are offered instead (see the
[SID synth mode documentation](https://delugecommunity.com/features/sid_synth/)):
 - <string-for name="STRING_FOR_TRIANGLE">TRIANGLE</string-for>, <string-for name="STRING_FOR_SAW">SAW</string-for> and <string-for name="STRING_FOR_PULSE">PULSE</string-for>. The pulse's width is the
   [pulse width menu](./pulse_width.md).
 - <string-for name="STRING_FOR_NOISE">NOISE</string-for>. The chip's noise, pitched by the note: higher notes are brighter.
 - <string-for name="STRING_FOR_SAW_TRIANGLE">SAW+TRIANGLE</string-for>, <string-for name="STRING_FOR_PULSE_TRIANGLE">PULSE+TRIANGLE</string-for>, <string-for name="STRING_FOR_PULSE_SAW">PULSE+SAW</string-for> and
   <string-for name="STRING_FOR_PULSE_SAW_TRIANGLE">PULSE+SAW+TRI</string-for>. The chip's combined waves, which come out of it as quieter, odder waves
   of their own. Which chip's they are is the [chip menu](./chip.md).
