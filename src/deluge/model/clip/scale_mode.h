#pragma once
/// @file
/// @brief An instrument clip into and out of scale mode, and the key's root moved under it: the model's half of the
///        SCALE button, of a scale-mode root pad and of a MIDI-transpose clip's chromatic exit. A view that animates
///        the change places its rows from the scroll returned.

#include <cstdint>
#include <optional>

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

/// @brief Whether @p clip refuses scale mode: a MIDI clip on the transpose channel while MIDI transpose is chromatic.
[[nodiscard]] bool scale_mode_refused(const InstrumentClip& clip);

/// @brief Puts @p clip into scale mode at @p root, keeping the song's scale whenever its notes fit it: one undo step.
///        The clip's scroll is not changed; the one returned keeps a pitch on its pad row.
/// @param root The root note.
/// @param pin_row The pad row whose pitch stays on it; none for the lowest row showing @p root, else row 2's.
/// @return The clip's new `yScroll`.
[[nodiscard]] int32_t enter_scale_mode(InstrumentClip& clip, Song& song, int32_t root, std::optional<int32_t> pin_row);

/// @brief Moves the key's root to @p root, a pitch on @p clip's pad row @p pin_row kept on it: one undo step, the
///        clip's scroll changed.
/// @return The scroll change applied.
int32_t change_root_note(InstrumentClip& clip, Song& song, int32_t root, int32_t pin_row);

} // namespace deluge::model
