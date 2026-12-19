#pragma once

/// @file
/// @brief The host's NoteWrites and the clip grid's edit pads on the same bodies: a press's square (placed, extended
///        or read), a tail press, a release's removal and the held notes' nudge, on the rows the presses name; the
///        held notes' semitone move and their ride on the clip view's scroll, each one `MoveNotes` that carries the
///        presses to where their notes went.

#include "base/error.h"
#include "project/clip_address.h"
import std.compat;

namespace deluge::project {
struct NoteRowAddress;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class NoteWrites;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief Note placement (`shell_host/note_writes.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::NoteWrites& note_writes();

/// @name The clip grid's edit pads, through `note_writes.cpp`'s bodies
/// @{

/// @brief What a press found on its square, or made there.
enum class SquarePress : uint8_t {
	PLACED,   ///< a note placed on the empty square (a tail reaching in cut there, on a row with no tails)
	HEAD,     ///< one note starts in the square
	BLURRED,  ///< several notes start in the square
	TAIL,     ///< a note's tail reaches into the square
	EXTENDED, ///< the note before the empty square lengthened through it (X held, on a row with tails)
};

/// @brief A press on the square [@p start, @p start + @p width) of @p row, in the press session's NOTE_EDIT step,
///        which every press opens or joins (a press that writes nothing included). With @p loop_length, a sample's
///        note on an empty row, the row's own length (or, with none, the clip's) becomes it first. Then a note
///        @p length long is placed on an empty square; with @p extend_previous, on a row with tails, the note before
///        an empty square is lengthened through it instead.
/// @return What the square holds; none when the place found no room (an error to show).
[[nodiscard]] std::optional<SquarePress> press_square(project::NoteRowAddress row, int32_t start, int32_t width,
                                                      int32_t length, bool extend_previous,
                                                      std::optional<int32_t> loop_length);

/// @brief A second press to the right of a held press on @p row, on the square [@p square_start, @p square_start +
///        @p square_width), in the hold's NOTE_EDIT step, opened or joined though nothing changes. The held note (at
///        @p pos, @p length long; a blurred press's: the last note starting before the square's end) is taken up to
///        the square's start, or through the square when it did not reach it; lengthening stops at the row's next
///        note. The note at @p pos takes the length when it is there.
/// @return The held note's length after; none for a blurred press with no note before the square's end.
[[nodiscard]] std::optional<int32_t> press_tail(project::NoteRowAddress row, bool blurred, int32_t pos, int32_t length,
                                                int32_t square_start, int32_t square_width);

/// @brief The held notes, each held press's, nudged by @p offset ticks (clamped to ±1) in the NOTE_NUDGE step, the
///        presses carried as `NoteWrites::nudge` carries them; an @p offset of 0 marks them turned and moves nothing.
/// @return Whether a note moved; the error that stopped the nudge, which the caller shows.
[[nodiscard]] std::expected<bool, Error> nudge_held_notes(int32_t offset);

/// @}

/// @name The held notes riding the clip view's scroll, through `note_writes.cpp`'s one body
/// @{

/// @brief The ride's start, before the scroll: a press on a blurred square, or whose row is gone, let go; the others
///        off any accidental; the NOTE_EDIT step opened or joined, which keeps the scroll before.
void begin_held_notes_ride();

/// @brief Drop the MPE a held press's ride kept for its note while no row would take it: the press in @p slot begins
///        or ends.
void forget_held_note_expression(uint8_t slot);

/// @brief The ride's end, after the scroll: the held notes moved as one `MoveNotes` to the rows now under their pads,
///        the presses carried with them, the step keeping the scroll after.
/// @return The error a press met: its note found no row (no room), the press let go.
[[nodiscard]] std::optional<Error> end_held_notes_ride(project::ClipAddress clip);

/// @brief @p scroll, the clip view's scroll of @p clip's rows, with the held notes riding it.
/// @return The error a held note's ride met.
// TODO(c++26): take std::function_ref<void()> once the device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1
// does not).
template <typename Scroll>
[[nodiscard]] std::optional<Error> ride_held_notes(project::ClipAddress clip, Scroll&& scroll) {
	begin_held_notes_ride();
	std::forward<Scroll>(scroll)();
	return end_held_notes_ride(clip);
}

/// @}

} // namespace deluge::gui::shell_host
