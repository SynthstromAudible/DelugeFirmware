#pragma once

/// @file
/// @brief The pads' refresh time and dimmer: board controls, kept apart from what the pads draw.

import std.compat;

namespace deluge::hid::pad_timing {

/// @brief The refresh time the pads boot with, in milliseconds, and the one the dimmer starts from.
inline constexpr int32_t kDefaultRefreshTime = 23;

/// @brief The refresh time last sent to the board, in milliseconds.
[[nodiscard]] int32_t refresh_time();
/// @brief Send @p ms to the board as the pads' refresh time.
/// @param ms 1 to 255.
void set_refresh_time(int32_t ms);
/// @brief The dimmer interval last set: 0 is full brightness, `kMaxLedBrightness` the dimmest.
[[nodiscard]] int32_t dimmer_interval();
/// @brief Set the dimmer to @p interval, and the refresh time it implies.
///
/// Past an interval of 15 the refresh time stays at 8 ms, and each step it would have dropped instead raises the
/// interval sent to the board by a fifth.
/// @param interval 0 to `kMaxLedBrightness`.
void set_dimmer_interval(int32_t interval);
/// @brief Set the dimmer from the settings' brightness level.
/// @param level 0 (dimmest) to `kMaxLedBrightness` (brightest).
void set_brightness_level(uint8_t level);

/// @brief Step the refresh time by @p delta.
/// @param delta The step, in milliseconds.
/// @return The new refresh time, or nothing when it would leave 1 to 255: the time is left as it was.
[[nodiscard]] std::optional<int32_t> step_refresh_time(int32_t delta);
/// @brief Step the dimmer by @p detents, positive brightening, held within its range.
/// @param detents The turn.
/// @return The brightness it leaves, as a percentage: 0 to 100 in steps of 4.
[[nodiscard]] int32_t step_dimmer(int32_t detents);

} // namespace deluge::hid::pad_timing
