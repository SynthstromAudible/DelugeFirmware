#pragma once

#include <cstdint>

class NoteRow;

namespace deluge::edits {

/// @brief What a press on a square of a row reaches: getSquareType's read, with nothing written.
enum class SquareKind : uint8_t {
	EMPTY,      ///< No note on the row: a press places one.
	HEAD,       ///< One note starts in the square.
	BLURRED,    ///< Several notes start in the square.
	TAIL,       ///< A note's tail reaches into the square, and the row allows tails.
	TAIL_CUT,   ///< A note's tail reaches into the square, and the row allows none: a place cuts it there.
	EXTENDABLE, ///< The square is empty after a note: a press places one, or, X held on a row with tails, lengthens it.
};

/// @brief A square's kind and the notes it names.
struct Square {
	SquareKind kind = SquareKind::EMPTY;
	int32_t first = -1;   ///< HEAD/BLURRED: the first note starting in the square; TAIL, TAIL_CUT, EXTENDABLE: the
	                      ///< note before it. Its position, or -1.
	int32_t last = -1;    ///< HEAD/BLURRED: the last note starting in the square; otherwise as @ref first.
	int32_t note_end = 0; ///< TAIL, TAIL_CUT, EXTENDABLE: where the note before ends, in the square's frame (a wrapped
	                      ///< last note's end less the loop length).
};

/// @brief What a press on [@p start, @p start + @p width) of @p row reaches.
/// @param row         The row.
/// @param loop_length The row's loop length, in ticks.
/// @param start       The square's start, in ticks.
/// @param width       The square's width, in ticks.
/// @param allow_tails Whether the row allows note tails.
/// @return The square's kind and notes.
[[nodiscard]] Square classify_square(NoteRow& row, int32_t loop_length, int32_t start, int32_t width, bool allow_tails);

} // namespace deluge::edits
