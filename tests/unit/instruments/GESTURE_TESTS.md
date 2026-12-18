# Gesture tests: finding freezes, crashes and broken state by random user gestures

The gesture tests drive the firmware, built on the host (`../firmware`), through its pads, buttons and encoders as a
user does, given where the device's drivers give them and with time passing between them: seeded random sequences of
gestures, with checks after every gesture. They find gestures which freeze the
firmware (`FREEZE_WITH_ERROR()`), crash it, or leave its state broken in a way that would freeze or misbehave later. A
failing sequence is shrunk to the fewest gestures which fail the same way, which is usually a reproduction to try on a
device.

The tests cover the automation editor (a clip's, and the arranger's on the song's parameters), the clip view, the
arranger, the session view (rows and grid) and the menus opened over them (the sound editor and what it opens, e.g.
renaming a drum) now. The engine knows no view, so other views (performance view, the keyboard view) and other kinds of
edit (sequencing notes, note parameter locks) are added as gestures, views and scenarios without changing it
("Extending").

Where things stand, and what to pick up next, is in "Status" at the end.

## Files

All under `tests/unit/instruments/`:

| File | What |
| --- | --- |
| `gestures.h` | The engine: `Gesture`, `ViewGestures`, `Check`, `Sequence`, and the options |
| `gesture_tests.cpp` | Each view's gestures, the gestures of any view, the scenarios, and `GestureTests.RandomGesturesKeepEveryCheck` |
| `panel.h`, `panel.cpp` | The panel the gestures are made on: pads, buttons and encoders given to the firmware as the device gives them, the time between them, and the log of them as a UI script ("Physical inputs") |
| `freeze_tests.cpp` | `FreezeTests`: one test per open finding, of what should happen instead, ignored until fixed |
| `controls.h` | The freeze tests' gestures: the automation editor's long press, length, shift and copy, the clip view's pads |
| `automation_view.h` | The buttons, pads and encoders as the unit tests press them, `ParamEditor` (the editor on one parameter) and `Playback` |
| `gestures.py` | Searches seeds, summarizes failures, replays and shrinks a sequence |
| `gesture_fuzzer.cpp` | The same sequences, with libFuzzer making the choices: coverage-guided ([FUZZING.md](FUZZING.md)) |

## Quick start

The tests build `-m32` on Linux, as CI does (`.github/workflows/tests.yml`):

```sh
sudo apt-get install -y gcc-14 g++-14 gcc-14-multilib g++-14-multilib ninja-build
CC=gcc-14 CXX=g++-14 cmake -B build -S tests -G Ninja
cmake --build build --target InstrumentTests

build/unit/instruments/InstrumentTests -g GestureTests        # the default seeds, as CI runs them (~8 s)
tests/unit/instruments/gestures.py search 1 50000 -j 8        # a search: failures to gestures-search/
tests/unit/instruments/gestures.py summary gestures-search     # the failures again, grouped
tests/unit/instruments/gestures.py shrink gestures-search/gestures-240.txt > repro.txt
tests/unit/instruments/gestures.py replay repro.txt            # each gesture, the state before it, and the failure
```

On a machine which can't run i386 Linux binaries (e.g. an Apple Silicon Mac), build and run in an i386 or amd64 Linux
VM. If the binary has to run under an emulator, give it to `gestures.py --runner "qemu-i386 -L /usr/i686-linux-gnu"`.

To see where it fails: `gdb --args build/unit/instruments/InstrumentTests -t GestureTests.RandomGesturesKeepEveryCheck`
with `DELUGE_GESTURES_REPLAY=repro.txt` set, `break freezeWithError` for a freeze, or just `run` for a crash.

## How it works

### A sequence

A sequence is text, a gesture a line, so it can be saved, replayed, shrunk and attached to an issue:

```text
setup automation 0 192 0 1 0
toggleClipView
cvRowLength 3 1
double
cvTurnOnNote 1 3 -3
```

The first line is the setup: a scenario's name and arguments. Each line after it is a gesture's name and up to four
arguments. `noop` is a gesture which couldn't be made when it was generated; it's kept, as the time between gestures
still passes.

### The engine (`gestures.h`)

- **`Gesture`**: a name, how many arguments, a weight (how often it's chosen; 0 makes it only when replayed), `choose`
  (picks its arguments, or says it can't be made now), and `make` (the presses, turns and waits, on the panel).
- **`ViewGestures`**: a view's gestures, and `showing()`, whether the view shows. A gesture of a view is generated, and
  made, only while that view shows, so a sequence, shrunk or not, keeps to what a user could do. The view is read
  before every gesture, as gestures can change it: an undo goes back to the view its edit was made in.
- **Gestures of any view** (`Sequence::addAnywhere`): undo and redo, play, record, doubling, and the buttons which
  change view.
- **`Check`**: after every gesture, says what's wrong, if anything, which fails the test with the gesture's line.
- **`Sequence`**: holds the above, generates a line from the gestures available now, and makes a line.

### Scenarios (`gesture_tests.cpp`)

A scenario builds the world a sequence starts from and adds the gestures and checks it needs. The setup line names it;
`kScenarios` lists them, each with a random setup for generated sequences. There are two now:

- **`automation LANE LENGTH SHIFT NUDGE CLEAR`**: one parameter's automation, edited in the automation editor and the
  clip view, during playback and recording. Lanes: 0 synth LPF, 1 synth route (LFO1 to pan), 2 kit row LPF, 3 kit LPF
  (affect entire), 4 MIDI CC 74, 5 the arrangement's LPF, 6 audio clip LPF, 7 synth depth route, 8 kit row route
  (velocity to volume), 9 synth expression X, 10 CV clip expression Y, 11 kit row depth route. `LENGTH` is the clip's
  length in ticks; `SHIFT`, `NUDGE` and `CLEAR` are the clip view's automation settings. The song's other clips are
  muted, so play plays the clip alone (or, for lane 5, the arrangement when the view shown asks for it). It checks that
  the parameter's automation nodes run strictly up its loop from 0 to before its length.
- **`arranger ZOOM SYNTH KIT AUDIO`**: the arranger, `ZOOM` ticks a column, with an instance of each output's clip
  starting at the column `SYNTH`, `KIT` or `AUDIO`, or none for -1. Its pads make, delete, resize, drag and clone
  instances, insert and delete time, scroll, zoom, mute and audition; the song button moves between the arranger, the
  session and the clip view; the clip button opens the arranger's automation view (`arAutomation`), whose editor
  gestures then act on the song's parameters, with or without a current clip; play plays the arrangement from the
  arranger and the session's clips from the session view. In the session view, in either layout, its pads launch,
  select, copy and make clips, alone or with another held, a held clip is deleted with save, and its encoders scroll
  and change the layout. It checks each output's instances run in order up the arrangement without overlapping, each
  at least a tick long and of a clip of the song's on that output; that each of the song's clips is in its lists once,
  on one of its outputs, the current clip among them; and that the song's parameters' automation nodes run strictly up
  the arrangement.

### Physical inputs (`panel.h`)

A gesture is made of the panel's inputs, given to the firmware where the device's drivers give them:

- **Pads** go to `MatrixDriver::padAction()` at the velocity the device sends (`USE_DEFAULT_VELOCITY`), so the
  firmware's record of which pads are held (`isPadPressed()`) is kept, as `deluge.cpp`'s `sendPadOrButton()` does.
- **Buttons** go to `Buttons::buttonAction()`; a gold knob's press is its button (`MOD_ENCODER_0`, `_1`), and a knob
  mode is chosen with its mod button (`cvKnobMode`).
- **Encoders** are turned by adding to their counts, as their interrupt does, and the firmware reads the turn in
  `interpretEncoders()`, which sends it where the device does (e.g. the select encoder with the clip button held changes
  the pads' refresh rate). A detented encoder turns a click at a time; a gold knob by edges, at once, so a knob left
  at a parameter's middle spends its first edge there (`ContinuousEncoder::take()`).
- **Time** passes between inputs, a millisecond at a time: the UI timers run as they fall due
  (`UITimerManager::routine()`: the grid's animations, the automation editor's refresh, blinking, the graphics
  routine), and while playback is on, its ticks are actioned and the playing clips' parameters interpolated, as the
  audio engine does. A gesture waits for the grid's animations to end, as a person does (`panel::settle()`); a held
  pad is held for 100 ms where it must count as held (`kEditPadHoldTime`), and 550 ms where it must be past a short
  press.

Every input is written as a line of a UI script, in the format the `next` branch's UI scripts use (`tools/ui_flows.py`
there): the milliseconds since the sequence began, then `pad X Y down|up`, `button NAME down|up` or
`encoder NAME +N|-N`, with that branch's names (`Shift`, `Clip`, `Session`, `XEnc`, `ModEnc0`, `Mod3`, `Horizontal`,
`GoldLower`, and so on). `DELUGE_GESTURES_SCRIPT=FILE`, or `gestures.py replay FILE --script OUT`, writes a sequence's
script, its setup line as a `#` comment first; a trace prints each gesture's inputs under it. A script is what to try
on a device, press for press, and the start of porting a sequence to another firmware.

### Time between gestures

`DELUGE_GESTURES_GAP_TICKS` ticks' time (default 2, 100 ms at the tests' tempo) pass after every gesture, and
`DELUGE_GESTURES_INPUT_MS` (default 20) after each of a gesture's inputs, as a person's presses come tens of
milliseconds apart: what a search finds is then within a person's reach. Playback, if it's on, goes on meanwhile. With
0 for both, gestures and their inputs come back to back, which finds races within a tick that no person could hit
(e.g. finding 2 below). `advance N` waits N milliseconds more. Inputs the firmware is given while it waits for input
(`inOrder()`) take no time.

## Options

The test reads these from the environment; `gestures.py` sets them from its flags.

| Variable | `gestures.py` | Default | What |
| --- | --- | --- | --- |
| `DELUGE_GESTURES_SEED`, `_COUNT` | `search FIRST LAST` | 1, 200 | The seeds. The default seeds all pass, as CI runs them |
| `DELUGE_GESTURES_STEPS` | `--steps` | 150 (`gestures.py`: 300) | Gestures a sequence has |
| `DELUGE_GESTURES_GAP_TICKS` | `--gap-ticks` | 2 | Time between gestures, in ticks; 0 for back to back |
| `DELUGE_GESTURES_INPUT_MS` | `--input-ms` | 20 | Time after each of a gesture's inputs, in milliseconds |
| `DELUGE_GESTURES_CHECK` | `--no-checks` | 1 | 0 skips the checks: only freezes and crashes fail |
| `DELUGE_GESTURES_TRACE` | `replay --trace` | 0 | 1 prints each gesture and its inputs; 2 also the state before it |
| `DELUGE_GESTURES_DUMP` | (search) | | A file each sequence is written to as it's made |
| `DELUGE_GESTURES_REPLAY` | `replay`, `shrink` | | A file to replay instead of generating sequences |
| `DELUGE_GESTURES_SCRIPT` | `replay --script` | | A file each sequence's inputs are written to, as a UI script |

Replay and shrink a sequence with the options it was found with: the gaps change what it does.

## From a failure to a fix

1. **Search.** `gestures.py search FIRST LAST -j JOBS`. Each process runs 200 seeds, so what one sequence leaves behind
   reaches few others. A freeze or crash ends its process; the search goes on from the next seed. Each failure's seed
   is run again on its own, and its gestures written to `gestures-SEED.txt`.
2. **Read the summary.** Failures on their own come first: replay and shrink those. Failures only after other seeds in
   the same process point at the harness (state left by an earlier sequence) until shown otherwise.
3. **Shrink.** `gestures.py shrink FILE` keeps removing gestures while the sequence fails the same way (the same freeze
   code, check or signal), usually to a handful.
4. **Replay with a trace.** `gestures.py replay FILE` prints the state before each gesture: the view, playback, the
   clip's length, the parameter shown and its nodes, then the gesture's inputs. `--script OUT` writes the inputs alone,
   with their times, to try on a device.
5. **Decide whether a device can reach it.**
   - **Harness or device?** A gesture must be one a user can make in the view showing. Read its inputs in the trace
     (or the script), and the trace's view.
   - **Timing.** If it needs `--gap-ticks 0`, no person can hit it. Say so in the issue.
   - **Which builds stop.** `iiii` and other `ALPHA_OR_BETA_VERSION` checks stop development builds. Sequentiality
     checks (E378, E433 and others) stop builds without `NDEBUG` only, so not release builds, where the broken state
     goes on silently. `FREEZE_WITH_ERROR()` outside both stops every build.
   - **Crashes.** A segfault on the host is often a bad read or write which on the device shows wrong values,
     corrupts memory, or hangs. A division by zero (signal 8) gives a wrong value on the device.
   - **Reads near address 0.** The device reads zeros from near address 0 without faulting, so a null clip read there
     doesn't stop it, and the crash a user sees comes later, often at a call through the null object. To see where,
     replay with address 0 readable: in a Linux VM, `sudo sysctl -w vm.mmap_min_addr=0`, then map a read-only page
     there before the replay starts (`mmap(nullptr, 65536, PROT_READ, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)`,
     a few lines at the top of the gesture test while you look; don't commit it). That's how issue #5469's crash, on
     a horizontal encoder turn after the clip press had already read the null clip, was found. Put the sysctl back
     afterwards.
6. **Write a test** of what should happen instead, named for it, in the view's tests if the fix comes with it, or in
   `freeze_tests.cpp` as an `IGNORE_TEST` until it's fixed, with the cause in its comment. Add it to "Findings".
7. **Fix**, then make the test a `TEST`. Raise the default seed count if the failure was what limited it.

## Extending

The engine stays as it is; new coverage is new gestures, views, scenarios and checks in `gesture_tests.cpp` (or a new
file of gestures alongside it).

- **A gesture** of a view already covered: add it to the view's list with a unique name, arity, weight, `choose` and
  `make`. Make it on the panel, as the user does (`panel::pad()`, `panel::button()`, `panel::turn()`, `holding()` a
  button or `holdingPad()` while others are worked, and `panel::wait()` where a press must be held), never by calling
  a view, and let animations end (`panel::settle()`). Return false from `choose` when a user couldn't make it now.
- **A view**: a function returning its `ViewGestures`, whose `showing()` says the view is the root UI and nothing is
  opened over it (`showing()` in `gesture_tests.cpp`), and gestures in `anywhere()` for the buttons which reach it and
  leave it. Then a scenario offers it. What's opened over a view (`getCurrentUI()` isn't the root) is the `menus()`
  view's: its gestures go to whatever is in front, as the pads, buttons and encoders do on the device.
- **A scenario**: a class deriving from `Scenario` which builds the world from its setup arguments, adds views, gestures
  of any view and checks, and puts everything back in its destructor; and its line in `kScenarios` with a random setup.
  A new scenario changes which setup every seed after it makes, so check the default seeds still pass.
- **A check**: a function returning what's wrong, empty if nothing. Make it cheap: it runs after every gesture.

Gestures and checks change what every seed does: after changing them, run a search over the default seeds' range
(`search 1 200`) and keep CI's default to seeds which pass.

### What other views and edits need

| To cover | Views and gestures | Checks | The harness needs |
| --- | --- | --- | --- |
| Sequencing notes, note parameter locks | The clip view's note pads, held notes with gold knobs (locks), the note editor, row nudge and length; the keyboard view; audition pads, MIDI input and the keyboard while recording, forward, reversed and pingpong, with rows of their own length | A row's notes in order, within its length, not overlapping; a lock's value where it's set; undo then redo restores the notes; a recorded note as long as it was held, starting once a loop | Nothing new: the clip view already shows. A scenario on a synth or kit clip with notes. `note_recording_tests.cpp` has the recording cases to start from |
| Arranger sequencing, further | The arranger scenario's gestures, with notes in the clips and recording into the arrangement | As the arranger scenario checks, and the notes played where the instances are | Notes in the scenario's clips |
| Session grid and rows | Launching and stopping clips, making, copying and deleting clips and sections | Each clip in the song's lists once; the active clips and the playing ones agree | Nothing new: play plays the session's active clips, and their launches fall due as time passes |
| Performance view | Its pads, held and latched, and its gold knobs | Values back where they were when a held pad is released | The view's layout set up in the scenario |

Undo and redo are gestures of any view, so every scenario exercises them. A check comparing the state before an
action with the state after undo then redo would catch much across all of the above.

## Findings

Found by these tests and the earlier freeze search. Open ones have an ignored test in `freeze_tests.cpp`, or their
shrunk sequence until one is written. Fixed ones give the test that covers them, and the pull request the fix went to
upstream in (on this branch already).

| # | What | Builds which stop | Status |
| --- | --- | --- | --- |
| 1 | E433: a gold knob turned on a held note of a row longer than its clip writes a region longer than the clip's automation loop (`AutoParam::setValueForRegion()` limits where a region starts, not its length) | Without `NDEBUG` only (confirmed on the device); release builds keep out-of-order nodes | Fixed in #5485: `AutomationRegionTests.AKnobTurnedOnANoteOfARowLongerThanItsClipAutomatesTheWholeClip` (named `...SetsTheWholeClip` until #5499 made the whole loop's edit set automation rather than the clip value). `AutoParam::setValueForRegion()` takes a region as long as the loop or longer for the whole loop. Seeds 448, 750, 886, 1188 and 1196 pass. Shrunk: `toggleClipView`, `cvRowLength 3 1`, `double`, `cvTurnOnNote 1 3 -3` |
| 2 | `iiii`: a gold knob recorded within a tick of shortening a playing clip past its playhead (`Clip::getLivePos()` is past the new end until the next tick) | Development builds | Open: `AKnobRecordedJustAfterAPlayingClipIsShortenedPastThePlayheadRecordsWithinTheClip`. Needs `--gap-ticks 0`: out of a person's reach |
| 3 | `iiii`: automation pasted on a page past the clip's end | Development builds | Fixed in #5425: the paste is refused with "Can't paste automation" (`AutomationViewTests.PastingOnAPagePastTheClipsEndPastesNothing`) |
| 4 | Division by zero shortening a clip whose automation was shifted (`AutoParam::trimToLength()` interpolates between nodes no distance apart) | None; a wrong value at the clip's start on the device | Fixed on branch `Fix-automation-divisions-by-zero` (not yet in a pull request): `AutomationViewTests.ShorteningAClipWhoseAutomationWasShiftedKeepsItsValueAtTheStart`. The trim reads the value at the clip's start in the length the automation played in, which the length changes pass it. Seed 249 passes too |
| 5 | E369: undoing a drum's stutter rate turned in the clip view | Every build | Fixed in #5425 (`InstrumentInputTests.ADrumsStutterRateTurnIsUndoneAndRedone`) |
| 6 | Out-of-bounds read: AFFECT ENTIRE pressed with a drum's route shown in the automation editor (any route, a depth route or not). Turning Affect Entire on, the gold knobs' indicators look the route up in the kit's own parameters (`Kit::getModelStackWithParam()` ignores the kind), and read them at the route's id, a negative index far before their start | Froze a Debug build on the device with no code, with an FM drum's route from velocity to its second envelope's decay | Fixed in #5486: `AutomationViewTests.AffectEntirePressedOnADrumsRouteOpensTheKitsOverview`. With Affect Entire, `Kit::getModelStackWithParam()` finds only the kit's own parameters. The `affectEntire` gesture is generated again |
| 7 | Segfault in `NoteRow::generateRepeats()` doubling a clip after an audition pad was released while recording. `InstrumentClip::recordNoteOff()` gave the row the clip's live position, not the row's own, so in a clip playing in reverse with a row shorter than it, the note landed past the row's end; doubling then read notes it had dropped | Not known; on the device the misplaced note never plays and doubling reads out of bounds | Fixed (confirmed on the device): `NoteRecordingTests.ANoteRecordedInAReversedClipGoesWhereItsShorterRowPlays`, `...ANoteRecordedInAReversedClipsLastColumnIsRepeatedByDoubling` and `...DoublingDropsANotePastItsRowsEnd`. On `main` since #5478, with the other recording fixes found on the device while testing it (`docs/dev/sequencing.md`) |
| 8 | A kit's drum menu edits the kit: a pad pressed in the clip view with AFFECT ENTIRE on leaves the sound editor set for the kit (`SoundEditor::potentialShortcutPadAction()` sets `setupKitGlobalFXMenu`), and turning AFFECT ENTIRE off doesn't clear it, so SELECT, in the clip view or the automation editor, opens the drum's menu on the kit's parameters and no sound; its master menu then calls a null sound | Every build: E411 entering MASTER, with horizontal menus on (confirmed on the device) | Fixed in #5464: SELECT sets it from AFFECT ENTIRE (`SoundEditor::potentiallySetupKitAffectEntire()`; `InstrumentInputTests.ADrumsMenuOpenedAfterAffectEntireIsTurnedOffEditsTheDrum` and `...InTheAutomationEditor...`) |
| 9 | E411, or E339 on the device: undo or redo from the arranger's automation view. `ActionLogger::revertAction()` took that view for a clip's automation view: an arranger edit went to the current clip's view with the automation view still set for the arranger, and with no current clip it read the clip through null | Every build (E339 confirmed on the device) | Fixed in #5470: `AutomationViewTests.AnArrangerEditUndoneAndRedoneInTheArrangementsEditorGoesBackToTheArranger` and `...AnEditInTheArrangementsEditorUndoneFromTheArrangerGoesBackToIt` |
| 10 | Issue #5469: the arranger's automation view with no current clip (e.g. once the clip last entered is deleted) reads the current clip: the clip press reads its type, and on the device, where that read doesn't fault, a horizontal encoder turn then crashes in `ClipView::horizontalEncoderAction()`. Shift and the horizontal encoder there also changed the length of the clip last entered | Every build (confirmed on the device, as #5469 describes) | Fixed in #5470: `AutomationViewTests.TheArrangementsEditorWorksWithNoClipEntered`, `...ShiftAndTheHorizontalEncoderLeaveTheClipLastEnteredAlone`, and seven more for each action with no clip entered |
| 11 | E411, E410, or a crash: a gold knob turned after a clip is deleted mid-zoom. In the grid layout, a clip's pad tapped stays marked as held until the zoom into the clip ends, so SAVE pressed during the zoom (about 0.2 s) deletes the clip being entered, and the gold knobs still edit it, a use after free. The rows layout ends the press first | Every build in the tests; on the device, needs SAVE within the zoom | Fixed in #5471: `InstrumentInputTests.TheSaveButtonLeavesAClipTheGridIsEntering` (`gridTransitionToViewForClip()` ends the grid's presses before the zoom) |
| 12 | Segfault: a pad pressed in an audio clip's view reads the current clip as an instrument clip (`SoundEditor::shouldEditKitAffectEntire()` reads `affectEntire` before checking for a kit) | None seen; reads near address 0 on the device | Fixed in #5464, with finding 8: `shouldEditKitAffectEntire()` reads `affectEntire` only for a kit |
| 13 | Segfault: SELECT opening the song's menu in the song view or the arranger with no current clip. Deciding from AFFECT ENTIRE whether a kit's menu is the kit's or a drum's (finding 8's fix) asked the current clip | Reads near address 0 on the device | Fixed in #5464: `InstrumentInputTests.TheSongsMenuOpensInTheSongViewWithNoClipEntered` and `...InTheArrangerWithNoClipEntered` |
| 14 | A CV clip's channel turned (SELECT in its clip view, or its pad held and turned in the song view's rows layout) when no other channel is free moves the clip to another CV track and leaves its arranger instances on the old one. `View::navigateThroughPresetsForInstrumentClip()` checked the channel it tried last for BOTH, not the clip's own | Every build: instances misplaced, no freeze seen | Fixed on branch `Fix-cv-channel-change-moving-a-clip` (not yet in a pull request): `OutputChannelTests.ACvClipInTheArrangementStaysOnItsTrackWhenNoChannelIsFree` and `...TurnedInTheSessionViewStaysOnItsTrackWhenNoChannelIsFree`. Not on this branch |
| 15 | Division by zero: automation shifted (`shiftAuto`) in the arranger's automation view with an empty arrangement. `AutoParam::shiftHorizontally()` takes the shift modulo the arrangement's length, 0 | None; the device's divide returns, and with no length no node is shifted | Fixed on branch `Fix-automation-divisions-by-zero`, with finding 4: `AutomationViewTests.ShiftingTheSongsAutomationWithNothingArrangedLeavesIt` |
| 16 | E441: the song's automation pasted in the arranger's automation view leaves a node at 2147483646, the arrangement's last tick (the song's loop has no end, `Song::getLoopLength()`). Inserting time in the arranger (shift and the horizontal encoder) then moves that node past the largest position, where it wraps to a negative one, and the next edit of the parameter in the arranger's automation editor finds its nodes out of order | Without `NDEBUG` only (confirmed in delugemu); release builds keep the node out of order, and the editor shows a stray value at the arrangement's start until the next edit | Fixed in #5484: `AutomationViewTests.TheSongsAutomationPastedAtTheStartMovesWithTimeInsertedInTheArranger`. `AutoParam::paste()` adds no node before a paste at the song's start, where nothing plays before it. Seeds 237, 1409, 2598 and 2743 pass, as does the sequence shrunk from seed 2743 (20 gestures, ending `paste`, three taps, `zoom 1`, `song`, `arTime 1`) |
| 17 | E411: a synth clip's automation editor left on a patched parameter, then the clip changed to CV (its pad held and CV pressed in the song view) and entered: the automation view opens on the synth's parameter, which `MelodicInstrument::getModelStackWithParam()` looks up in the CV clip's patched parameters, which it hasn't (`ParamManager::getPatchedParamSetSummary()`) | Every build (reproduced in delugemu on a release build) | Fixed in #5486: `AutomationViewTests.AClipChangedToAnotherOutputTypeInTheSongViewOpensItsAutomationOverview`. `InstrumentClip::changeInstrument()` clears the clip's automation selection when its output type changes. The test also covers a change to MIDI, where the editor opened a CC numbered as the synth's parameter. Found by seed 1893 once the `affectEntire` gesture was generated; shrunk: `setup arranger 48 8 7 4`, `song`, `svTap 1 7`, `toggleClipView`, `song`, `toggleClipView`, `tap 3 5`, `song`, `svCreate 12 7 3`, `svTap 4 7` |
| 18 | `iiii` or E428: a clip the arrangement isn't playing left active, with nothing moving it on. An instance taken from under the arrangement's playhead, its making undone (`ConsequenceClipInstanceExistence::revert()`, then `Arrangement::reversionDone()`) or the instance deleted (`Arrangement::rowEdited()`), left its clip active, where the instance's end takes it out (`Arrangement::doTickForward()`); an instance made under the playhead on a track muted in the arrangement made its clip active (`rowEdited()`), though the arrangement plays nothing of the track. The clip's position is then counted on from the arrangement's last event, so a gold knob turned on it while recording, once that event is further back than the clip's length, records past the clip's end (`AutoParam::homogenizeRegion()`) | All but release builds (confirmed on the device); release builds keep a node past the clip's end | Fixed on this branch, not yet in a pull request: `AutomationViewTests.AClipTheArrangementIsntPlayingRecordsNoAutomation`. `Arrangement::rowEdited()` takes a clip whose instance under the playhead goes out of playback, and resumes an instance made there only on a track the arrangement plays; `Arrangement::reversionDone()` takes out a track's clip with no instance under the playhead. Seed 3029 passes. Found by seed 3029 (by the muted track); on the device: RECORD and PLAY in the arranger of a new song, a pad tapped on the synth's row under the playhead, BACK before the instance ends, the clip entered, and a gold knob turned some seconds later |

CI's default seeds stop at 200.

## Harness pitfalls

- **One process, many seeds.** Sequences share the process, so anything a sequence leaves set (a device setting, the
  clip view's or the automation view's copied automation, a UI open, a view's memory of the last pad pressed) reaches
  the next. A scenario's destructor puts back what it changed, and its setup what a view keeps across songs (the
  arranger's last instance pressed, which a new instance's clip follows); `panel::begin()` and `panel::end()` let go
  of what's held and leave no UI timer due. The leak check at each test's end counts memory left allocated.
- **Undo changes the view.** Read the root UI, never remember it.
- **The firmware waits for input** in a few places (`yield()`), e.g. the grid for a new clip's type: a gesture makes
  its presses through `inOrder()`, which gives those after a wait while it waits, and back if the wait goes on, as
  the device's scheduler handles input meanwhile.
- **What's opened over a view** (a menu, the rename screen) takes the pads and buttons: a view's gestures are made
  only while nothing is over it, and the scenarios back out of anything open before taking their world down.
- **Kept, not leaked.** What the firmware makes once and keeps (the DX7 engine) is made at start-up, and what it keeps
  but clears or replaces (the patch cable menu's list, the rename screens' text) is released by the leak check, so
  none counts as a test's leak.
- **`printf`** binds to the firmware's own, which doesn't link (`putchar_`): use `snprintf` and `std::fputs`.
- **Names.** `ClipView` and other firmware class names are taken: a helper of that name is ambiguous.
- **Gold knob modes.** The synth's default mode is LPF, a per-voice parameter: with a note held, a turn locks it on the
  note rather than automating the note's region. Mode 3 (delay) automates the region.
- **Time.** Every input takes time, during which the UI timers run and playback goes on: an input given at once
  where the firmware is mid-way through another (`inOrder()`) takes none (`panel::NoGaps`). Once a sequence has ended
  (`panel::end()`), no time passes: a scenario's destructor backs out of menus and stops playback at once, and
  `finishAnimations()` ends an animation there.
- **Audio recording** reaches the sample recorder, which isn't built: the tests don't record on audio clips.
- **The clip button** from an editor opened directly (`ParamEditor`) goes to the clip view and back to the automation
  overview, not the editor; the automation scenario taps the parameter's pad to open it again.
- **Song-wide undo history.** Deleting a clip in the session view or a kit row clears the undo history.

## Status

As of 18 December 2026.

### What this branch holds

`test/fuzzer` is upstream's `main`, which has #5425's parameter layers, #5478's recording fixes (finding 7 among
them, and the bugs `docs/dev/sequencing.md` describes), #5465's arranger fixes, which the first gesture searches found,
and the fixes of #5470 (findings 9 and 10), #5471 (11), #5484 (16) and #5485 (1), with, in this order:

1. the gesture tests and the fuzzers;
2. #5464, a drum's menu after AFFECT ENTIRE (finding 8) and the song's menu with no clip entered (13);
3. the session view's and the arranger's automation view's gestures, which the default seeds pass only with the fixes
   above;
4. `Fix-automation-divisions-by-zero`, not yet a pull request: shortening a clip whose shifted automation starts after
   its start (finding 4), and shifting the song's automation with nothing arranged (15);
5. the gestures made on the panel's inputs, with time passing, and the check of the song's automation nodes;
6. findings 16 and 1 marked fixed, and finding 1's ignored test dropped from `FreezeTests`;
7. #5486's tests and fixes: finding 6, AFFECT ENTIRE pressed with a drum's route shown; finding 17, a clip changed to
   another output type in the song view; and hardening, a parameter's lookup finding nothing outside its output's
   parameters, and AFFECT ENTIRE resetting the automation editor's selection before it changes the clip's context.
   After finding 6's fix, the Trio and Grain mod FX are given back to the allocator by name, which the leak check
   needs once the search reaches Grain (see "Harness problems to fix"), and the gesture search generates the
   `affectEntire` gesture again;
8. finding 18's test and fix, not yet a pull request: a clip the arrangement isn't playing left active;
9. #5499: a held note's knob, for a parameter the note can't lock or a MIDI or CV clip's CC, automates the held notes,
   from the first one's start to the last one's end (a blurred pad's leftmost to its rightmost), written as the
   automation view's pad writes its step (`ParamCollection::setStepValue()`). It edited the region up to the next note
   in the row, so a note alone in its row set the parameter for the whole clip. The region follows a lengthened or
   nudged note, a nudged blurred pad keeping its other notes, and wraps round the loop's end with a note which does.
   Any region edit covering the whole loop now sets automation, one node holding the value, rather than the clip
   value, so a route written to zero over it stays; a note placed alone in its row still clears its expression. The
   clip view's gold knobs' indicators show the values playing when playback starts, and the clip values when it
   stops, which nothing playing showed them before.

Each fix is a test commit then a fix commit, so each test fails on the commit before its fix. When one of the pull
requests merges, rebase this branch onto `main`, dropping its commits.

### Open, most important first

1. **Finding 2 (`iiii`).** Needs a knob turned within a tick of shortening the clip: out of a person's reach.

Not bugs, but worth knowing:

- **A count-in** takes a note pressed in its last 100 ms (`kLinearRecordingEarlyFirstNoteAllowance`), recorded at the
  clip's start; a note pressed earlier isn't recorded. That's `main`'s design.

### Harness problems to fix

These fail fuzzer inputs without a device bug behind them:

- **Leaks that aren't.** Stem export keeps a file name in a global between tests, which the leak check reports.
  Release the stem export's name after each test. (The Trio and Grain mod FX were freed with `delete`, which the tests'
  allocator never saw; they're now given back to the allocator by name.)
- **Waits that never end.** The menu gestures can start a drum's stem export, which waits for the SD card. The menu
  walker should skip stem export.
- **Undefined behaviour under UBSan.** `GestureTests.RandomGesturesKeepEveryCheck`, built with `-DTESTS_UBSAN=ON`,
  stops in `song.cpp`'s preset navigation (`Song::navigateThroughPresetsForInstrument()`, at
  `removeWorkingAnimationAndGetOut`), which casts the display to `OLED` whenever `display->haveOLED()`. On the device
  it is one; the tests' display says it's an OLED without being one. CI runs no UBSan build of this branch, so only a
  local one shows it. Give `Display` the two calls the cast is for (`consoleTimerEvent()`,
  `removeWorkingAnimation()`), or make the tests' display an `OLED`.

A lead, not yet a finding: before the scenarios reset the arranger's last instance pressed, seed 315, run after seeds
231 to 314, froze with `iiii` on a gold knob turned in the clip view while recording, 300 ms after a row was shortened.
The earlier seeds had made its new instances 384 ticks long. Seed 315 alone passes, so it hasn't been reproduced from
a fresh song.

### The last fuzzer run

The last run (both fuzzers with `-fork`, two hours, on this branch after the recording fixes, from the previous run's
corpus) saved 598 gesture inputs; `ModelStackFuzzer` found nothing.

- 578 were memory left by the automation view's copied automation, which the scenarios didn't free (a harness leak;
  their destructors free it now).
- 18 were finding 4 and one was finding 15, both fixed since.
- One was finding 14.
- Separately, two inputs failed only after other inputs in the same process, never on their own.

### Next

- Make finding 18's fix a pull request.
- Run a search (`gestures.py search 1 50000`), and both fuzzers from the last run's corpus for longer. The corpus
  replays as the same gestures, but they're now made on the panel, so what it finds has changed.
- For the `next` branch: a sequence's UI script (`--script`) is in the format of that branch's UI scripts, so a
  search there can start by playing them through its host build (`golden_vt_render`), comparing what each freezes.
- Fix the harness problems above, so that a fuzzer run's failures are all worth reading.
- Add a recording scenario: a synth or kit clip with notes, playing forward, reversed or pingpong, with rows of their
  own length, and audition pads, MIDI input and the keyboard view pressed and held while recording, checked as
  "What other views and edits need" says. Recording is where most of the bugs found by hand this round were.
- Then performance view and the keyboard view as views, as "Extending" describes.
