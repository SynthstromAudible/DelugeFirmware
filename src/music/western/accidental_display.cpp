#include "music/western/accidental_display.h"
#include "music/pitch.h"
#include "music/western/spelling.h"
#include <cstdint>
#include <optional>

namespace deluge::music::western {

std::optional<PitchRange> hidden_pitches(const SpelledKey& key, int32_t row_pitch) {
	const int32_t step = key.flats() ? -1 : 1;
	int32_t next = row_pitch + step;
	for (int32_t i = 0; i < kStepsPerOctave && !is_in_key(key.key, next); i++) {
		next += step;
	}
	const PitchRange range = key.flats() ? PitchRange{next + 1, row_pitch - 1} : PitchRange{row_pitch + 1, next - 1};
	if (range.first > range.last) {
		return std::nullopt;
	}
	return range;
}

int32_t pressed_pitch(int32_t row_pitch, const SquareNotes& square) {
	if (square.row_note || square.hidden_pitches_with_note.empty()) {
		return row_pitch;
	}
	return square.hidden_pitches_with_note.front();
}

} // namespace deluge::music::western
