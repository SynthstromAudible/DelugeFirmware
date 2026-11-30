#include "music/scale_change.h"
#include "music/note_set.h"

namespace deluge::music {

NoteSet ScaleChange::applyTo(NoteSet notes) const {
	NoteSet newSet;
	for (int i = 0; i < source.count(); i++) {
		uint8_t note = source[i];
		if (notes.has(note)) {
			newSet.add(note + degreeOffset[i]);
		}
	}
	return newSet;
}

bool ScaleChange::is_identity() const {
	if (letter_mapping) {
		return false;
	}
	for (int8_t offset : degreeOffset) {
		if (offset != 0) {
			return false;
		}
	}
	return true;
}

} // namespace deluge::music
