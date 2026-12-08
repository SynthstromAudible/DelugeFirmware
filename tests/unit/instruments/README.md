# Instrument tests

`InstrumentTests` runs MIDI input through the firmware's own instruments: a synth (`SoundInstrument`), a kit with
a sound drum (`Kit`, `SoundDrum`), and an audio output (`AudioOutput`), each with its real clip, in a real `Song`.
A test's CC or pitch bend enters where the MIDI engine hands it to the firmware, at
`PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`, and everything from there to the parameter is the
firmware's code.

They cover how each instrument passes a message on, and MIDI Follow's way to a parameter through
`Output::getModelStackWithParam()`, in `instrument_input_tests.cpp`; and, in `knob_value_tests.cpp` and
`song_round_trip_tests.cpp`, the values a parameter of each kind takes from the firmware's own controls and files.

The routing tests check which parameter a message reaches. They don't check the value it renders at: that's what the
value tests are for.

| Test | Shows |
| --- | --- |
| `ASynthPassesALearnedCCToItsSound` | A synth's learned knob is turned through `SoundInstrument` |
| `AKitPassesALearnedCCToItsOwnKnobsAndItsDrums` | A kit offers a CC to its own knobs and to each row's drum |
| `AnAudioOutputPassesALearnedCCToItsKnobs` | An audio output's learned knob is turned |
| `EveryInstrumentPassesLearnedPitchBendOn` | Learned pitch bend reaches a synth, a kit and an audio output |
| `MidiFollowTurnsTheCurrentClipsParameter` | MIDI Follow reaches a synth, a kit's drum, a kit with affect-entire, and an audio output |
| `EachMidiFollowTrackChannelTurnsOneOutput` | Each Track channel turns one output, no two the same |

## Values

The value tests read a parameter as the sound engine reads it, not as an edit stores it (`render_values.h`): a
patched parameter through the sound's patcher, or a voice's as a note starts, with each route's source at a fixed
value; an unpatched parameter as rendering reads it; a MIDI clip's CC as its output sends it. Their values were
recorded from main. A change to the parameter code should leave each one as recorded. A fix which changes one updates
its table, and the diff shows which values changed.

| Test | Shows |
| --- | --- |
| `ASynthsKnobsRenderAsRecorded` | Each gold knob of a synth, in each of its 8 modes, swept through its range through `View::modEncoderAction()`: the parameter or route it reaches, its kind, and the value rendered at the ends, the middle and either side of it |
| `AKitsDrumsKnobsAndItsOwnRenderAsRecorded` | The same for a kit's selected drum, then, with affect-entire, the kit's own |
| `AnAudioOutputsAndTheSongsKnobsRenderAsRecorded` | The same for an audio output, and for the song with affect-entire on |
| `AMidiClipsKnobsSendAsRecorded` | The same for a MIDI clip's knobs, each assigned a CC |
| `AbsoluteCCsRenderAsRecorded` | A CC learned to a parameter of each kind (a synth's and a drum's patched parameters, linear, exponential, of volume, of a voice and of the whole sound; a sound's own and the shared unpatched parameters; a route; a kit's and an audio output's unpatched parameters), at CC 0, 1, 32, 63, 64, 65, 96, 126 and 127 |
| `RelativeCCsRenderAsRecorded` | The same, from a relative controller's steps |
| `OneNumberIsPortamentoToASoundAndTheModFXRateToAKitOrAudioOutput` | Portamento and the mod FX rate share a number: one CC learned to it on a synth, a kit and an audio output reaches each one's own parameter, renders there, and changes nothing else; each has its own name |
| `EveryParameterLoadsBackAsSaved` | A song with a synth, a kit with a drum, an audio output and a MIDI clip, every parameter of each set apart, with routes, CCs, expression and automation, saved through `Song::writeToFile()` and loaded through `Song::readFromFile()`, loads back with each value, route and node as it was. A sound's volumes which only routes reach are fixed at 0 and aren't saved; the song's tempo is set as its knob sets it. |

## How it's built

On the firmware above its hardware, as the parameter tests are: see `../firmware/README.md`.

## What isn't covered

- No audio is rendered and no note is played. The value tests read what rendering reads, before the DSP turns it
  into sound.
- Automation's values during playback, and note locks.
- MIDI and CV instruments, and MPE. A member channel's CC to an instrument goes through the same check as the mod
  wheel's test covers, but no test sends one.
- The MIDI engine before it hands a message over: running status, the cables' own handling, MIDI thru.
