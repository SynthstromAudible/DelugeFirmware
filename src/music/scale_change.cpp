#include "music/scale_change.h"

#include <algorithm>

namespace deluge::music {

PitchClassSet ScaleChange::apply_to(PitchClassSet notes) const {
	PitchClassSet moved_notes;
	uint8_t degree = 0;
	for (const uint8_t note : source) {
		const int32_t moved = note + offsets[degree];
		if (notes.contains(note) && moved >= 0 && moved < PitchClassSet::kSize) {
			moved_notes.add(static_cast<uint8_t>(moved));
		}
		++degree;
	}
	return moved_notes;
}

bool ScaleChange::is_identity() const {
	return !letter_mapping && std::ranges::all_of(offsets, [](int8_t offset) { return offset == 0; });
}

} // namespace deluge::music
