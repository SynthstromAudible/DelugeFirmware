# Instrument tests

`InstrumentTests` runs MIDI input through the firmware's own instruments: a synth (`SoundInstrument`), a kit with
a sound drum (`Kit`, `SoundDrum`), and an audio output (`AudioOutput`), each with its real clip, in a real `Song`.
A test's CC or pitch bend enters where the MIDI engine hands it to the firmware, at
`PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`, and everything from there to the parameter is the
firmware's code.

They cover how each instrument passes a message on, and MIDI Follow's way to a parameter through
`Output::getModelStackWithParam()`, in `instrument_input_tests.cpp`; in `knob_value_tests.cpp` and
`song_round_trip_tests.cpp`, the values a parameter of each kind takes from the firmware's own controls and files;
in `automation_region_tests.cpp`, automation written over a region of a clip, as the automation editor writes a pad's;
and, in `oled_popup_tests.cpp`, the OLED's popup through a load's loading animation.

The routing tests check which parameter a message reaches. They don't check the value it renders at: that's what the
value tests are for.

| Test | Shows |
| --- | --- |
| `ASynthPassesALearnedCCToItsSound` | A synth's learned knob is turned through `SoundInstrument` |
| `APatchCableRecreatedFromItsMenuHasThePolarityItShows` | The patch cable strength menu recreates a route it turned down to zero with the polarity it shows |
| `AKitPassesALearnedCCToItsOwnKnobsAndItsDrums` | A kit offers a CC to its own knobs and to each row's drum |
| `AnAudioOutputPassesALearnedCCToItsKnobs` | An audio output's learned knob is turned |
| `ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown` | A learned knob turned while its clip is step-edited sets the region as a step, also with the automation editor shown and its interpolation on |
| `EveryInstrumentPassesLearnedPitchBendOn` | Learned pitch bend reaches a synth, a kit and an audio output |
| `AKitPassesLearnedPitchBendToADrumsRow` | Learned pitch bend sets a drum's parameter in its row |
| `MidiFollowTurnsTheCurrentClipsParameter` | MIDI Follow reaches a synth, a kit's drum, a kit with affect-entire, and an audio output |
| `MidiFollowRecordsArrangementAutomationIntoTheTake` | A CC MIDI Follow sends during arrangement recording records into the take, not the session clip |
| `EachMidiFollowTrackChannelTurnsOneOutput` | Each Track channel turns one output, no two the same |
| `AHorizontalMenuLeavesARefusedCableEditsErrorShowing` | Turning Vibrato on a synth with every cable slot used and without that route shows too many patch cables, which the Master menu leaves showing rather than replacing it with a notification; with a free slot, the edit is made and notified |
| `OneWriteSetsARegionWhoseEndNodeMovesTheNodes` | One write sets a region whose first pad has a node and whose end doesn't, inserting the end's node, also when that moves the nodes (#4615), so the automation editor writes each pad's region once |
| `AnErrorShownBeforeTheLoadingAnimationStaysShowing` | An error the OLED shows just before a load, e.g. too many patch cables as a preset is read, stays showing through the load's loading animation, as on the seven-segment display; with nothing showing, the animation shows and goes |

## Values

The value tests read a parameter as the sound engine reads it, not as an edit stores it (`render_values.h`): a
patched parameter through the sound's patcher, or a voice's as a note starts, with each route's source at a fixed
value; a MIDI clip's CC as its output sends it; and an unpatched parameter through the function rendering converts it
with, where it has one:

- a sound's or a kit's arp parameters, as the arpeggiator reads them
  (`ArpeggiatorSettings::updateParamsFromUnpatchedParamSet()`);
- a kit's or an audio output's volume and pitch, as its render does (`GlobalEffectableForClip::RenderAdjustments`);
- the delay's amount and rate of a kit, an audio output or the song, as the delay's working state has them
  (`GlobalEffectable::createDelayWorkingState()`);
- the filters' frequencies, resonances and morphs of a kit, an audio output or the song, as its filters are configured
  with them (`GlobalEffectable::setupFilterSetConfig()`, read back through `FilterSet::lastConfig()`);
- anything's stutter rate, as a stutter plays at it at the song's tempo (`Stutterer::getStutterRate()`).

Rendering converts the other unpatched parameters inline, where a test can't call it, and those are read as they're
stored (see below). Their values were recorded from main. A change to the parameter code should leave each one as
recorded.

| Test | Shows |
| --- | --- |
| `ASynthsKnobsRenderAsRecorded` | Each gold knob of a synth, in each of its 8 modes, swept through its range through `View::modEncoderAction()`: the parameter or route it reaches, its kind, and the value rendered at the ends, the middle and either side of it |
| `AKitsDrumsKnobsAndItsOwnRenderAsRecorded` | The same for a kit's selected drum, then, with affect-entire, the kit's own |
| `AnAudioOutputsAndTheSongsKnobsRenderAsRecorded` | The same for an audio output, and for the song with affect-entire on |
| `AMidiClipsKnobsSendAsRecorded` | The same for a MIDI clip's knobs, each assigned a CC |
| `AbsoluteCCsRenderAsRecorded` | A CC learned to every parameter of each instrument: each patched and unpatched parameter of a synth and of a drum, a route from LFO 1 to each of the synth's patched parameters, and each unpatched parameter of a kit and of an audio output, at CC 0, 1, 32, 63, 64, 65, 96, 126 and 127 |
| `RelativeCCsRenderAsRecorded` | The same, from a relative controller's steps |
| `OneNumberIsPortamentoToASoundAndTheModFXRateToAKitOrAudioOutput` | Portamento and the mod FX rate share a number: one CC learned to it on a synth, a kit and an audio output reaches each one's own parameter, renders there, and changes nothing else; each has its own name |
| `EveryParameterLoadsBackAsSaved` | A song with a synth, a kit with a drum, an audio output and a MIDI clip, every parameter of each set apart, with routes, CCs, expression and automation, saved through `Song::writeToFile()` and loaded through `Song::readFromFile()`, loads back with each value, route and node as it was. A sound's volumes which only routes reach are fixed at 0 and aren't saved; the song's tempo is set as its knob sets it. |

### Recorded values

Each value test's values are in a text file of its own in `recorded/`, a line for each thing it reads: a key, then
`: `, then what it read. A gold knob's key is its owner, mode and knob, and its line names the kind of parameter and
the parameter it reaches; a learned CC's key is its owner and parameter. Parameters are named as a song file names
them, so a line keeps its key when parameters are renumbered. The test (`recording.h`) fails on a line which differs,
a key read with no line and a line no longer read, showing each as `-` recorded and `+` read.

A fix which changes values re-records them, and the files' diff shows which changed:

```sh
DELUGE_RECORD=1 build/tests/unit/instruments/InstrumentTests -g LearnedCCValueTests
```

Recording passes whatever's read, so a re-recorded diff is what review checks; CI never records.

## How it's built

On the firmware above its hardware, as the parameter tests are: see `../firmware/README.md`.

## What isn't covered

- No audio is rendered and no note is played. The value tests read what rendering reads, before the DSP turns it
  into sound.
- The conversions rendering does inline, which a test can't reach without the firmware moving each into a function
  of its own: the mod FX, EQ, bitcrushing and sample rate reduction, the sidechain and compressor, reverb send and
  pan, a sound's portamento, the arp's gate and a kit's arp rate, and the song's volume. Those are read as they're
  stored, which checks the CC or knob that sets them but not how they render. A kit's arp also clears its chord
  polyphony, chord probability and spread octave after converting them (`Kit::render()`): the tests read them as
  converted.
- Automation's values during playback, and note locks.
- MIDI and CV instruments, and MPE. A member channel's CC to an instrument goes through the same check as the mod
  wheel's test covers, but no test sends one.
- The MIDI engine before it hands a message over: running status, the cables' own handling, MIDI thru.
