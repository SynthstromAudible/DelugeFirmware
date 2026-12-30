#include "model/edits/square.h"

#include "model/note/note.h"
#include "model/note/note_row.h"
import std.compat;

namespace deluge::edits {

Square classify_square(NoteRow& row, int32_t loop_length, int32_t start, int32_t width, bool allow_tails) {
	if (row.notes().empty()) {
		return {};
	}
	// The last note to begin before the square's right edge
	int32_t i = row.notes().first_at_or_after(start + width) - 1;
	Note* note = row.write_notes().try_get(i);
	if (note != nullptr && note->pos >= start) {
		Square square{.kind = SquareKind::HEAD, .first = note->pos, .last = note->pos};
		for (i--; i >= 0 && row.notes()[i].pos >= start; i--) {
			square.first = row.notes()[i].pos;
			square.kind = SquareKind::BLURRED;
		}
		return square;
	}
	// The note before the square, or the last note wrapping round
	const bool wrapping = i == -1;
	if (wrapping) {
		note = row.write_notes().try_get_last();
	}
	int32_t note_end = note->pos + note->length;
	if (wrapping) {
		note_end -= loop_length;
	}
	SquareKind kind = SquareKind::EXTENDABLE;
	if (note_end > start) {
		kind = allow_tails ? SquareKind::TAIL : SquareKind::TAIL_CUT;
	}
	return {.kind = kind, .first = note->pos, .last = note->pos, .note_end = note_end};
}

} // namespace deluge::edits
