#pragma once

#include "serialization/value.h"
import std.compat;

// Transitional, removed by C (on the device): the firmware's songs and presets load through the tree until C.

namespace deluge::serialization {

/// @brief Where a text stops being JSON.
struct ParseError {
	uint32_t line{1}; ///< 1-based
	uint32_t column{
	    1}; ///< 1-based, in bytes: the first byte that cannot be read, or one past the end of a text cut short
	bool operator==(const ParseError&) const = default;
};

/// @brief Parse a JSON document into a format-agnostic Value tree, through a JsonReader.
///
/// Objects become an ordered Map (document order preserved, a repeated key kept); arrays become an Array;
/// strings/numbers/bools/null all become a Scalar holding the *raw token text* -- strings are unescaped and have their
/// surrounding quotes stripped, but numbers/true/false/null are stored verbatim.
///
/// @param json The JSON text.
/// @return The tree, or where the text stops being JSON (unterminated structures, missing ':'/',', trailing text,
///         invalid escapes, etc).
[[nodiscard]] std::expected<Value, ParseError> parse_json(std::string_view json);

} // namespace deluge::serialization
