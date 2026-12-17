#include "util/string.h"

#include "hid/display/display.h" // the global `display` (was previously seen transitively via lookuptables.h)
#include "printf.h"
#include "util/c_string.h" // intToHex
#include "util/etl_string.h"
#include "util/lookuptables/lookuptables.h"
#include "util/try.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <expected>
#include <string>
#include <strings.h> // strncasecmp
#include <system_error>

extern "C" {
#include "util/cfunctions.h" // intToString, floatToString
}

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
	char* ptr = D_TRY_CATCH(deluge::to_chars(buffer.data(), buffer.data() + buffer.size(), number, precision), error, {
		return std::string{}; // should never happen, 64 characters should be enough to render any float
	});

	return std::string{buffer.data(), ptr};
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

bool caselessEquals(std::string_view a, std::string_view b) {
	size_t n = a.size();
	if (b.size() != n) {
		return false;
	}
	return strncasecmp(a.data(), b.data(), n) == 0;
}

void appendInt(etl::istring& out, int32_t number, int32_t minDigits) {
	char buf[16]; // int32 is at most 11 chars (sign + 10 digits) + null; minDigits padding is bounded by callers.
	intToString(number, buf, minDigits);
	out.append(buf, std::strlen(buf));
}

void appendHex(etl::istring& out, uint32_t number, int32_t minDigits) {
	char buf[16]; // up to 8 hex digits + null.
	intToHex(number, buf, minDigits);
	out.append(buf, std::strlen(buf));
}

void appendFloat(etl::istring& out, float number, int32_t minDecimals, int32_t maxDecimals) {
	char buf[32]; // integer part + '.' + fractional digits, or "inf"/"-...".
	floatToString(number, buf, minDecimals, maxDecimals);
	out.append(buf, std::strlen(buf));
}

void removeSpaces(etl::istring& s) {
	size_t write = 0;
	for (size_t read = 0; read < s.size(); ++read) {
		if (std::isspace(static_cast<unsigned char>(s[read])) == 0) {
			s[write++] = s[read];
		}
	}
	s.resize(write);
}

bool isValidUtf8(std::string_view text) {
	const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
	const size_t size = text.size();

	size_t i = 0;
	while (i < size) {
		const unsigned char lead = bytes[i];

		// The lead byte fixes the sequence length AND, in four cases, narrows the range its FIRST
		// trailing byte may take. That narrowing is what rejects an overlong encoding (0xE0, 0xF0), a
		// surrogate (0xED) and a code point past U+10FFFF (0xF4) without decoding anything. Every
		// remaining trailing byte is just 10xxxxxx.
		size_t length = 0;
		unsigned char firstTrailingLow = 0x80U;
		unsigned char firstTrailingHigh = 0xBFU;
		if (lead < 0x80U) {
			length = 1; // ASCII
		}
		else if (lead >= 0xC2U && lead <= 0xDFU) {
			length = 2; // 0xC0/0xC1 are excluded: they could only encode an overlong ASCII byte
		}
		else if (lead == 0xE0U) {
			length = 3;
			firstTrailingLow = 0xA0U; // no overlong
		}
		else if (lead == 0xEDU) {
			length = 3;
			firstTrailingHigh = 0x9FU; // no surrogate (U+D800..U+DFFF)
		}
		else if (lead >= 0xE1U && lead <= 0xEFU) {
			length = 3;
		}
		else if (lead == 0xF0U) {
			length = 4;
			firstTrailingLow = 0x90U; // no overlong
		}
		else if (lead == 0xF4U) {
			length = 4;
			firstTrailingHigh = 0x8FU; // nothing past U+10FFFF
		}
		else if (lead >= 0xF1U && lead <= 0xF3U) {
			length = 4;
		}
		else {
			return false; // a stray continuation byte, or a lead byte no sequence can start with
		}

		if (i + length > size) {
			return false; // truncated
		}
		if (length > 1 && (bytes[i + 1] < firstTrailingLow || bytes[i + 1] > firstTrailingHigh)) {
			return false;
		}
		for (size_t trailing = 2; trailing < length; trailing++) {
			if ((bytes[i + trailing] & 0xC0U) != 0x80U) {
				return false;
			}
		}
		i += length;
	}
	return true;
}

} // namespace deluge::string
