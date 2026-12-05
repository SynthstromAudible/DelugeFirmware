// The instrument tests build the firmware's instruments, clips, song and MIDI input, which refer to firmware the
// tests don't build: the UI, the audio and MIDI engines, the SD card and the hardware. The unbuilt_*.cpp files define
// each such function with the firmware's own signature, taken from the firmware's header, so a change to one stops
// the build. A test which calls one has reached code it doesn't cover, and fails naming the function.
#pragma once
#include <source_location>

[[noreturn]] void unbuiltFirmware(std::source_location caller = std::source_location::current());
