#include "music/scale_changes.h"

#include "music/degree_letters.h"
#include "music/pitch.h"

namespace deluge::music {

ScaleChange mode_rotation(PitchClassSet mode, int32_t steps) {
	const int32_t count = mode.count();
	ScaleChange change;
	change.source = mode;
	const int32_t rotation = (steps % count + count) % count;
	const int32_t new_root = mode.at(static_cast<uint8_t>(rotation));
	for (int32_t i = 0; i < count; i++) {
		int32_t shift =
		    (mode.at(static_cast<uint8_t>((i + rotation) % count)) - new_root) - mode.at(static_cast<uint8_t>(i));
		if (i >= count - rotation) {
			shift += kStepsPerOctave;
		}
		change.offsets[static_cast<uint8_t>(i)] = static_cast<int8_t>(shift);
	}
	change.target = change.apply_to(change.source);
	return change;
}

InKeyTranspose in_key_transpose(PitchClassSet mode, int32_t steps) {
	const int32_t count = mode.count();
	int32_t octaves = 0;
	int32_t root_index = 0;
	if (steps < 0) {
		octaves = ((steps + 1) / count) - 1;
		root_index = ((steps + 1) % count) + count - 1;
	}
	else {
		octaves = steps / count;
		root_index = steps % count;
	}
	return {.change = mode_rotation(mode, steps),
	        .semitones = octave_steps(octaves) + mode.at(static_cast<uint8_t>(root_index))};
}

ScaleChange degree_change(PitchClassSet mode, uint8_t degree, int8_t by) {
	ScaleChange change;
	change.source = mode;
	change.offsets[degree] = static_cast<int8_t>(change.offsets[degree] + by);
	change.target = change.apply_to(change.source);
	return change;
}

std::optional<ScaleChange> scale_change_to(const MusicalKey& key, PitchClassSet target, NotesInUse in_use,
                                           ScaleMapper& mapper) {
	target.add(0);
	if (std::optional<ScaleChange> by_letter = letter_change(key, target)) {
		return by_letter;
	}
	// Always count the root as present, so that cycling scales never moves it. The actual notes are used, never the
	// whole scale, so that changes stay reversible across sizes.
	in_use.anchors.add(0);
	const bool nothing_needs_to_move =
	    in_use.pitches.is_subset_of(target) && in_use.pitches.count() > key.modeNotes.count();
	ScaleChange change;
	if (nothing_needs_to_move || in_use.anchors.scale_size() > target.scale_size()) {
		change.source = key.modeNotes;
		change.target = target;
		return change;
	}
	if (!mapper.computeChangeFrom(in_use.anchors, key.modeNotes, target, change)) {
		return std::nullopt;
	}
	return change;
}

} // namespace deluge::music
