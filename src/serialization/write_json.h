#pragma once

import deluge.serialization.value;

import std;

// Transitional, removed by C (on the device): the firmware's songs and presets save through the tree until C.

namespace deluge::serialization {

/// @brief Serialize @p document as JSON text.
///
/// A Map becomes an object (entries in order, duplicate keys kept), an Array an array, a text scalar an escaped string,
/// a number, a bool and a null bare; one entry per line, tab-indented, with a trailing newline. parse_json() reads it
/// back to an equal tree.
/// @param document The tree to write.
/// @return The JSON text.
[[nodiscard]] std::string write_json(const Value& document);

} // namespace deluge::serialization
