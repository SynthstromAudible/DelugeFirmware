#pragma once

/// @file
/// @brief A MIDI or gate drum named by an audition or the drum creator lights its LED for one fast flash, then gives
///        it back: `indicator_leds::blinkLed(led, 1, 1)` (`origin/main:src/deluge/hid/led/indicator_leds.h`), whose one
///        blink is lit for `kFastFlashTime` and then returns the LED to its state from before.

#include "project/drum_type.h"

import std.compat;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.core.metrics;
import deluge.ui.shell.profile;

namespace deluge::ui::scenes::services {

/// @brief The flash a named drum's MIDI or CV LED gives. The drum is named in an event, before the tick that stamps
///        its clock (`tick`); until then it reads lit. The clip screens declare it after their own MIDI and CV LEDs.
class DrumAlert {
public:
	/// @brief A drum of @p type named: MIDI's LED flashes for a MIDI drum, CV's for a gate drum, from the start again;
	///        a sound drum leaves a running flash alone, as legacy's blinker runs on.
	void show(project::DrumType type) {
		switch (type) {
		case project::DrumType::MIDI:
			led_ = shell::ButtonId::Midi;
			from_ms_.reset();
			break;
		case project::DrumType::GATE:
			led_ = shell::ButtonId::Cv;
			from_ms_.reset();
			break;
		case project::DrumType::SOUND:
			break;
		}
	}
	/// @brief The flash's clock: stamped at the first tick after `show`, ended `kFastFlashTime` later.
	void tick(uint32_t now_ms) {
		if (!led_.has_value()) {
			return;
		}
		if (!from_ms_.has_value()) {
			from_ms_ = now_ms;
		}
		else if (!lit(now_ms)) {
			led_.reset();
			from_ms_.reset();
		}
	}
	/// @return Whether the flash lights its LED at @p now_ms.
	[[nodiscard]] bool lit(uint32_t now_ms) const {
		return led_.has_value()
		       && (!from_ms_.has_value()
		           || static_cast<int32_t>(now_ms - *from_ms_) < static_cast<int32_t>(widgets::core::kFastFlashTime));
	}
	/// @brief The flashing LED declared into @p frame while it is lit: on the shared fast blink, whose phase it
	///        restarts as the flash starts, as legacy's `blinkLed` restarts its blinker's.
	void leds(widgets::core::LedFrame& frame) const {
		if (!led_.has_value() || !lit(frame.now_ms())) {
			return;
		}
		if (!from_ms_.has_value() || *from_ms_ == frame.now_ms()) {
			frame.restart(widgets::core::BlinkRate::Fast);
		}
		(void)frame.set(static_cast<widgets::core::LedId>(*led_),
		                widgets::core::LedState::shared(widgets::core::BlinkRate::Fast));
	}
	/// @return How long from @p now_ms until the flash next changes: 0 while unstamped; none with none running.
	[[nodiscard]] std::optional<uint32_t> due_in(uint32_t now_ms) const {
		if (!led_.has_value()) {
			return std::nullopt;
		}
		if (!from_ms_.has_value()) {
			return 0;
		}
		const auto left = static_cast<int32_t>(*from_ms_ + widgets::core::kFastFlashTime - now_ms);
		return static_cast<uint32_t>(std::max(left, 0));
	}

private:
	std::optional<shell::ButtonId> led_;
	std::optional<uint32_t> from_ms_;
};

} // namespace deluge::ui::scenes::services
