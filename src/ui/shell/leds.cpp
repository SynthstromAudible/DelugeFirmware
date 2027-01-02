module deluge.ui.shell.leds;
import std.compat;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.core.metrics;
import deluge.ui.shell.scene;
import deluge.ui.shell.service;
import deluge.ui.shell.surfaces;

namespace deluge::ui::shell {

namespace {

/// @brief The phase a shared blink of \p rate reads, or a stopped one.
ui::widgets::core::BlinkPhase phase_of(ui::widgets::core::BlinkRate rate,
                                       std::span<const ui::widgets::core::BlinkPhase> phases) {
	const size_t i = std::to_underlying(rate);
	return i < phases.size() ? phases[i] : ui::widgets::core::BlinkPhase{};
}

/// @brief `blinkLed`'s first stretch for \p rate: `kFastFlashTime` for a fast blink, else `kInitialFlashTime` started
///        lit or `kFlashTime` started dark (`origin/main:src/deluge/hid/led/indicator_leds.cpp`).
uint32_t first_stretch_ms(ui::widgets::core::BlinkRate rate, bool initially_on) {
	if (rate == ui::widgets::core::BlinkRate::Fast) {
		return ui::widgets::core::kFastFlashTime;
	}
	return initially_on ? ui::widgets::core::kInitialFlashTime : ui::widgets::core::kFlashTime;
}

/// @brief `ledBlinkTimeout`'s toggle period for \p rate (`origin/main:src/deluge/hid/led/indicator_leds.cpp`).
uint32_t toggle_ms(ui::widgets::core::BlinkRate rate) {
	return rate == ui::widgets::core::BlinkRate::Fast ? ui::widgets::core::kFastFlashTime
	                                                  : ui::widgets::core::kFlashTime;
}

} // namespace

bool led_is_on(const widgets::core::LedState& s, uint32_t now_ms,
               std::span<const ui::widgets::core::BlinkPhase> phases) {
	switch (s.kind) {
	case widgets::core::LedState::Kind::Shared: {
		const ui::widgets::core::BlinkPhase p = phase_of(s.rate, phases);
		if (!p.running) {
			return true;
		}
		const uint32_t elapsed = now_ms - p.origin_ms;
		const uint32_t first = first_stretch_ms(s.rate, p.initially_on);
		if (elapsed < first) {
			return p.initially_on;
		}
		// The first toggle comes at the end of the first stretch, then one every period.
		const bool away = (((elapsed - first) / toggle_ms(s.rate)) & 1u) == 0;
		return away ? !p.initially_on : p.initially_on;
	}
	case widgets::core::LedState::Kind::On:
		return true;
	case widgets::core::LedState::Kind::Off:
		return false;
	case widgets::core::LedState::Kind::Blink:
		// The alert deadline wins: legacy's `blinksLeft` countdown ended with
		// `setLedState(led, returnToState)` (`origin/main:src/deluge/hid/led/indicator_leds.cpp`), and every caller
		// that used it passed an LED that was meant to be *on* afterwards -- `indicateAlertOnLed` blinks and leaves it
		// lit. `until_ms == 0` is "blink for ever", which is what a plain `blinkLed(led)` (`numBlinks = 255`) did.
		//
		// Difference form, not `now_ms >= s.until_ms`: `until_ms` is an absolute clock that wraps
		// at ~49.7 days of uptime, and an absolute compare would read a blink armed across the wrap
		// as already finished and latch it solid-on instead of blinking. Same form as
		// `RepaintGate::needs_frame`.
		if (s.until_ms != 0 && static_cast<int32_t>(now_ms - s.until_ms) >= 0) {
			return true;
		}
		// A period of zero has no phase to be in; dividing by it would trap. Read it as lit, which
		// is the state the declaration is asking to be seen in.
		if (s.period_ms == 0) {
			return true;
		}
		if (s.first_ms != 0) {
			// Lit for the first period from the origin, then toggling: off for the next `period_ms`, on for the one
			// after (`indicator_leds::blinkLed` (`origin/main:src/deluge/hid/led/indicator_leds.h`),
			// `ledBlinkTimeout`).
			const uint32_t elapsed = now_ms - s.origin_ms;
			if (elapsed < s.first_ms) {
				return true;
			}
			return (((elapsed - s.first_ms) / s.period_ms) & 1u) == 1;
		}
		return ((now_ms / s.period_ms) & 1u) == 0;
	}
	return false;
}

std::optional<uint32_t> led_next_change(const widgets::core::LedState& s, uint32_t now_ms,
                                        std::span<const ui::widgets::core::BlinkPhase> phases) {
	if (s.kind == widgets::core::LedState::Kind::Shared) {
		const ui::widgets::core::BlinkPhase p = phase_of(s.rate, phases);
		if (!p.running) {
			return std::nullopt;
		}
		const uint32_t elapsed = now_ms - p.origin_ms;
		const uint32_t first = first_stretch_ms(s.rate, p.initially_on);
		return elapsed < first ? first - elapsed : toggle_ms(s.rate) - ((elapsed - first) % toggle_ms(s.rate));
	}
	if (s.kind != widgets::core::LedState::Kind::Blink) {
		return std::nullopt; // `On` and `Off` never change on their own.
	}
	// Already latched solid by the alert deadline, or a period with no phase to be in -- both read
	// lit for ever after, so there is nothing to wake for. Same difference form as `led_is_on`.
	if (s.until_ms != 0 && static_cast<int32_t>(now_ms - s.until_ms) >= 0) {
		return std::nullopt;
	}
	if (s.period_ms == 0) {
		return std::nullopt;
	}
	// The next half-period boundary. `now_ms % period` is 0 exactly on a boundary, which makes this
	// a full period rather than zero -- correct, because the flip at `now_ms` has already been
	// rendered by the caller that asked. A blink with a first period counts from its origin instead.
	uint32_t next = s.period_ms - (now_ms % s.period_ms);
	if (s.first_ms != 0) {
		const uint32_t elapsed = now_ms - s.origin_ms;
		next = elapsed < s.first_ms ? s.first_ms - elapsed : s.period_ms - ((elapsed - s.first_ms) % s.period_ms);
	}
	// The alert deadline is a change too: at it the LED goes solid on, whatever phase it was in.
	if (s.until_ms != 0) {
		const uint32_t to_deadline = s.until_ms - now_ms;
		if (to_deadline < next) {
			next = to_deadline;
		}
	}
	return next;
}

void LedCompose::compose(widgets::core::LedFrame& out, std::span<Service* const> services,
                         std::span<Scene* const> stack_bottom_to_top) {
	for (Service* service : services) {
		if (service != nullptr) {
			service->leds(out);
		}
	}
	for (Scene* scene : stack_bottom_to_top) {
		if (scene != nullptr) {
			scene->leds(out);
		}
	}
}

bool led_send_needed(const LedSurface& s, size_t board_led) {
	if (board_led >= widgets::core::LedFrame::kMaxEntries) {
		return false;
	}
	// An LED never sent is dark, as the board starts them.
	const bool last = s.sent_once[board_led] && s.last_on[board_led];
	return last != s.desired_on[board_led];
}

} // namespace deluge::ui::shell
