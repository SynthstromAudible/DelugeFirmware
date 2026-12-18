Controls pulse width by distorting playback of the wave.

In <string-for name="STRING_FOR_VIRTUAL_ANALOG">COMPLEX</string-for> synth mode this menu is the oscillator's <string-for name="STRING_FOR_TIMBRE">TIMBRE</string-for>, from -25 to
+25 with the plain wave at 0. On a <string-for name="STRING_FOR_SQUARE">SQUARE</string-for> it's the pulse width (high
for 5% of the cycle at -25, half at 0, 95% at +25); on a <string-for name="STRING_FOR_SAW">SAW</string-for> it adds a
second jump that moves through the cycle (a drop above 0, a rise below). A <string-for name="STRING_FOR_SINE">SINE</string-for>
doesn't use it, and the menu is hidden. See the [complex synth mode documentation](https://delugecommunity.com/features/complex_synth/).

In <string-for name="STRING_FOR_SID">SID</string-for> synth mode this is the SID chip's pulse width, for the waves with the pulse in them: a square at 0, thinner up
to 50, as in <string-for name="STRING_FOR_SUBTRACTIVE">SUBTRACTIVE</string-for> mode. Patched below 0 the pulse widens
the other way. The menu is hidden for the waves without the pulse.
