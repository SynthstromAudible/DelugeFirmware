Sets the repeat mode for the currently selected sample, if there is one.

Options are:
 - <string-for name="STRING_FOR_CUT>CUT</string-for>: The sample is cut when the note release.
 - <string-for name="STRING_FOR_ONCE>ONCE</string-for>: The sample plays to its END point regardless of note event
   length.
 - <string-for name="STRING_FOR_LOOP>LOOP</string-for>: The sample loops within its specified loop region once playback
   reaches the loop end, if a loop region is configured.
 - <string-for name="STRING_FOR_STRETCH>STRETCH</string-for>: The sample is stretched to match the note event length.
 - <string-for name="STRING_FOR_PINGPONG>PINGPONG</string-for>: Like LOOP, but playback bounces back and forth between
   the loop boundaries instead of jumping back to the loop start. If the sample is reversed, the first pass plays
   backwards, then forwards, and so on. It also bounces when the sample is time-stretched, but only with UNISON NUMBER
   at 1: with more unison voices, it loops like LOOP. With LOOP XFADE on, each turnaround is crossfaded, as long as
   PITCH/SPEED is linked and SPEED is at 0.

Changing this setting will automatically change the PITCH/SPEED setting as well -- enabling pitch/speed linking unless
<string-for name="STRING_FOR_STRETCH>STRETCH</string-for> is selected in which case pitch/speed are unlinked.
