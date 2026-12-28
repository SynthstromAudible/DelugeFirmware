# The firmware, built for the tests

`InstrumentTests` (`../instruments`) and `ParameterTests` (`../parameters`) are built on everything the firmware runs
above its hardware, compiled from `src/deluge` as it is, with stand-ins for what's below it. A test then reaches
the firmware's own instruments, clips, song, playback, action logger and UI, not copies or placeholders of them.

## Where it builds

Only where the tests build 32-bit: on Linux, as in CI (`tests/CMakeLists.txt` adds `-m32` there). The firmware's
kit, clip, note row and drum sources cast pointers to 32-bit integers, so they don't compile for a 64-bit host
such as macOS. CTest runs both binaries with the other tests.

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
  connected: no card is in, unless a test puts one in (below), there's no USB controller, and with no codec no audio runs, so the audio routine has
  nothing to render, no gate is scheduled and no voice starts, a note waiting for a render to start it in. What's
  sent to hardware with nothing on the other end goes nowhere: what the display and the serial ports send, and what
  the CV outputs' DAC and the output pins are given. The timers don't run, so the scheduler's clock and the timers'
  registers read 0. Anything else fails the test which calls it, naming the function (`unbuilt.h`).
- **The card routine.** The writer runs the card routine (`routineForSD()`) every 256 bytes it writes, and on the
  device MIDI input arrives there. A test saving a song can run its own there (`firmware_host::card_routine`, which
  `saveWhile()` in `tests/unit/instruments/song_files.h` sets), to send input partway through the write.
- **Start-up.** Each runner first sets what the firmware's start-up sets before anything runs
  (`firmware_host::startAsTheFirmwareDoes()`): each parameter's range and neutral value, which the patcher renders
  from (`functionsInit()`), a device's settings as blank flash leaves them (`FlashStorage::resetSettings()`), and the
  community features' defaults.
- **The display.** `host_services.cpp` points the firmware's `display` at the tests' own, as start-up points it at
  the OLED or seven-segment display: it keeps an error, or a popup and its text, for the test to read and fails on
  anything else shown. Like the OLED, it chooses English, so the firmware's strings can be read.
- **A card.** A test can put in a card held in memory (`firmware_host::CardIn`, `unbuilt_card.cpp`): 16 MB,
  formatted as a blank FAT16 card as the test starts, since the firmware's FatFs is built without formatting, and
  mounted at once, as start-up mounts a card it finds. The firmware's own file system, writer and reader then read and
  write files on it, and it's removed, with everything on it, as the test ends. It answers no sample's streamed
  clusters: a test which loads a sample would find them never arrive.
- **What a test sets and reads.** `firmware_host.h`: the error the display last showed, the last popup's text, no
  UI shown, a UI open over the root one as while a song is written, playback running on the internal clock,
  ticks past its last event, a USB host's multitrack session (`usbMultitrackSession()`), which no host has started
  unless a test says so, the tasks the firmware schedules to run once, which a test can collect and run (`OnceTasks`),
  and whether a note starts its voice at once (`voicesStart()`): with no codec no render runs, so a note waits for one
  (`DeferredNoteOns`), unless a test renders, as one playing notes as the audio routine would does
  (`../instruments/heard_notes.h`).
- **Portability.** The firmware's sources build for the host as they are, but for three lines: `std::max` given
  both an `int32_t` and a `long` (`gui/ui/ui.cpp`), a header of the firmware's C library (`rhythm.h`), and the byte
  swaps, which are ARM instructions on the device and the compiler's builtins elsewhere (`util/functions.h`).
  `model/sync.cpp` is built without `IN_UNIT_TESTS`, which would switch it to the unit tests' mocks.
- **Host headers.** `host/` has the headers the firmware takes from its hardware layer: interrupt masking which
  does nothing, the chip's memory map without the uncached mirror of its memory, which a host doesn't have, the
  timers with their registers in the host's memory, and NEON intrinsics from SIMDe.
- **The version.** `CMakeLists.txt` fills the firmware's own version templates (`util/firmware_version.h.in`,
  `version/`) with the version in the top-level `CMakeLists.txt`, as a release build does. A song is saved with it,
  and a load converts files from older firmware by it, so a song the tests save loads as one from this firmware.
- **The allocator** is `../parameters/mocks/memory.cpp`, which can fail a chosen allocation, and checks frees and
  each block it's asked the size of.

## Destruction and leaks

Each test destroys the song it made, as the firmware does when it replaces one: the undo history first, then the
song, which destroys its clips, instruments and drums. Each binary's runner then checks two things after every test
(`leak_checks.h`):

- The firmware has no more allocated than when the test began.
- No sound is left in the audio engine's list of them, which each `Sound` joins and leaves.

A baseline an instrument didn't free, or a sound which stayed in the list, fails every test. The binaries leave
without running global destructors, which reach the SD card: the firmware never exits.

A test which reaches firmware that isn't built fails with `Unbuilt firmware function called: <name>`: the test
went somewhere it shouldn't, or reached the hardware. A firmware change which makes the built sources call
something new that isn't built stops the link with an undefined reference: add a stand-in for it, with the
firmware's signature, to the file for its part. One which builds what a stand-in defines stops it with a multiple
definition: delete the stand-in.
