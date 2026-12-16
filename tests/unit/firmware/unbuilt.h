// The tests built on the firmware build everything it runs above its hardware. The unbuilt_*.cpp files stand in for
// what's left: start-up, the scheduler, the firmware's own allocator, the audio engine, the drivers, the SD card below
// its file system and ARM-only signal processing. Each function has the firmware's own signature, taken from the
// firmware's header, so a change to one stops the build, and each variable its type and the value the firmware gives
// it.
//
// A question about the hardware is answered as the hardware answers with nothing connected: no card is in, there's
// no USB controller, with no codec no audio runs, and what the display and serial ports send goes nowhere. Anything
// else fails the test which calls it, naming the function: the test has reached code it doesn't cover.
#pragma once
#include <source_location>

[[noreturn]] void unbuiltFirmware(std::source_location caller = std::source_location::current());
