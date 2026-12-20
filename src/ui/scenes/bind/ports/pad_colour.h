#pragma once

/// @file
/// @brief A pad colour a port hands the scenes: a setting's colour, or the colour a clip draws with.

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief A pad's colour as the clip draws a note.
struct PadColour {
	uint8_t r = 0;
	uint8_t g = 0;
	uint8_t b = 0;
	bool operator==(const PadColour&) const = default;
};

} // namespace deluge::ui::scenes::bind
