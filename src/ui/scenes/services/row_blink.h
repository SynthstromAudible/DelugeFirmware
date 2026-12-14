#pragma once

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::services {

/// @brief How long a note editor's selected row stays on or off as it blinks (legacy's `NOTE_ROW_BLINK` timer).
inline constexpr uint32_t kRowBlinkMs = 180;

/// @brief Something that flashes on and off every @p period_ms while it blinks, starting on: a note editor's selected
///        row, SCALE's default root note. Each flip is timed from when the last one was seen, as legacy's one-shot
///        timers re-armed at each firing are. Pure: the caller brings the clock.
class RowBlink {
public:
	explicit constexpr RowBlink(uint32_t period_ms) : period_ms_{period_ms} {}

	/// @brief Blinking from @p now_ms, on.
	constexpr void start(uint32_t now_ms) {
		since_ms_ = now_ms;
		on_ = true;
	}
	/// @brief Not blinking, and off.
	constexpr void stop() {
		since_ms_.reset();
		on_ = false;
	}
	/// @brief Brought to @p now_ms: a period or more since the last flip flips it again, timed from @p now_ms.
	/// @return Whether it flipped.
	constexpr bool tick(uint32_t now_ms) {
		if (!since_ms_ || now_ms - *since_ms_ < period_ms_) {
			return false;
		}
		since_ms_ = now_ms;
		on_ = !on_;
		return true;
	}
	[[nodiscard]] constexpr bool on() const { return on_; }
	[[nodiscard]] constexpr bool blinking() const { return since_ms_.has_value(); }
	/// @return ms from @p now_ms to the next flip, 0 when it is due; none while it does not blink.
	[[nodiscard]] constexpr std::optional<uint32_t> next(uint32_t now_ms) const {
		if (!since_ms_) {
			return std::nullopt;
		}
		const uint32_t elapsed = now_ms - *since_ms_;
		return elapsed >= period_ms_ ? 0 : period_ms_ - elapsed;
	}

private:
	uint32_t period_ms_;
	std::optional<uint32_t> since_ms_;
	bool on_ = false;
};

} // namespace deluge::ui::scenes::services
