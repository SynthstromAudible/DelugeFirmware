#pragma once

/// @file
/// @brief The automation scene's shared vocabulary: the types its ports and its scene both speak.

#include <cstdint>

namespace deluge::ui::scenes::bind {

/// @brief The value shape of an automation lane, which decides its row table and where its bar starts.
enum class LaneShape : uint8_t {
	UNIPOLAR,    ///< 0..128 display, a bar rising from the bottom row
	BIPOLAR,     ///< 0..128 display, a bar outward from the middle (64)
	CABLE_DEPTH, ///< -128..128 display, a bar outward from the middle (0)
};

} // namespace deluge::ui::scenes::bind
