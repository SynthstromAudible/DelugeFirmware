module;

#include <array>
#include <cstdint>
#include <optional>

export module deluge.music:western.letter_mapping;

import :pitch;
import :western.spelling;

export namespace deluge::music::western {

/// @brief The diatonic letter (0..6: the 1st to the 7th) of each interval of a scale; none for intervals not in it.
using DegreeLetters = std::array<std::optional<uint8_t>, kStepsPerOctave>;

/// @brief For each letter 0..6, an interval of a scale with that letter; none where the scale has none.
using LetterIntervals = std::array<std::optional<uint8_t>, 7>;

/// @brief How a ScaleChange maps notes when it goes by degree letter (degree_letters.h) rather than by scale degree.
///
/// Intervals are semitones above the root.
struct LetterMapping {
	/// How an anchor outside the source scale is spelled, and so which letter it has.
	Spelling source_spelling = Spelling::Sharps;
	/// The source scale's letters.
	DegreeLetters source_letter{};
	/// For each letter, the source scale's (primary) note with it.
	LetterIntervals source_primary{};
	/// For each letter, the target scale's (primary) note with it.
	LetterIntervals target_primary{};
	/// For each letter, the target scale's second note with it, where two share it.
	LetterIntervals target_second{};
};

} // namespace deluge::music::western
