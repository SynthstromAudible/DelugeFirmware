#include "util/string.h"
#include "definitions_cxx.hpp"
#include "printf.h"
#include "util/etl_string.h"
#include "util/lookuptables/note_letters.h"

#include <etl/string.h>

import std.compat;
import deluge.music.western;
import deluge.base.text.number_format;

extern "C" {}

namespace deluge {
std::expected<char*, std::errc> to_chars(char* first, char* last, float value, int precision) {
	if (first >= last) {
		return std::unexpected{std::errc::no_buffer_space};
	}

	size_t buffer_size = last - first;

	std::array<char, 16> format;
	snprintf_(format.data(), format.size(), "%%.%df", precision);

	int written = snprintf_(first, buffer_size, format.data(), value);
	if (written < 0 || static_cast<size_t>(written) >= buffer_size) {
		return std::unexpected{std::errc::no_buffer_space};
	}
	return first + written;
}
} // namespace deluge

namespace deluge::string {
std::string fromInt(int32_t number, size_t min_num_digits) {
	// The digits are formatted here rather than by std::to_string: the recorder's file naming reaches this from the
	// audio tier, and the C++ library's formatting helpers may be linked from code that runs in SDRAM.
	const bool negative = number < 0;
	uint32_t magnitude = negative ? 0U - static_cast<uint32_t>(number) : static_cast<uint32_t>(number);
	std::array<char, 10> reversed{}; // UINT32_MAX has ten digits
	size_t count = 0;
	do {
		reversed[count++] = static_cast<char>('0' + (magnitude % 10));
		magnitude /= 10;
	} while (magnitude != 0);

	std::string result;
	result.reserve(1 + std::max(count, min_num_digits));
	if (negative) {
		result.push_back('-');
	}
	if (count < min_num_digits) {
		result.append(min_num_digits - count, '0');
	}
	while (count != 0) {
		result.push_back(reversed[--count]);
	}
	return result;
}

std::string fromFloat(float number, int32_t precision) {
	std::array<char, 64> buffer;
	// 64 characters hold any float at any precision this is asked for.
	const auto end = deluge::to_chars(buffer.data(), buffer.data() + buffer.size(), number, precision);
	if (!end) {
		return std::string{};
	}
	return std::string{buffer.data(), *end};
}

std::string fromSlot(int32_t slot, int32_t subSlot, size_t minNumDigits) {
	std::string buffer = fromInt(slot, minNumDigits);
	if (subSlot != -1) {
		buffer.push_back(static_cast<char>(subSlot + 'A'));
	}
	return buffer;
}

std::string fromNoteCode(int32_t noteCode, size_t* getLengthWithoutDot, bool appendOctaveNo,
                         deluge::music::western::Spelling spelling) {
	std::string output;
	// Floor division / positive modulo so negative note codes land in the right octave
	int32_t noteCodeWithinOctave = noteCode % 12;
	int32_t octave = noteCode / 12 - 2;
	if (noteCodeWithinOctave < 0) {
		noteCodeWithinOctave += 12;
		octave--;
	}

	const bool sharps = spelling == deluge::music::western::Spelling::Sharps;
	output += sharps ? noteCodeToNoteLetter[noteCodeWithinOctave] : noteCodeToNoteLetterFlats[noteCodeWithinOctave];
	if (noteCodeIsSharp[noteCodeWithinOctave]) {
		output += sharps ? '#' : FLAT_CHAR;
	}
	if (appendOctaveNo) {
		output += std::to_string(octave);
	}

	if (getLengthWithoutDot != nullptr) {
		*getLengthWithoutDot = noteCodeIsSharp[noteCodeWithinOctave] ? output.length() - 1 : output.length();
	}
	return output;
}

std::string noteNameForFileName(int32_t noteCode, deluge::music::western::Spelling spelling, bool appendOctave) {
	std::string name = fromNoteCode(noteCode, nullptr, appendOctave, spelling);
	std::ranges::replace(name, FLAT_CHAR, 'b');
	return name;
}

void appendInt(etl::istring& out, int32_t number, int32_t minDigits) {
	std::array<char, 16> buf{}; // int32 is at most 11 chars (sign + 10 digits) + null; minDigits padding is bounded by
	                            // callers.
	const std::string_view text = deluge::base::text::format_int(buf, number, minDigits);
	out.append(text.data(), text.size());
}

void appendFloat(etl::istring& out, float number, int32_t minDecimals, int32_t maxDecimals) {
	std::array<char, 64> buf{}; // the widest finite float in fixed notation, its decimals and the terminator
	const std::string_view text = deluge::base::text::format_fixed(buf, number, minDecimals, maxDecimals);
	out.append(text.data(), text.size());
}

} // namespace deluge::string
