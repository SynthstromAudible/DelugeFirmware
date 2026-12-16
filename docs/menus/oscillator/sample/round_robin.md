Each multi sample zone (note range) can have up to 4 samples within it. They can be used for round robins, velocity layers, or cycles. 

<string-for name="STRING_FOR_MODE">MODE</string-for> chooses which sample each new note plays. It
appears once a zone has more than one sample:

* <string-for name="STRING_FOR_CYCLE">CYCLE</string-for> — play the samples in order (1-4, then repeat back to 1)
* <string-for name="STRING_FOR_RANDOM">RANDOM</string-for> — play any of them at random
* <string-for name="STRING_FOR_NO_REPEAT">NO REPEAT</string-for> — play randomly but never the same sample twice in a row
* <string-for name="STRING_FOR_VELOCITY">VELOCITY</string-for> — play according to velocity

Each slot has its own page:

* `FILE` loads a sample into the slot. Slot 1 is the zone's main sample, the same one the oscillator's
  own <string-for name="STRING_FOR_FILE_BROWSER">FILE</string-for> loads. Slots 2-4 are filled in order.
* `STRT` and `END` open the sample marker editor on that slot's start or end marker. Its loop points
  can be edited there too.
* `TRANSPOSE` retunes that slot, in semitones and cents.
* `VMIN` and `VMAX` set the lowest and highest velocity the slot plays for, 1-127. They only appear in
  <string-for name="STRING_FOR_VELOCITY">VELOCITY</string-for> mode. Where several slots' ranges
  overlap, a velocity in the overlap takes turns between them. If there's no matching velocity range slot 1 will play.
* `VOL` lowers that slot's level to even out samples recorded at different levels. 50 is the original volume.

Loading a whole folder into a synth puts samples on the same note into one zone. A sample's note comes from the
root note stored in its file, or from pitch detection if there isn't one - not from its name. If every sample in a
zone has a velocity in its file name - `vel` or `velocity` followed by 1-127, as in `Snare_vel100.wav` - the zone
is set to <string-for name="STRING_FOR_VELOCITY">VELOCITY</string-for> and 1-127 is split between them.

Files that are takes of the same sound share a zone too, whatever note each is on: their names match once take
tags (`rr`, `var`, `vari` or `variation` and a number, as in `Snare_rr1.wav`, `Snare_var2.wav`) and velocity tags
are taken out. The zone is theirs alone: another sample on that note gets a zone of its own next to it. In a kit,
loading a whole folder puts each drum's takes into one row the same way.

Playing a note while a slot's sample editor is open always plays that sample.
