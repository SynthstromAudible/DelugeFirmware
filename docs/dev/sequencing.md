# Sequencing: recording notes into a playing clip

This page covers how #5478 changed recording notes into a playing clip. It's in two parts:

- [Bugs before #5478](#bugs-before-5478), each with steps to reproduce it on the device and what happened instead. Bugs
  1, 3, 6, 8, 10 and 11 were found or confirmed on the device. The steps for the others follow what their tests do.
- [Behaviour changed by #5478](#behaviour-changed-by-5478): what recording does differently on purpose.

In #5478, every fix had a test commit before it, in `tests/unit/instruments/note_recording_tests.cpp`, which fails on
the code before the fix. Two commits, which change no behaviour, replace the gotos in the code the fixes change:
`NoteRow::processCurrentPos()`, and the instruments' recording of MIDI note-ons. A third moves the recording of the
notes played just before linear recording into `InstrumentClip::recordEarlyNotes()`.

## Terms

- **Recording** means overdubbing: RECORD, then PLAY, on a clip that already has a note, so playback doesn't start
  linear recording.
- **A row's own length**: holding a row's audition pad and turning ◀▶ gives the row a length of its own, so it loops
  apart from the clip.
- **Play direction**: SHIFT + the PLAY DIRECTION shortcut pad (top row, pad 5) sets the clip's direction: FORWARD,
  REVERSE or PINGPONG.
- **Record quantize** is in SETTINGS > RECORDING > QUANTIZATION. A note's start is placed on the nearest step of that
  setting.

Unless a step says otherwise, use a synth clip one bar long, so 16 columns, with record quantize on.

## Bugs before #5478

### 1. A note recorded into a reversed clip's shorter row lands in the wrong place

Recording placed a note's start where its row was playing, but its end where the clip was playing. Once a row with its
own length drifts apart from the clip, a note recorded in reverse lands at the wrong time, often with a long tail. If
the clip is on the column the row doesn't have, the note lands past the row's end, where it never plays.

1. Put one note on any row except the bottom one, so recording overdubs.
2. Set the play direction to REVERSE.
3. Hold the bottom row's audition pad and turn ◀▶ one click left, so that row is 15 steps long.
4. Press RECORD, then PLAY, and let it run for 2 or 3 loops.
5. Tap the bottom row's audition pad once.

**Expected:** the note plays back at the moment you tapped. **Before #5478:** it plays at another time, often with a
tail across most of the row. If you released the pad with the clip's playhead on column 16, the note never plays.

**Fix:** "Place a recorded note's end where its row plays".

### 2. Doubling a clip with a note past its row's end reads notes it dropped

Doubling a clip (SHIFT + press ◀▶) drops any note at or past a row's end, then went on reading as many notes as the
row had before. A row with a note past its end read past its notes, which the fuzzer found as a crash in
`NoteRow::generateRepeats()`.

Bug 1 is the only known way to put a note past a row's end, so reproduce bug 1 with the release on column 16, then
double the clip. On the device the read doesn't fault, so expect no freeze: the dropped note just isn't there.

**Fix:** "Repeat only the notes doubling keeps". With bug 1 fixed, this is hardening.

### 3. A note recorded in reverse ahead of earlier notes silences them

Record quantize places a press made just before a step on that step, which the playhead is about to reach, and tells
the row to ignore note-ons up to it, so it doesn't play the new note again. Playback counts that step in the direction
the row plays, but recording set it as a position from the loop's start. In reverse, the row then ignored every note
until near the loop's end, and the new note's release was ignored. A press just after a step is placed back on that
step, sets nothing to ignore, and records correctly, so the press has to come just before a step: with record quantize
at 1/16 and 120 BPM, in the last 60 ms or so before the playhead reaches it. A lower tempo widens that window.

1. Set the tempo to around 60 BPM, and the play direction to REVERSE. Leave record quantize at 1/16.
2. Press RECORD, then PLAY.
3. On the first loop, tap a row's audition pad near the loop's end, which plays first in reverse, then twice more a
   few steps apart around the middle.
4. On the next loop, a step or two before the playhead reaches the first of the middle notes, press the same pad just
   before the playhead reaches a step, and hold it for about a step.

**Expected:** all the notes play on the next loops, and the new note lasts as long as it was held. **Before #5478:** the
two middle notes are silent for the rest of that loop, and the new note is a tick long. The row doesn't need a length
of its own.

**Fix:** "Count a recorded note's ignore position in the direction its row plays".

### 4. A note held across another lengthens that note instead

The release ended the nearest note before it, whichever note that was. Held across an older note, the release
lengthened the older note and left the new one a tick long.

1. Press RECORD, then PLAY.
2. On the first loop, tap a row's audition pad at step 5.
3. On the next loop, hold the same pad from step 3 to step 8.

**Expected:** one note from step 3 to step 8. **Before #5478:** a tick-long note at step 3, and step 5's note stretched
to step 8. The same happens in reverse.

**Fix:** "Make a recorded note last as long as its pad was held, replacing what it covers".

### 5. Quantizing moved a note's start but not its end

Record quantize moved the note's start to the nearest step and left its end at the release. A note pressed just before
a step lost those ticks. A tap released before the step it was moved to was left a tick long, which on a synth barely
sounds but still costs a full note-on every loop.

1. Press RECORD, then PLAY.
2. Tap a row's audition pad very briefly, just before a step.

**Expected:** a note at that step, as long as the tap. **Before #5478:** a note one tick long.

**Fix:** same commit as bug 4.

### 6. A note recorded inside a longer note, or on another note's step, is lost

Recording refused a note whose step was already covered by a note. Its release then ended a different note instead,
stretching it.

1. Press RECORD, then PLAY.
2. On the first loop, hold a row's audition pad from step 1 to step 12.
3. On the next loop, tap the same row's pad at step 6.

**Expected:** the tap is recorded. **Before #5478:** nothing is recorded at step 6. This is the silent note reported in
testing: record notes on a row, record a long note over them, then record notes over the long note.

In reverse, a note recorded on the loop's first step inside a note running round the loop's end could also leave the
part kept starting past the row's end.

**Fix:** same commit as bug 4.

### 7. Releasing a pad pressed before recording began stretches another note

A pad pressed during a count-in, before its last 100 ms, isn't recorded. Its release still ended the nearest note
before it, stretching that note to the release.

1. Turn on SETTINGS > RECORDING > COUNT-IN.
2. Put a note on step 3 of a row.
3. Press RECORD, then PLAY. During the count-in, before its last beat, press and hold that row's audition pad.
4. Release the pad at around step 8.

**Expected:** the row's notes are unchanged. **Before #5478:** step 3's note is stretched to step 8.

**Fix:** same commit as bug 4.

### 8. A long note recorded in reverse round the loop's end is silent

A note held in reverse past the loop's start wraps round to the row's end. When playback looked for the next note,
it counted the distance to that note without the wrap, and found it already passed. Stepping back from the row's first
note didn't go round to the last note either.

1. Set the play direction to REVERSE.
2. Press RECORD, then PLAY.
3. Hold a row's audition pad from step 3, as the playhead runs down past step 1 and round to step 14, then release.

**Expected:** on the next loop, the note plays from step 3 down and round to step 14. **Before #5478:** it's silent.

**Fix:** "Start a note wrapping round the row's end when playing in reverse".

### 9. MIDI input and the keyboard view lose a note played over a playing note

Recording from MIDI input (a synth or a kit), or from the keyboard view's synth, ignored a note on a row that was
playing a note. The note wasn't heard or recorded, and the row's note played on.

1. Put a note from step 1 to step 8 on a synth row.
2. Press RECORD, then PLAY.
3. While the playhead is on steps 2–7, play that row's note from a MIDI keyboard or the keyboard view.

**Expected:** you hear your note and it's recorded. **Before #5478:** nothing is heard or recorded.

**Fix:** "Sound a note played over the note its row plays, recording or not". The clip view's audition pads, which
behaved differently, are covered under [Behaviour changed by #5478](#behaviour-changed-by-5478).

### 10. A note held round the loop back to its start isn't a drone

A note held until the playhead came round to its start again had its length wrapped round the loop, leaving a short
note. Linear recording already turns a note still held when it ends into a drone. Overdubbing didn't.

1. Press RECORD, then PLAY.
2. Hold a row's audition pad from step 5 for a whole loop, until the playhead passes step 5 again, then release.

**Expected:** a drone, as long as the row, that keeps sounding after you release. **Before #5478:** a short note.

**Fix:** "Make a note held round the loop to its start while recording a drone".

### 11. A note played just before a count-in ends is lost in a clip with notes

A note played in a count-in's last 100 ms is kept as an early note. Only the linear recording of an empty clip
recorded early notes, at its start, so recording into a clip with notes lost it. A synth's early notes were also
cleared as the count-in ended.

1. Turn on SETTINGS > RECORDING > COUNT-IN.
2. Use a clip with notes.
3. Press RECORD, then PLAY. Press a row's audition pad just before the count-in's last beat ends, and hold it past
   the count-in.

**Expected:** the note is recorded at the clip's start. **Before #5478:** nothing is recorded. An empty clip records it.

**Fix:** "Record the notes played just before a count-in ends in any clip".

### 12. Recording in ping-pong stretches the wrong note

In PINGPONG, the release ended whichever note came before it. A note held within a pass was lengthened from the note
before it or left a tick long. A note held round a turnaround stretched another note. A note held for the row's length
wasn't a drone.

1. Put a note on step 3 of a row, and set the play direction to PINGPONG.
2. Press RECORD, then PLAY.
3. On a forward pass, hold that row's audition pad from step 13 through the turnaround at step 16, and release on the
   way back at around step 14.

**Expected:** see [Ping-pong recording](#ping-pong-recording) below. **Before #5478:** the recorded note isn't the steps
you held through, and another note may be stretched.

**Fix:** "Record a note playing ping-pong over the steps passed while its pad was held".

## Behaviour changed by #5478

The rule behind these changes is that **what plays back should sound like what was played**.

### A recorded note lasts as long as its pad was held

The note starts where record quantize put it, and its end moves by the same number of ticks, so it lasts exactly as long
as the pad was held. Before #5478, the end stayed at the release, so quantizing made a note longer or shorter by up to
half a step (bug 5).

A tap released before the row reaches its quantized start still keeps its held length. The row doesn't play it again
at that step on that loop, because the press already sounded it.

### A recorded note replaces what it covers

While a row's audition pad is held, the row doesn't play its own notes, so you only hear the held note. The recorded
note now overwrites the same way:

- A note that starts inside the recorded note is deleted.
- A note the recorded note starts inside is cut where the recorded note starts, keeping the part played before it.
- A note on the same step is replaced.

Before #5478, the note was refused or another note was stretched (bugs 4 and 6). Undo restores the overwritten notes,
but it undoes the whole recording take with them, not just the overwrite.

### What you play is always heard

A note played on a row that's playing one of its notes now stops the row's note and sounds. This applies whether or not
you're recording, from the clip view's audition pads, MIDI input or the keyboard view. It's a swap, not an extra
note-on. If you're recording, the note is recorded and cuts the row's note.

Before #5478, the clip view's audition pads auditioned silently over a playing note, so as not to cut it off. MIDI input
and the keyboard view ignored the note (bug 9). Shortcut presses still audition silently.

### A note held round the loop becomes a drone

Held while recording until the playhead comes round to its start again, a note becomes a drone: as long as the row,
and the only note in it, since the notes it was held across are overwritten. It keeps sounding after you release, as a
note still held when linear recording ends already does. Quantizing can move the note's start back, so the playhead
can reach it a little sooner than a full loop after the press.

### Notes played just before a count-in ends are recorded in any clip

Every clip that's playing and armed for recording now records them at its start, as the linear recording of an empty
clip already did. They go through the normal recording path, so they also replace what they cover, play in reverse at
the clip's end, and end at their pad's release. A note played earlier in the count-in still isn't recorded: that's
`main`'s design (`kLinearRecordingEarlyFirstNoteAllowance`).

### Ping-pong recording

In PINGPONG, every note plays both ways: forward from its start to its end, then back from its end to its start. A note
from step 15 to step 16 plays 15 to 16 on the way forward, then starts again at 16 on the way back and plays down to 15.

A recorded note therefore covers **every step the playhead passed while the pad was held**:

- **Within one pass:** from the press to the release, as in the other directions.
- **Through a turnaround:** from the press to the turnaround, then on to the release on the way back. A note pressed at
  step 13 going forward and released at step 14 on the way back covers steps 13–16.
- **Back past the press:** if the playhead comes back past where you pressed, the note's other end moves there too, and
  the note covers what you held through. Pressed at step 15 and released at step 13 on the way back, the note covers
  steps 13–16 and replaces a note on step 14. Going forward it then starts at step 13, earlier than the press, but the
  way back matches what you played.
- **For the row's length or longer:** a drone, as in the other directions. That's the only way a hold can cross both
  turnarounds.

It replaces the notes in those steps and cuts any note running into them back to outside them, as in the other
directions.

**Both ends are quantized.** In forward and reverse, only the end where a note starts sounding is placed on a step.
In ping-pong each end starts the note on one of the passes, so with record quantize on, the release end also rounds to
the nearest step, and the note is at least a step long. The note then starts on a step both ways. Its length is
rounded to whole steps, so it can be up to half a step longer or shorter than you held it. With record quantize off,
neither end moves.

A press over a note the row is playing sounds instead of it on either pass, as in the other directions.
