module;

export module deluge.music:western.letter_mapping;
import std.compat;

import :pitch;
import :pitch_class_set;
import :western.spelling;

export namespace deluge::music::western {

/// @brief The diatonic letter (0..6: the 1st to the 7th) of each interval of a scale; none for intervals not in it.
using DegreeLetters = std::array<std::optional<uint8_t>, kStepsPerOctave>;

/// @brief For each letter 0..6, an interval of a scale with that letter; none where the scale has none.
using LetterIntervals = std::array<std::optional<uint8_t>, 7>;

/// @brief How a LetterChange maps notes: the source's and the target's notes by degree letter.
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

/// @brief A change of a key's scale by degree letter: each note moves to the target's note of its letter.
class LetterChange {
public:
	constexpr LetterChange(PitchClassSet source, PitchClassSet target, const LetterMapping& mapping)
	    : source_(source), target_(target), mapping_(mapping) {}

	/// @brief The scale the change applies to.
	[[nodiscard]] constexpr PitchClassSet source() const { return source_; }
	/// @brief The scale it makes.
	[[nodiscard]] constexpr PitchClassSet target() const { return target_; }
	/// @brief How each letter's notes map.
	[[nodiscard]] constexpr const LetterMapping& mapping() const { return mapping_; }

private:
	PitchClassSet source_;
	PitchClassSet target_;
	LetterMapping mapping_;
};

} // namespace deluge::music::western
