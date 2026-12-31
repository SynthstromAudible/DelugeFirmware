#include "hid/led/pad_timing.h"
#include "definitions_cxx.hpp" // kMaxLedBrightness
#include "libdeluge/control_surface.h"

import std.compat;

namespace deluge::hid::pad_timing {
namespace {

/// The shortest refresh time the dimmer drives the board at.
constexpr int32_t kMinDimmedRefreshTime = 8;
/// The refresh times the board takes.
constexpr int32_t kMinRefreshTime = 1;
constexpr int32_t kMaxRefreshTime = 255;

int32_t refresh_time_ms = kDefaultRefreshTime;
int32_t dimmer = 0;

} // namespace

int32_t refresh_time() {
	return refresh_time_ms;
}

void set_refresh_time(int32_t ms) {
	deluge_control_set_refresh_time(static_cast<uint8_t>(ms));
	refresh_time_ms = ms;
}

int32_t dimmer_interval() {
	return dimmer;
}

void set_dimmer_interval(int32_t interval) {
	dimmer = interval;
	int32_t refresh = kDefaultRefreshTime - interval;
	int32_t sent = interval;
	while (refresh < kMinDimmedRefreshTime) {
		++refresh;
		sent = static_cast<int32_t>(static_cast<double>(sent) * 1.2); // main's `newInterval *= 1.2`, truncated alike
	}
	set_refresh_time(refresh);
	deluge_control_set_dimmer_interval(static_cast<uint8_t>(sent));
}

void set_brightness_level(uint8_t level) {
	set_dimmer_interval(kMaxLedBrightness - level);
}

std::optional<int32_t> step_refresh_time(int32_t delta) {
	const int32_t stepped = refresh_time_ms + delta;
	if (stepped < kMinRefreshTime || stepped > kMaxRefreshTime) {
		return std::nullopt;
	}
	set_refresh_time(stepped);
	return stepped;
}

int32_t step_dimmer(int32_t detents) {
	const int32_t stepped = dimmer - detents;
	if (stepped >= 0 && stepped <= kMaxLedBrightness) {
		set_dimmer_interval(stepped);
	}
	return (kMaxLedBrightness - dimmer) * 4;
}

} // namespace deluge::hid::pad_timing
