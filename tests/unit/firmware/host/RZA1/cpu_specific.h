// The chip's memory map, as the firmware has it, but for the uncached mirror of its memory, which a host doesn't
// have: the firmware writes the PIC's and MIDI's serial buffers through it.
#pragma once
#include_next "RZA1/cpu_specific.h"
#undef UNCACHED_MIRROR_OFFSET
#define UNCACHED_MIRROR_OFFSET 0 // NOLINT(cppcoreguidelines-macro-usage)
