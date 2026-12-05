#ifndef DELUGE_PARAMETER_TEST_SOUND_SERVICES_H
#define DELUGE_PARAMETER_TEST_SOUND_SERVICES_H

#include "definitions_cxx.hpp"
#include "model/output.h"
#include <cstdint>

namespace parameter_test {
// How many times a sound has recalculated its patching to a destination, as an active clip's sound does when its
// routes change.
extern int32_t patching_recalculations;
// Events a clip told playback to expect, through PlaybackHandler::expectEvent().
extern int32_t expected_events;
// Elapsed ticks between scheduled events. Negative when no test has set the transport position.
extern int32_t elapsed_swung_ticks;
// Playback while a test records automation live: the clock's internal tick, in samples, and whether the song plays
// its clips. Zero and false, outside such a test, make reaching either fail the test.
extern uint32_t time_per_internal_tick;
extern bool clips_active;
// Whether the save screen is the current UI, as while a song is written. No UI is otherwise.
extern bool song_save_ui_open;
// Internal ticks per sample, as a 32-bit fraction, for a test which ticks interpolating automation as rendering
// does. Zero, outside such a test, makes asking for it fail the test.
extern uint32_t time_per_internal_tick_inverse;
// The last error shown, e.g. by the action logger when an undo fails.
extern Error displayed_error;
} // namespace parameter_test

#endif // DELUGE_PARAMETER_TEST_SOUND_SERVICES_H
