#pragma once
/// @file
/// @brief Taking an instrument clip out of scale mode: the model's half of the SCALE button and of a MIDI-transpose
///        clip's chromatic exit. A view that animates the exit places its rows from the scroll change returned.

#include <cstdint>

class InstrumentClip;
class Song;

namespace deluge::model {

/// @brief Takes @p clip out of scale mode, scrolling it so the root note on screen keeps its pad row (or, with none
///        on screen, the bottom row's pitch stays at the bottom), and raises `Dirty::RowColours`. Asks for no redraw
///        and files no undo step.
/// @param clip A clip in scale mode.
/// @param song The song whose key the clip is in.
/// @return The scroll change applied (`yScroll` after less before).
int32_t exit_scale_mode(InstrumentClip& clip, Song& song);

} // namespace deluge::model
