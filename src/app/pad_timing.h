#pragma once

/// @file
/// @brief The pads' refresh time and dimmer: live values the pad-timing chords step and the brightness setting sets.
///        Neither is saved, and the control surface cannot give them back (it takes the dimmer scaled), so the `App`
///        holds them, once, and sends each change on.

import std.compat;

namespace deluge::app {

/// @brief The refresh time and the interval the control surface takes for a dimmer interval: the refresh time falls
///        with the interval, held at its floor, and each step held there scales the interval up by 1.2 instead.
struct DimmedTiming {
	int32_t refresh_ms;    ///< The pads' refresh time, in milliseconds.
	int32_t sent_interval; ///< The dimmer interval as the control surface takes it.

	bool operator==(const DimmedTiming&) const = default;
};

/// @brief What the control surface takes for dimmer @p interval.
/// @param interval The dimmer interval, 0 (full brightness) to `kMaxLedBrightness`.
[[nodiscard]] DimmedTiming dimmed_timing(int32_t interval);

/// @brief The pads' live refresh time and dimmer, each change sent to the control surface.
class PadTiming {
public:
	/// @brief The refresh time the pads start at, in milliseconds.
	static constexpr int32_t kDefaultRefreshTime = 23;

	/// @brief Where the values go: the control surface on the device; a recorder in a spec.
	struct Sink {
		void (*refresh_time)(uint8_t ms);
		void (*dimmer_interval)(uint8_t interval);
	};

	/// @brief Send to the control surface (`libdeluge/control_surface.h`).
	PadTiming();
	/// @brief Send to @p sink.
	explicit PadTiming(Sink sink) : sink_{sink} {}

	/// @return The refresh time, in milliseconds.
	[[nodiscard]] int32_t refresh_time() const { return refresh_ms_; }
	/// @return The dimmer interval, 0 (full brightness) to `kMaxLedBrightness`.
	[[nodiscard]] int32_t dimmer_interval() const { return dimmer_; }

	/// @brief Set and send the refresh time.
	/// @param ms Milliseconds, 1 to 255.
	void set_refresh_time(int32_t ms);
	/// @brief Set the dimmer and send it with the refresh time it implies (`dimmed_timing`).
	/// @param interval 0 (full brightness) to `kMaxLedBrightness`.
	void set_dimmer_interval(int32_t interval);
	/// @brief Set the dimmer from a brightness level, as the brightness setting stores it.
	/// @param level 0 to `kMaxLedBrightness`.
	void set_brightness_level(uint8_t level);

	/// @brief Step the refresh time by @p delta, held within 1 to 255 ms.
	/// @return The refresh time the step left; none when it would leave that range, and nothing changes.
	[[nodiscard]] std::optional<int32_t> step_refresh_time(int32_t delta);
	/// @brief Step the dimmer by @p detents: positive brightens. A step past either end is held.
	/// @return The brightness the dimmer is left at, as a percentage in steps of 4.
	[[nodiscard]] int32_t step_dimmer(int32_t detents);

private:
	Sink sink_;
	int32_t refresh_ms_ = kDefaultRefreshTime;
	int32_t dimmer_ = 0;
};

} // namespace deluge::app
