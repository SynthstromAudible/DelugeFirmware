module;

#include <concepts>
#include <cstdint>
#include <optional>
#include <span>

export module deluge.music:western.accidental_display;

import :western.spelling;

/// @file
/// @brief What a scale-mode clip's grid shows of its accidentals, and what a press on one means.
///
/// In a scale-mode clip the grid has rows only for the scale's notes, so an accidental has no row of its own: it is
/// drawn on the in-scale row it hangs off (below it in a sharp key, above it in a flat key), and a press there may be
/// for it. These are the decisions; a view draws and routes by them.

export namespace deluge::music::western {

/// @brief An inclusive range of pitches.
struct PitchRange {
	int32_t first;
	int32_t last;
	bool operator==(const PitchRange&) const = default;
};

/// @return The pitches drawn on the in-scale row at @p row_pitch: the semitones up to the next in-key pitch in a sharp
///         key, or down to the previous one in a flat key; none when there are none.
[[nodiscard]] std::optional<PitchRange> hidden_pitches(const SpelledKey& key, int32_t row_pitch);

/// @brief What one square of an in-scale row holds.
struct SquareNotes {
	bool row_note;                                     ///< The row's own pitch has a note here.
	std::span<const int32_t> hidden_pitches_with_note; ///< The hidden pitches with a note here, ascending.
};

/// @return The pitch a press on the square means: the row's own when it has a note there (it wins, as it is drawn),
///         else the lowest hidden pitch with one, else the row's own (a new note).
[[nodiscard]] int32_t pressed_pitch(int32_t row_pitch, const SquareNotes& square);

/// @brief A held note, as a semitone move sees it.
struct HeldNote {
	int32_t pitch;
	int32_t pos;
	int32_t length;
};

/// @return Whether every held note may move by @p direction semitones: none leaves the MIDI range, and none lands
///         where @p occupied says a note already is.
/// @param occupied Whether a note at (pitch, pos, length) would overlap one already there.
template <std::predicate<int32_t, int32_t, int32_t> Occupied>
[[nodiscard]] bool can_move_semitone(std::span<const HeldNote> held, int8_t direction, Occupied occupied) {
	for (const HeldNote& note : held) {
		const int32_t destination = note.pitch + direction;
		if (destination < 0 || destination > 127 || occupied(destination, note.pos, note.length)) {
			return false;
		}
	}
	return true;
}

} // namespace deluge::music::western
