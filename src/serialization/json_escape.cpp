/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "serialization/json_escape.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::serialization {
namespace {

constexpr char32_t kReplacement = 0xFFFD;

/// @brief A JSON string body being written, 7-bit.
class Escaped {
public:
	/// @brief Write one UTF-16 unit as `\uXXXX`.
	void unit(uint32_t unit) {
		static constexpr std::array<char, 16> kHex{'0', '1', '2', '3', '4', '5', '6', '7',
		                                           '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
		text_ += "\\u";
		for (int shift = 12; shift >= 0; shift -= 4) {
			text_ += kHex[(unit >> shift) & 0xF];
		}
	}
	/// @brief Write a code point as one unit, or a surrogate pair above U+FFFF.
	void code_point(char32_t code_point) {
		if (code_point > 0xFFFF) {
			const uint32_t offset = code_point - 0x10000;
			unit(0xD800 + (offset >> 10));
			unit(0xDC00 + (offset & 0x3FF));
			return;
		}
		unit(code_point);
	}
	/// @brief Write text that needs no escape.
	void raw(std::string_view text) { text_ += text; }
	/// @brief Write one character that needs no escape.
	void raw(char c) { text_ += c; }
	/// @brief The text written.
	[[nodiscard]] std::string take() && { return std::move(text_); }

private:
	std::string text_;
};

/// A decoded UTF-8 sequence: its code point and its length in bytes.
struct Decoded {
	char32_t code_point;
	size_t length;
};

/// The well-formed UTF-8 sequence at the start of @p text, if there is one (no overlong forms, no surrogates, nothing
/// above U+10FFFF).
std::optional<Decoded> decode(std::string_view text) {
	const auto lead = static_cast<uint8_t>(text[0]);
	size_t length = 0;
	char32_t code_point = 0;
	char32_t minimum = 0;
	if (lead >= 0xC2 && lead <= 0xDF) {
		length = 2;
		code_point = lead & 0x1F;
		minimum = 0x80;
	}
	else if (lead >= 0xE0 && lead <= 0xEF) {
		length = 3;
		code_point = lead & 0x0F;
		minimum = 0x800;
	}
	else if (lead >= 0xF0 && lead <= 0xF4) {
		length = 4;
		code_point = lead & 0x07;
		minimum = 0x10000;
	}
	else {
		return std::nullopt;
	}
	if (text.size() < length) {
		return std::nullopt;
	}
	for (size_t i = 1; i < length; i++) {
		const auto byte = static_cast<uint8_t>(text[i]);
		if ((byte & 0xC0) != 0x80) {
			return std::nullopt;
		}
		code_point = (code_point << 6) | (byte & 0x3F);
	}
	const bool surrogate = code_point >= 0xD800 && code_point <= 0xDFFF;
	if (code_point < minimum || surrogate || code_point > 0x10FFFF) {
		return std::nullopt;
	}
	return Decoded{.code_point = code_point, .length = length};
}

} // namespace

std::string json_escaped(std::string_view text) {
	Escaped out;
	while (!text.empty()) {
		const auto byte = static_cast<uint8_t>(text[0]);
		size_t consumed = 1;
		switch (byte) {
		case '"':
			out.raw("\\\"");
			break;
		case '\\':
			out.raw("\\\\");
			break;
		case '\n':
			out.raw("\\n");
			break;
		case '\r':
			out.raw("\\r");
			break;
		case '\t':
			out.raw("\\t");
			break;
		default:
			if (byte < 0x20) {
				out.unit(byte);
			}
			else if (byte < 0x80) {
				out.raw(static_cast<char>(byte));
			}
			else if (const auto decoded = decode(text)) {
				out.code_point(decoded->code_point);
				consumed = decoded->length;
			}
			else {
				out.code_point(kReplacement);
			}
		}
		text.remove_prefix(consumed);
	}
	return std::move(out).take();
}

} // namespace deluge::serialization
