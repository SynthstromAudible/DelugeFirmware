#include "app/pad_timing.h"

#include "definitions_cxx.hpp" // kMaxLedBrightness
#include "libdeluge/control_surface.h"

import std.compat;

namespace deluge::app {

namespace {

constexpr int32_t kMinDimmedRefreshTime = 8;
constexpr int32_t kMinRefreshTime = 1;
constexpr int32_t kMaxRefreshTime = 255;

} // namespace

DimmedTiming dimmed_timing(int32_t interval) {
	DimmedTiming timing{.refresh_ms = PadTiming::kDefaultRefreshTime - interval, .sent_interval = interval};
	while (timing.refresh_ms < kMinDimmedRefreshTime) {
		++timing.refresh_ms;
		// main's `newInterval *= 1.2`, truncated alike.
		timing.sent_interval = static_cast<int32_t>(static_cast<double>(timing.sent_interval) * 1.2);
	}
	return timing;
}

PadTiming::PadTiming()
    : sink_{.refresh_time = &deluge_control_set_refresh_time, .dimmer_interval = &deluge_control_set_dimmer_interval} {
}

void PadTiming::set_refresh_time(int32_t ms) {
	refresh_ms_ = ms;
	sink_.refresh_time(static_cast<uint8_t>(ms));
}

void PadTiming::set_dimmer_interval(int32_t interval) {
	dimmer_ = interval;
	const DimmedTiming timing = dimmed_timing(interval);
	set_refresh_time(timing.refresh_ms);
	sink_.dimmer_interval(static_cast<uint8_t>(timing.sent_interval));
}

void PadTiming::set_brightness_level(uint8_t level) {
	set_dimmer_interval(kMaxLedBrightness - level);
}

std::optional<int32_t> PadTiming::step_refresh_time(int32_t delta) {
	const int32_t stepped = refresh_ms_ + delta;
	if (stepped < kMinRefreshTime || stepped > kMaxRefreshTime) {
		return std::nullopt;
	}
	set_refresh_time(stepped);
	return stepped;
}

int32_t PadTiming::step_dimmer(int32_t detents) {
	const int32_t stepped = dimmer_ - detents;
	if (stepped >= 0 && stepped <= kMaxLedBrightness) {
		set_dimmer_interval(stepped);
	}
	return (kMaxLedBrightness - dimmer_) * 4;
}

} // namespace deluge::app
