#include "ui/scenes/services/record_arming.h"
#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::services {

void RecordArming::set_open(bool open) {
	if (open == open_) {
		return;
	}
	open_ = open;
	if (hook_ != nullptr) {
		hook_(open);
	}
}

bool RecordArming::record_button(bool on, uint32_t now_ms) {
	record_down_ = on;
	if (on) {
		record_since_ms_ = now_ms;
		blink_on_ = true;
		return false;
	}
	record_since_ms_.reset();
	if (!open_) {
		return false;
	}
	set_open(false);
	return true;
}

void RecordArming::open(uint32_t now_ms) {
	record_since_ms_.reset();
	blink_on_ = !blink_on_;
	next_blink_ms_ = now_ms + kArmingBlinkMs;
	set_open(true);
}

void RecordArming::end() {
	record_since_ms_.reset();
	set_open(false);
}

void RecordArming::reset() {
	record_since_ms_.reset();
	record_down_ = false;
	blink_on_ = false;
	set_open(false);
}

bool RecordArming::tick(uint32_t now_ms, bool may_open) {
	bool repaint = false;
	if (record_since_ms_ && now_ms - *record_since_ms_ >= kArmingViewMs && may_open) {
		open(now_ms);
		repaint = true;
	}
	// Difference form: the clock wraps.
	while (open_ && static_cast<int32_t>(now_ms - next_blink_ms_) >= 0) {
		blink_on_ = !blink_on_;
		next_blink_ms_ += kArmingBlinkMs;
		repaint = true;
	}
	return repaint;
}

std::optional<uint32_t> RecordArming::next_due_ms() const {
	if (record_since_ms_) {
		const uint32_t due = *record_since_ms_ + kArmingViewMs;
		if (!open_ || static_cast<int32_t>(due - next_blink_ms_) < 0) {
			return due;
		}
	}
	if (open_) {
		return next_blink_ms_;
	}
	return std::nullopt;
}

} // namespace deluge::ui::scenes::services
