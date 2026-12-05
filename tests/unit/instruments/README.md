# Instrument tests

`InstrumentTests` runs MIDI input through the firmware's own instruments: a synth (`SoundInstrument`), a kit with
a sound drum (`Kit`, `SoundDrum`), and an audio output (`AudioOutput`), each with its real clip, in a real `Song`.
A test's CC or pitch bend enters where the MIDI engine hands it to the firmware, at
`PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`, and everything from there to the parameter is the
firmware's code.

They cover how each instrument passes a message on, and MIDI Follow's way to a parameter through
`Output::getModelStackWithParam()`.

| Test | Shows |
| --- | --- |
| `ASynthPassesALearnedCCToItsSound` | A synth's learned knob is turned through `SoundInstrument` |
| `AKitPassesALearnedCCToItsOwnKnobsAndItsDrums` | A kit offers a CC to its own knobs and to each row's drum |
| `AnAudioOutputPassesALearnedCCToItsKnobs` | An audio output's learned knob is turned |
| `EveryInstrumentPassesLearnedPitchBendOn` | Learned pitch bend reaches a synth, a kit and an audio output |
| `MidiFollowTurnsTheCurrentClipsParameter` | MIDI Follow reaches a synth, a kit's drum, a kit with affect-entire, and an audio output |
| `EachMidiFollowTrackChannelTurnsOneOutput` | Each Track channel turns one output, no two the same |

## Where it builds

Only where the tests build 32-bit: on Linux, as in CI (`tests/CMakeLists.txt` adds `-m32` there). The firmware's
kit, clip, note row and drum sources cast pointers to 32-bit integers, so they don't compile for a 64-bit host
such as macOS. CTest runs the binary with the other tests.

## What's built, and what stands in for the rest

- **The firmware's.** `CMakeLists.txt` builds every source under `src/deluge` but start-up (`deluge.cpp`), the
  firmware's own allocator, the drivers, the encoders' interrupts, the debug port and the audio engine, which the
  codec drives; and builds FatFs, the firmware's `printf` and the virtual analog oscillators (`src/dsp`). That's the
  song, clips, instruments, sounds, parameters, playback, MIDI input, the MIDI engine, the UI and what it draws into.
  The UI's objects (the views, the sound editor, the browsers) are the firmware's, made by their own constructors, so
  what the firmware reads of them is what it reads on the device. The linker takes from all of it what the tests
  reach.
- **Stand-ins, written out.** What those sources refer to and isn't built is in the `unbuilt_*.cpp` files, one for
  each part of the firmware left out: start-up, the scheduler, the allocator's fast paths, the audio engine, the
  drivers, the SD card below its file system, and ARM-only signal processing. Each function has the firmware's
  signature, declared by the firmware's own header, so a change to one stops the build; each variable its type and
  the value the firmware gives it.
- **What a stand-in does.** A question about the hardware is answered as the hardware answers with nothing
  connected: no card is in, there's no USB controller, and with no codec no audio runs, so the audio routine has
  nothing to render. Anything else fails the test which calls it, naming the function (`unbuilt.h`).
- **The display.** `host_services.cpp` points the firmware's `display` at the tests' own, as start-up points it at
  the OLED or seven-segment display: it keeps an error for the test to read and fails on anything else shown.
- **Portability.** The firmware's sources build for the host as they are, but for three lines: `std::max` given
  both an `int32_t` and a `long` (`gui/ui/ui.cpp`), a header of the firmware's C library (`rhythm.h`), and the byte
  swaps, which are ARM instructions on the device and the compiler's builtins elsewhere (`util/functions.h`).
  `model/sync.cpp` is built without `IN_UNIT_TESTS`, which would switch it to the unit tests' mocks.
- **Host headers.** `host/` has the headers the firmware's build generates or takes from its hardware layer: the
  version, interrupt masking which does nothing, the chip's memory map without the uncached mirror of its
  memory, which a host doesn't have, and NEON intrinsics from SIMDe.
- **The allocator** is the parameter tests' (`../parameters/mocks/memory.cpp`). Here it also answers the size of a
  block from an address inside it, which `String::set(String const*)` asks.

## Destruction and leaks

Each test destroys the song it made, as the firmware does when it replaces one: the undo history first, then the
song, which destroys its clips, instruments and drums. `RunAllTests.cpp` then checks two things after every test:

- The firmware has no more allocated than when the test began.
- No sound is left in the audio engine's list of them, which each `Sound` joins and leaves.

A sound which stayed in the list fails every test.

A test which reaches firmware that isn't built fails with `Unbuilt firmware function called: <name>`: the test
went somewhere it shouldn't, or reached the hardware. A firmware change which makes the built sources call
something new that isn't built stops the link with an undefined reference: add a stand-in for it, with the
firmware's signature, to the file for its part. One which builds what a stand-in defines stops it with a multiple
definition: delete the stand-in.

## What isn't covered

- The binary leaves without running global destructors, which reach the SD card. The firmware never exits.
- No audio is rendered and no note is played. The tests send CCs and pitch bend only.
- MIDI and CV instruments, and MPE. A member channel's CC to an instrument goes through the same check as the mod
  wheel's test covers, but no test sends one.
- The MIDI engine before it hands a message over: running status, the cables' own handling, MIDI thru.
