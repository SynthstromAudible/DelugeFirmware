#include "music/musical_key.h"
#include "music/pitch.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace deluge::music {

MusicalKey::MusicalKey() {
	modeNotes.add(0);
	rootNote = 0;
}

namespace {

/// @brief The step of degree @p degree of @p mode, which has at least @p degree + 1 steps.
int32_t step_at(PitchClassSet mode, int32_t degree) {
	return mode.at(static_cast<uint8_t>(degree));
}

/// @brief The degree of the highest step of @p mode at or below @p pc (0 when only the root is).
int32_t position_within_octave(PitchClassSet mode, int32_t pc) {
	int32_t position = 0;
	int32_t degree = 0;
	for (const uint8_t step : mode) {
		if (step > pc) {
			break;
		}
		position = degree++;
	}
	return position;
}

} // namespace

uint8_t MusicalKey::intervalOf(int32_t noteCode) const {
	return pitch_class(noteCode - rootNote);
}

int8_t MusicalKey::degreeOf(int32_t noteCode) const {
	const std::optional<uint8_t> degree = modeNotes.degree_of(intervalOf(noteCode));
	return degree ? static_cast<int8_t>(*degree) : int8_t{-1};
}

int32_t MusicalKey::getYVisualFromYNote(int32_t yNote, bool inKeyMode) const {
	if (!inKeyMode) {
		return yNote;
	}
	int32_t yNoteRelativeToRoot = yNote - rootNote;
	const uint8_t yNoteWithinOctave = pitch_class(yNoteRelativeToRoot);
	const int32_t octave = octave_of(yNoteRelativeToRoot);

	const int32_t yVisualWithinOctave = position_within_octave(modeNotes, yNoteWithinOctave);
	return yVisualWithinOctave + octave * modeNotes.count() + rootNote;
}

int32_t MusicalKey::getYNoteFromYVisual(int32_t yVisual, bool inKeyMode) const {
	if (!inKeyMode) {
		return yVisual;
	}
	int32_t yVisualRelativeToRoot = yVisual - rootNote;
	int32_t yVisualWithinOctave = yVisualRelativeToRoot % modeNotes.count();
	if (yVisualWithinOctave < 0) {
		yVisualWithinOctave += modeNotes.count();
	}

	int32_t octave = (yVisualRelativeToRoot - yVisualWithinOctave) / modeNotes.count();

	int32_t yNoteWithinOctave = step_at(modeNotes, yVisualWithinOctave);
	return shift_octaves(yNoteWithinOctave, octave) + rootNote;
}

int32_t MusicalKey::incrementYNoteInKey(int32_t yNote, int32_t increment, bool inOctave) const {
	auto inc = std::clamp<int32_t>(increment, -1, 1);
	auto num_scale_notes = modeNotes.count();
	int32_t y_note_relative_to_root = yNote - rootNote;
	const uint8_t y_note_within_octave = pitch_class(y_note_relative_to_root);
	int32_t octave = octave_of(y_note_relative_to_root);
	int32_t y_visual_within_octave = position_within_octave(modeNotes, y_note_within_octave);
	if (inOctave) {
		y_visual_within_octave = (y_visual_within_octave + inc) % num_scale_notes;
		if (y_visual_within_octave < 0) {
			y_visual_within_octave = y_visual_within_octave + num_scale_notes;
		}
	}
	else {
		y_visual_within_octave = y_visual_within_octave + inc;
		if (y_visual_within_octave >= num_scale_notes) {
			y_visual_within_octave = y_visual_within_octave - num_scale_notes;
			octave++;
		}
		else if (y_visual_within_octave < 0) {
			y_visual_within_octave = y_visual_within_octave + num_scale_notes;
			octave--;
		}
	}
	return shift_octaves(step_at(modeNotes, y_visual_within_octave), octave) + rootNote;
}

int32_t MusicalKey::incrementYNoteInKey(int32_t yNote, int32_t increment, bool inOctave, bool inKey) const {
	return inKey ? incrementYNoteInKey(yNote, increment, inOctave) : incrementYNoteNoKey(yNote, increment, inOctave);
}

int32_t MusicalKey::incrementYNoteNoKey(int32_t yNote, int32_t increment, bool inOctave) const {
	auto inc = std::clamp<int32_t>(increment, -1, 1);
	if (!inOctave) {
		return yNote + inc;
	}
	const int32_t y_note_relative_to_root = yNote - rootNote;
	const int32_t octave = octave_of(y_note_relative_to_root);
	const uint8_t y_note_within_octave = pitch_class(pitch_class(y_note_relative_to_root) + inc);
	return shift_octaves(y_note_within_octave, octave) + rootNote;
}

bool MusicalKey::mayMoveModeNote(int16_t yVisualWithinOctave, int8_t newOffset) const {
	// If it's the root note and moving down, special criteria
	if (yVisualWithinOctave == 0 && newOffset == -1) {
		return (step_at(modeNotes, modeNotes.count() - 1)
		        < kStepsPerOctave - 1); // May only move down if the top note isn't directly below the root
	}

	else {
		return ((newOffset == 1 &&                                             // We're moving up and
		         step_at(modeNotes, yVisualWithinOctave) < kStepsPerOctave - 1 // We're not at the top step and
		         && (yVisualWithinOctave == modeNotes.count() - 1
		             || // Either we're the top note, so don't need to check for a higher neighbour
		             step_at(modeNotes, yVisualWithinOctave + 1)
		                 > step_at(modeNotes, yVisualWithinOctave) + 1) // Or space to move up
		         )
		        || (newOffset == -1 &&                          // We're moving down and
		            step_at(modeNotes, yVisualWithinOctave) > 1 // We're not already at the bottom (apart from root) and
		            && step_at(modeNotes, yVisualWithinOctave - 1)
		                   < step_at(modeNotes, yVisualWithinOctave) - 1 // space to move down
		            ));
	}
}

ScaleChoice MusicalKey::getCurrentScale() const {
	if (const std::optional<ScaleId> preset = built_in_scales().match(modeNotes)) {
		return *preset;
	}
	return UserScale{};
}

} // namespace deluge::music
