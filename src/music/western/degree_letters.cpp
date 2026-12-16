module;

#include "base/panic.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <variant>

module deluge.music;

namespace deluge::music::western {

namespace {

constexpr int32_t kMaxAlteration = 2;
constexpr int32_t kInfeasible = std::numeric_limits<int32_t>::max();
/// Added for each note sharing its letter with the one below, so that one letter per note wins whenever it is about as
/// close to the major scale (blues: 1 b3 4 b5 5 b7 costs 30 + 8, against 43 for 1 #2 #3 #4 5 b7).
constexpr int32_t kSharingPenalty = 8;

/// The cheapest letters for a scale's notes: a depth-first search over non-decreasing letters.
class LetterSearch {
public:
	LetterSearch(const std::array<uint8_t, 7>& notes, int32_t count) : notes_(notes), count_(count) {}

	/// @return The best letters per note index, or none when no spelling fits.
	[[nodiscard]] std::optional<std::array<uint8_t, 7>> run() {
		chosen_[0] = 0; // the root is always the 1st
		search(1, 0);
		if (best_cost_ == kInfeasible) {
			return std::nullopt;
		}
		return best_;
	}

private:
	void search(int32_t index, int32_t cost) {
		if (cost >= best_cost_) {
			return; // strictly better only: of equal ones, the first (lowest letters) wins
		}
		if (index == count_) {
			best_cost_ = cost;
			best_ = chosen_;
			return;
		}
		const uint8_t previous = chosen_[index - 1];
		// Letters never decrease, the root's is its alone, and at most two notes share one
		for (uint8_t letter = previous == 0 ? 1 : previous; letter <= 6; letter++) {
			const bool shares = letter == previous;
			if (shares && index >= 2 && chosen_[index - 2] == letter) {
				continue;
			}
			const int32_t alteration = notes_[index] - major_note(letter);
			if (std::abs(alteration) > kMaxAlteration) {
				continue;
			}
			// Sharps cost slightly more than flats, so b3 beats #2 and b7 beats #6
			const int32_t step =
			    (alteration < 0 ? -alteration * 10 : alteration * 10 + 1) + (shares ? kSharingPenalty : 0);
			chosen_[index] = letter;
			search(index + 1, cost + step);
		}
	}

	std::array<uint8_t, 7> notes_;
	int32_t count_;
	std::array<uint8_t, 7> chosen_{};
	std::array<uint8_t, 7> best_{};
	int32_t best_cost_ = kInfeasible;
};

} // namespace

std::optional<DegreeLetters> degree_letters(PitchClassSet scale) {
	scale.add(0);
	const int32_t count = scale.count();
	if (count > 7) {
		return std::nullopt;
	}
	std::array<uint8_t, 7> notes{};
	for (int32_t i = 0; i < count; i++) {
		notes[i] = scale.at(static_cast<uint8_t>(i));
	}
	DegreeLetters letters{};
	if (count == 1 || count == 7) {
		for (int32_t i = 0; i < count; i++) {
			letters[notes[i]] = static_cast<uint8_t>(i); // seven notes: one per letter
		}
		return letters;
	}
	const std::optional<std::array<uint8_t, 7>> best = LetterSearch{notes, count}.run();
	if (!best) {
		return std::nullopt;
	}
	letters[0] = 0;
	for (int32_t i = 1; i < count; i++) {
		letters[notes[i]] = (*best)[i];
	}
	return letters;
}

uint8_t spell_letter(uint8_t interval, Spelling spelling) {
	uint8_t letter = 0;
	if (spelling == Spelling::Flats) {
		while (major_note(letter) < interval) {
			letter++;
		}
	}
	else {
		while (letter < 6 && major_note(letter + 1) <= interval) {
			letter++;
		}
	}
	return letter;
}

LetterNotes letter_notes(const DegreeLetters& letters) {
	LetterNotes notes{};
	for (uint8_t interval = 0; interval < kStepsPerOctave; interval++) {
		const std::optional<uint8_t> letter = letters[interval];
		if (!letter) {
			continue;
		}
		std::optional<uint8_t>& primary = notes.primary[*letter];
		if (!primary) {
			primary = interval;
			continue;
		}
		// Two notes: the primary is the one nearer the major scale's, the lower one if equally near
		const uint8_t other = *primary;
		const int32_t major = major_note(*letter);
		if (std::abs(interval - major) < std::abs(other - major)) {
			primary = interval;
			notes.secondary[*letter] = other;
		}
		else {
			notes.secondary[*letter] = interval;
		}
	}
	return notes;
}

std::optional<ScaleChange> letter_change(const Key& key, PitchClassSet target) {
	target.add(0);
	const std::optional<DegreeLetters> source_letters = degree_letters(key.mode);
	const std::optional<DegreeLetters> target_letters = degree_letters(target);
	if (!source_letters || !target_letters) {
		return std::nullopt;
	}
	const LetterNotes target_notes = letter_notes(*target_letters);
	return ScaleChange{key.mode, target,
	                   LetterMapping{
	                       .source_spelling = spelling_of(key),
	                       .source_letter = *source_letters,
	                       .source_primary = letter_notes(*source_letters).primary,
	                       .target_primary = target_notes.primary,
	                       .target_second = target_notes.secondary,
	                   }};
}

} // namespace deluge::music::western
