module deluge.storage.files.name_order;

import std.compat;
import deluge.base.text.ascii;

namespace deluge::storage::files {
namespace {

using deluge::base::text::is_digit;
using deluge::base::text::to_lower;

/// A note name read at the start of a text: its key in pitch order and how many characters it spans.
struct NoteAt {
	int64_t key;
	std::size_t length;
};

/// Octave numbers saturate here: far above any real octave, far below where the key would overflow.
constexpr int64_t kOctaveCap = 1'000'000;

/// The note name at the start of @p text, if one is there. The key is 36 per octave and 3 per letter (C to B), with a
/// flat one below its letter and a sharp one above, so C#3 sorts before Db3 and E#3 before F3.
std::optional<NoteAt> note_at(std::string_view text) {
	const char letter = to_lower(text.front());
	if (letter < 'a' || letter > 'g') {
		return std::nullopt;
	}
	int64_t key = static_cast<int64_t>((letter - 'a' + 5) % 7) * 3; // c d e f g a b → 0 to 6
	std::size_t i = 1;
	if (i < text.size() && to_lower(text[i]) == 'b') {
		--key;
		++i;
	}
	else if (i < text.size() && text[i] == '#') {
		++key;
		++i;
	}
	const bool negative = i < text.size() && text[i] == '-';
	if (negative) {
		++i;
	}
	if (i >= text.size() || !is_digit(text[i])) {
		return std::nullopt;
	}
	int64_t octave = 0;
	for (; i < text.size() && is_digit(text[i]); ++i) {
		octave = std::min(octave * 10 + (text[i] - '0'), kOctaveCap);
	}
	key += 36 * (negative ? -octave : octave);
	return NoteAt{.key = key, .length = i};
}

/// The run of digits at the start of @p text.
std::string_view digit_run(std::string_view text) {
	return text.substr(0, static_cast<std::size_t>(std::ranges::find_if_not(text, is_digit) - text.begin()));
}

/// Two digit runs by value, at any length: fewer significant digits is smaller, then digit by digit.
std::strong_ordering compare_numbers(std::string_view a, std::string_view b) {
	const auto significant = [](std::string_view digits) {
		return digits.substr(std::min(digits.find_first_not_of('0'), digits.size()));
	};
	const std::string_view sa = significant(a);
	const std::string_view sb = significant(b);
	if (const auto by_length = sa.size() <=> sb.size(); by_length != 0) {
		return by_length;
	}
	return sa.compare(sb) <=> 0;
}

/// The order of the pieces at the fronts of two names: decided, or nothing when they are equal, in which case both
/// have been consumed.
using Piece = std::optional<std::weak_ordering>;

/// The digit runs at the fronts of @p a and @p b, by value. Equal values are consumed, and the first pair padded
/// differently sets @p tie: the longer run has more zeros, so it sorts first.
Piece compare_digit_runs(std::string_view& a, std::string_view& b, std::weak_ordering& tie) {
	const std::string_view run_a = digit_run(a);
	const std::string_view run_b = digit_run(b);
	if (const auto by_value = compare_numbers(run_a, run_b); by_value != 0) {
		return by_value;
	}
	if (tie == 0) {
		tie = run_b.size() <=> run_a.size();
	}
	a.remove_prefix(run_a.size());
	b.remove_prefix(run_b.size());
	return std::nullopt;
}

/// Two spellings of one pitch ("C03" and "C3", "C-0" and "C00"): the longer first, as a digit run with more zeros
/// is, then character by character ignoring case.
std::weak_ordering compare_spellings(std::string_view a, std::string_view b) {
	if (const auto by_length = b.size() <=> a.size(); by_length != 0) {
		return by_length;
	}
	return std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
		return static_cast<unsigned char>(to_lower(x)) <=> static_cast<unsigned char>(to_lower(y));
	});
}

/// The note names at the fronts of @p a and @p b, at least one of which is a note: a note sorts before text that is
/// not one, and two notes by pitch. Equal pitches are consumed, and the first spelled differently sets @p tie.
Piece compare_notes(std::optional<NoteAt> note_a, std::optional<NoteAt> note_b, std::string_view& a,
                    std::string_view& b, std::weak_ordering& tie) {
	if (!note_a) {
		return std::weak_ordering::greater;
	}
	if (!note_b) {
		return std::weak_ordering::less;
	}
	if (note_a->key != note_b->key) {
		return note_a->key <=> note_b->key;
	}
	if (tie == 0) {
		tie = compare_spellings(a.substr(0, note_a->length), b.substr(0, note_b->length));
	}
	a.remove_prefix(note_a->length);
	b.remove_prefix(note_b->length);
	return std::nullopt;
}

/// The characters at the fronts of @p a and @p b, ignoring case: '.' and then '_' sort first, the rest as unsigned
/// bytes. Equal characters are consumed.
Piece compare_characters(std::string_view& a, std::string_view& b) {
	const char ca = to_lower(a.front());
	const char cb = to_lower(b.front());
	if (ca == cb) {
		a.remove_prefix(1);
		b.remove_prefix(1);
		return std::nullopt;
	}
	for (const char first : {'.', '_'}) {
		if (ca == first) {
			return std::weak_ordering::less;
		}
		if (cb == first) {
			return std::weak_ordering::greater;
		}
	}
	return static_cast<unsigned char>(ca) <=> static_cast<unsigned char>(cb);
}

/// The pieces at the fronts of @p a and @p b, both non-empty: digit runs, note names when @p order reads them, or
/// single characters.
Piece compare_piece(std::string_view& a, std::string_view& b, NameOrder order, std::weak_ordering& tie) {
	if (is_digit(a.front()) && is_digit(b.front())) {
		return compare_digit_runs(a, b, tie);
	}
	if (order.note_names) {
		const std::optional<NoteAt> note_a = note_at(a);
		const std::optional<NoteAt> note_b = note_at(b);
		if (note_a || note_b) {
			return compare_notes(note_a, note_b, a, b, tie);
		}
	}
	return compare_characters(a, b);
}

} // namespace

std::weak_ordering compare_names(std::string_view a, std::string_view b, NameOrder order) {
	std::weak_ordering tie =
	    std::weak_ordering::equivalent; // set by the first equal numbers or pitches spelled differently
	while (!a.empty() && !b.empty()) {
		if (const Piece decided = compare_piece(a, b, order, tie)) {
			return *decided;
		}
	}
	if (a.empty() && b.empty()) {
		return tie;
	}
	return a.empty() ? std::weak_ordering::less : std::weak_ordering::greater;
}

} // namespace deluge::storage::files
