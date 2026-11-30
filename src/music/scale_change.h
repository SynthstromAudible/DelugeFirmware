#pragma once

#include "music/letter_mapping.h"
#include "music/note_set.h"

#include <optional>

namespace deluge::music {

class ScaleChange {
public:
	/** The source scale to which the ScaleChange applies.
	 */
	NoteSet source;
	NoteSet target;
	/// If set, notes are mapped by degree letter instead of by scale degree, and the degree offsets are unused.
	std::optional<LetterMapping> letter_mapping;

	/** Returns the number of semitones for a scale degree offset.
	 */
	int8_t operator[](uint8_t degree) const { return degreeOffset[degree]; }
	int8_t& operator[](uint8_t degree) { return degreeOffset[degree]; }
	/** Transposes a NoteSet according to the ScaleChange.
	 *
	 * For each scale degree of source, if the note exists in the
	 * notes, applies the semitone offset from the corresponding
	 * scale degree.
	 *
	 * If the NoteSet is not a subset of oldScale, all bets are off.
	 */
	NoteSet applyTo(NoteSet notes) const;

	/// @brief Whether no degree moves. With source != target this keeps every note's pitch and changes only the scale
	///        around them. A letter mapping always may move notes.
	[[nodiscard]] bool is_identity() const;

private:
	int8_t degreeOffset[kMaxScaleSize] = {0};
};

} // namespace deluge::music
