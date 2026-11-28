#pragma once

/// @file
/// @brief A note's probability and fill condition, as the note menus edit them.

#include <cstdint>

namespace deluge::project {

/// @brief When a note plays relative to the FILL button.
enum class FillMode : uint8_t {
	OFF,      ///< regardless of FILL
	NOT_FILL, ///< only while FILL is not held
	FILL,     ///< only while FILL is held
};

/// How many fill conditions a note's probability can name: `NOT_FILL` and `FILL`.
inline constexpr int32_t kFillModeCount = 2;

/// How many probability steps a note has, 5% each.
inline constexpr int32_t kProbabilityValueCount = 20;

/// The probability byte's flag bit: the note takes the outcome of the previous roll at the same probability.
inline constexpr uint8_t kFollowPreviousProbability = 128;
/// The lift (note-off velocity) a note takes when its file gives none or one out of range.
inline constexpr uint8_t kDefaultLift = 64;
/// The velocity a note takes when its file gives none or one out of range.
inline constexpr uint8_t kDefaultVelocity = 64;
/// The highest velocity or lift a note holds.
inline constexpr uint8_t kMaxVelocity = 127;
/// Before community 1.3, a probability byte of 0 made a note play only while FILL is held.
inline constexpr uint8_t kLegacyFillProbability = 0;
/// Before community 1.3, a probability byte of 128 made a note play only while FILL is not held.
inline constexpr uint8_t kLegacyNotFillProbability = 128;

} // namespace deluge::project
