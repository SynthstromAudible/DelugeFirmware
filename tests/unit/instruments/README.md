# Instrument tests

`InstrumentTests` runs MIDI input through the firmware's own instruments: a synth (`SoundInstrument`), a kit with
a sound drum (`Kit`, `SoundDrum`), and an audio output (`AudioOutput`), each with its real clip, in a real `Song`.
A test's CC or pitch bend enters where the MIDI engine hands it to the firmware, at
`PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`, and everything from there to the parameter is the
firmware's code.

The parameter tests (`../parameters`) cover the same input with a small output standing in for the instrument.
These cover what that leaves out: how each instrument passes a message on, and MIDI Follow's way to a parameter
through `Output::getModelStackWithParam()`.

| Test | Shows |
| --- | --- |
| `ASynthPassesALearnedCCToItsSound` | A synth's learned knob is turned through `SoundInstrument` |
| `AKitPassesALearnedCCToItsOwnKnobsAndItsDrums` | A kit offers a CC to its own knobs and to each row's drum |
| `AnAudioOutputPassesALearnedCCToItsKnobs` | An audio output's learned knob is turned |
| `EveryInstrumentsLearnedEditWaitsForASongWriteAndIsMadeOnce` | One CC learned to all four waits for a song's write, then moves each one step |
| `EveryInstrumentPassesLearnedPitchBendOn` | Learned pitch bend reaches a synth, a kit and an audio output, and waits for a write |
| `AKitPassesLearnedPitchBendToADrumsRow` | Learned pitch bend sets a drum's parameter in its row |
| `MidiFollowTurnsTheCurrentClipsParameter` | MIDI Follow reaches a synth, a kit's drum, a kit with affect-entire, and an audio output |
| `AMidiFollowFaderMovedAndReturnedDuringASongWriteEndsWhereItBegan` | Each waiting MIDI Follow message starts from where the last left the parameter |
| `EachMidiFollowTrackChannelTurnsOneOutput` | Each Track channel turns one output, no two the same |
| `ARecordingSynthsEditIsntMadeAgainForAKitWhichWaited` | An edit a recording clip took isn't repeated when the message is handled again for a kit |
| `AnInstrumentsOwnUseOfACCIsntRepeatedForAnEditWhichWaited` | A synth's use of the mod wheel on its own channel isn't repeated when the CC is handled again for a knob which waited |
| `MidiFollowsPassToTheInstrumentIsntRepeated` | Nor is MIDI Follow's pass of a CC to the current clip's instrument |
| `AMidiFollowTrackChannelsPassToTheInstrumentIsntRepeated` | Nor a Track channel's |
| `AMidiFollowTrackMuteIsntRepeatedForAnEditWhichWaited` | A Track channel's mute toggles its clip once |
| `AMidiFollowTrackSoloIsntRepeatedForAnEditWhichWaited` | A Track channel's solo is done once |
| `ANewInstrumentsParametersAreBoundToItsBaselines` | A new synth's, kit's, drum's and audio output's parameters are bound to their owner's baselines |
| `ADeletedKitRowsDrumGetsItsParametersBack` | A kit row is deleted; a row given the drum again gets its parameters back from the song's backups |
| `ARowInAnotherClipIsBoundToTheSameDrum` | A second kit clip's row for the same drum is bound to it, and with Track Link follows its knob |
| `AClipMadeForAnInstrumentTakesTheParametersADeletedClipLeft` | A clip is deleted from the song view; a new clip of the synth takes what it left |
| `AnInstrumentIsReplacedInASongWhichGoesOn` | A new synth replaces the song's; the track keeps its learned knob and its Track Link |

The five from `AnInstrumentsOwnUse...` to `...TrackSolo...` each cover one of the checks which stop a message kept for a song's write from doing again what
it did as it arrived (`Output::SongWrite::replaying()`): removing any one fails its test and no other. Each has
something move on before the write ends, so that a second handling would put it back: another controller moves
the wheel, or a toggle would undo itself.

## Where it builds

Only where the tests build 32-bit: on Linux, as in CI (`tests/CMakeLists.txt` adds `-m32` there). The firmware's
kit, clip, note row and drum sources cast pointers to 32-bit integers, so they don't compile for a 64-bit host
such as macOS. CTest runs the binary with the other tests.

## What's built, and what stands in for the rest

- **The firmware's.** `CMakeLists.txt` builds every source under `src/deluge` except the UI, the hardware
  drivers, the audio engine, the MIDI engine, the firmware's allocator and start-up, and a few files which don't
  compile for a host. That's the song, clips, instruments, sounds, parameters, playback and MIDI input. The linker
  takes from it what the tests reach.
- **Stand-ins, written out.** What those sources refer to and isn't built is in the `unbuilt_*.cpp` files, by
  subsystem: the UI, the audio engine, the MIDI engine, the SD card and the hardware. Each of the 186 functions
  has the firmware's signature, declared by the firmware's own header, so a change to one stops the build; and
  each fails the test which calls it, naming the function (`unbuilt.h`).
- **Objects.** `unbuilt_objects.cpp` defines the variables of unbuilt firmware with their firmware types, at zero:
  no audio is running, there's no card, and nothing is read from flash. Nineteen objects are of classes whose
  constructors aren't built (the views and UIs, the audio file manager, the CV engine, stem export).
  `unbuilt_placeholders.cpp` gives each its name and a block of zeroes, as `../parameters/mocks/ui_objects.cpp`
  does: the firmware compares their addresses and reads a few members, which read as zero.
- **Answers.** `host_services.cpp` answers the few questions the tests' paths ask which have one answer on a host:
  no UI is shown so nothing is redrawn and there's no UI mode to leave, the file browser lists nothing, no button
  is held, there's no audio to yield to, and the audio engine's debugging log takes nothing. It also holds `currentSong`, a display which keeps an error and fails on anything else, and a
  default-constructed `MidiEngine`, whose file isn't built.
- **Host headers.** `host/` has the headers the firmware's build generates or takes from its hardware layer: the
  version, interrupt masking which does nothing, and NEON intrinsics from SIMDe.
- **The allocator** is the parameter tests' (`../parameters/mocks/memory.cpp`). Here it also answers the size of a
  block from an address inside it, which `String::set(String const*)` asks.

## Destruction and leaks

Each test destroys the song it made, as the firmware does when it replaces one: the undo history first, then the
song, which destroys its clips, instruments and drums. `RunAllTests.cpp` then checks two things after every test:

- The firmware has no more allocated than when the test began.
- No sound is left in the audio engine's list of them, which each `Sound` joins and leaves.

A baseline an instrument didn't free, or a sound which stayed in the list, fails every test.

A test which reaches firmware that isn't built fails with `Unbuilt firmware function called: <name>`. Either the
test went somewhere it shouldn't, or that file needs building: remove it from the exclusions in `CMakeLists.txt`
and delete its stand-ins. A firmware change which makes the built sources call something new that isn't built
stops the link with an undefined reference: add a stand-in for it to the file for its subsystem.

## What isn't covered

- The binary leaves without running global destructors, which reach the SD card. The firmware never exits.
- Deleting an instrument's last clip, which removes the instrument from the song or puts it away (hibernation),
  and bringing one back. The tests delete a kit row, a second clip, and replace a synth.
- Three of the calls which bind parameters to their owner's baselines can't be told apart by these tests: in
  `Song::backUpParamManager()`, in `Clip::solicitParamManager()` where it finds a backup, and in
  `NoteRow::setDrum()`. Removing any one changes no result here, as the parameters arrive bound already: a binding
  survives being moved to the backups and being cloned. Each would matter for parameters which arrive from another
  owner, which no test here makes.
- No audio is rendered and no note is played. The tests send CCs and pitch bend only.
- MIDI and CV instruments, and MPE. A member channel's CC to an instrument goes through the same check as the mod
  wheel's test covers, but no test sends one.
- The MIDI engine before it hands a message over: running status, the cables' own handling, MIDI thru.
