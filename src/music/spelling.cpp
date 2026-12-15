#include "music/spelling.h"

#include "music/pitch.h"

namespace deluge::music {

bool prefers_flats(const MusicalKey& key) {
	// The relative major's tonic is t semitones above the root when the key's notes are the major scale started there.
	PitchClassSet major{0, 2, 4, 5, 7, 9, 11};
	int32_t t = key.modeNotes.majorness() >= 0 ? 0 : 3;
	for (uint8_t candidate = 0; candidate < kStepsPerOctave; candidate++) {
		if (major.rotated(candidate) == key.modeNotes) {
			t = candidate;
			break;
		}
	}
	const int32_t tonic = pitch_class(key.rootNote + t);
	const int32_t fifths = pitch_class(tonic * 7);
	return fifths > 6; // C (none) and F#/Gb (6 either way) count as sharps
}

bool is_in_key(const MusicalKey& key, int32_t note) {
	return key.modeNotes.contains(static_cast<int8_t>(key.intervalOf(note)));
}

int32_t accidental_anchor(const MusicalKey& key, int32_t note, Spelling spelling) {
	const int32_t step = spelling == Spelling::Flats ? 1 : -1;
	for (int32_t i = 0; i < kStepsPerOctave && !is_in_key(key, note); i++) {
		note += step;
	}
	return note;
}

} // namespace deluge::music
