Up to 4 samples for the same sample zone, played in turn each time the zone is triggered. On an
oscillator with several keyboard zones, the note-range picker first asks which zone to edit.

<string-for name="STRING_FOR_MODE">MODE</string-for> chooses which sample each new note plays. It
appears once a zone has more than one sample:

* <string-for name="STRING_FOR_CYCLE">CYCLE</string-for> — play the samples in order, then start again.
* <string-for name="STRING_FOR_RANDOM">RANDOM</string-for> — play any of them at random.
* <string-for name="STRING_FOR_NO_REPEAT">NO REPEAT</string-for> — play at random, but never the same sample twice in a row.
* <string-for name="STRING_FOR_VELOCITY">VELOCITY</string-for> — play a sample whose velocity range covers how hard the note was played.

Each slot has its own page:

* `FILE` loads a sample into the slot. Slot 1 is the zone's main sample, the same one the oscillator's
  own <string-for name="STRING_FOR_FILE_BROWSER">FILE</string-for> loads. Slots 2-4 are filled in order.
* `STRT` and `END` open the sample marker editor on that slot's start or end marker. Its loop points
  can be edited there too.
* `TRANSPOSE` retunes that slot, in semitones and cents.
* `VMIN` and `VMAX` set the lowest and highest velocity the slot plays for, 1-127. They only appear in
  <string-for name="STRING_FOR_VELOCITY">VELOCITY</string-for> mode. Where several slots' ranges
  overlap, a velocity in the overlap takes turns between them, and a velocity no slot covers plays
  slot 1.
* `VOL` lowers that slot's level, to even out samples recorded at different levels. 50 is unchanged.

Loading a whole folder puts samples that land on the same note into one zone. If every one of them has
a velocity in its file name - `vel` followed by 1-127, as in `Kick_C1_vel100.wav` - the zone is set to
<string-for name="STRING_FOR_VELOCITY">VELOCITY</string-for> and 1-127 is split between them.

While a slot's page or its marker editor is open, playing the note plays that slot. SHIFT +
SAVE/DELETE on slot 2-4 clears it.
