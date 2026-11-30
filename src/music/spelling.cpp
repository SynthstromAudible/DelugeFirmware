#include "music/spelling.h"

#include "music/modulo.h"

namespace deluge::music {

bool prefers_flats(const MusicalKey& key) {
	// The relative major's tonic is t semitones above the root when the key's notes are the major scale started there.
	NoteSet major{0, 2, 4, 5, 7, 9, 11};
	int32_t t = key.modeNotes.majorness() >= 0 ? 0 : 3;
	for (int32_t candidate = 0; candidate < 12; candidate++) {
		if (major.modulateByOffset(candidate) == key.modeNotes) {
			t = candidate;
			break;
		}
	}
	const int32_t tonic = detail::mod(key.rootNote + t, 12);
	const int32_t fifths = (tonic * 7) % 12;
	return fifths > 6; // C (none) and F#/Gb (6 either way) count as sharps
}

bool is_in_key(const MusicalKey& key, int32_t note) {
	return key.modeNotes.has(static_cast<int8_t>(key.intervalOf(note)));
}

int32_t accidental_anchor(const MusicalKey& key, int32_t note, Spelling spelling) {
	const int32_t step = spelling == Spelling::Flats ? 1 : -1;
	for (int32_t i = 0; i < 12 && !is_in_key(key, note); i++) {
		note += step;
	}
	return note;
}

} // namespace deluge::music
