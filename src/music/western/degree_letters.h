#pragma once

#include "music/key.h"
#include "music/pitch_class_set.h"
#include "music/scale_change.h"
#include "music/western/letter_mapping.h"
#include "music/western/spelling.h"

#include <array>
#include <cstdint>
#include <optional>

namespace deluge::music::western {

/// @brief The diatonic letters of a scale's notes: which is its 1st, 2nd ... 7th.
///
/// A seven-note scale's notes are its letters in order. A smaller one's are the spelling nearest the major scale: each
/// note at most two semitones from the major scale's note of its letter, letters never decreasing, the root alone on
/// the 1st, at most two notes a letter (the blues scale's b5 and 5 share the 5th), flats preferred to sharps (b3 over
/// #2), and one letter per note preferred.
/// @param scale Intervals above the root; the root is counted whether or not @p scale has it.
/// @return The letters, or none for a scale of more than seven notes or one no spelling fits.
[[nodiscard]] std::optional<DegreeLetters> degree_letters(PitchClassSet scale);

/// @return The letter @p interval (0..11) is spelled with outside any scale: the major-scale letter at or below it in
///         Sharps, at or above it in Flats.
[[nodiscard]] uint8_t spell_letter(uint8_t interval, Spelling spelling);

/// @brief Each letter's notes in a scale.
struct LetterNotes {
	LetterIntervals primary;   ///< The note nearer the major scale's, the lower if equally near.
	LetterIntervals secondary; ///< The other, only where two notes share the letter.
};

/// @return @p letters' notes by letter.
[[nodiscard]] LetterNotes letter_notes(const DegreeLetters& letters);

/// @return The major scale's interval for @p letter (0..6).
[[nodiscard]] constexpr uint8_t major_note(uint8_t letter) {
	constexpr std::array<uint8_t, 7> kMajorNotes{0, 2, 4, 5, 7, 9, 11};
	return kMajorNotes.at(letter);
}

/// @brief The change that takes @p key's scale to @p target by degree letter (the 3rd to the 3rd, and so on).
/// @param target Intervals above the root; the root is added.
/// @return The change, or none when either scale has no letters (more than seven notes).
[[nodiscard]] std::optional<ScaleChange> letter_change(const Key& key, PitchClassSet target);

} // namespace deluge::music::western
