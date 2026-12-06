/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "project/lane_play.h"
#include "project/param_edit.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace deluge::project::lane_play {

namespace {

/// The high word of @p a × @p b, rounded half up: ARM's `smmulr`, a Q31 × Q31 multiply.
constexpr int32_t high_word_r(int32_t a, int32_t b) {
	return static_cast<int32_t>(((static_cast<int64_t>(a) * b) + (int64_t{1} << 31)) >> 32);
}

/// @p increment_per_half_tick over @p half_ticks, saturated to 32 bits.
int32_t saturating_increment(int32_t increment_per_half_tick, int64_t half_ticks) {
	const int64_t increment = static_cast<int64_t>(increment_per_half_tick) * half_ticks;
	return static_cast<int32_t>(
	    std::clamp<int64_t>(increment, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
}

/// The whole part of @p increment added to the carried remainder; the fraction stays carried.
int32_t consume_float_increment(PlayState& state, float increment) {
	state.remainder_float += increment;
	const float whole = std::trunc(state.remainder_float);
	state.remainder_float -= whole;
	return static_cast<int32_t>(whole);
}

/// Add @p increment to the value, saturating; an increment that saturates stops the interpolation.
bool apply_increment(PlayState& state, int32_t increment) {
	if (increment == 0) {
		return false;
	}
	const int32_t old = state.value;
	const int64_t sum = static_cast<int64_t>(old) + increment;
	state.value = static_cast<int32_t>(
	    std::clamp<int64_t>(sum, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
	if (sum != state.value) {
		state.stop_interpolating();
	}
	return state.value != old;
}

/// Limit the increment to @p limit either way while an override eases out; within the limit the override ends.
void limit_increment(PlayState& state, int32_t limit, bool float_interpolation) {
	if (float_interpolation) [[unlikely]] {
		if (state.increment_float > static_cast<float>(limit)) {
			state.increment_float = static_cast<float>(limit);
		}
		else if (state.increment_float < static_cast<float>(-limit)) {
			state.increment_float = static_cast<float>(-limit);
		}
		else {
			state.overriding = 0;
		}
		return;
	}
	if (state.increment_per_half_tick > limit) {
		state.increment_per_half_tick = limit;
	}
	else if (state.increment_per_half_tick < -limit) {
		state.increment_per_half_tick = -limit;
	}
	else {
		state.overriding = 0;
	}
}

} // namespace

void setup_interpolation(PlayState& state, const ParamNode& next, int32_t length, int32_t pos, bool reversed,
                         bool float_interpolation, uint32_t now) {
	if (state.overriding == 1) {
		return; // latched until a node is reached: no interpolating
	}
	const int32_t half_distance = (next.value >> 1) - (state.value >> 1);
	if (half_distance == 0) {
		return;
	}
	int32_t ticks = next.pos - pos;
	if (reversed) {
		ticks = -ticks;
	}
	if (ticks <= 0) {
		ticks += length;
	}
	if (float_interpolation) [[unlikely]] {
		state.increment_float = static_cast<float>(half_distance) / static_cast<float>(ticks);
	}
	else {
		state.increment_per_half_tick = half_distance / ticks;
	}
	if (state.overriding != 0) {
		// An override eases out: the increment is held to a limit that grows with the time since it began
		auto since = static_cast<int32_t>(now - state.overriding - kSamplesToIgnoreAfterBeginOverride);
		if (since >= (1 << kOverrideDurationMagnitudeInterpolating)) {
			state.overriding = 0;
		}
		else {
			since = std::max(since, int32_t{0});
			limit_increment(state, since << (26 - kOverrideDurationMagnitudeInterpolating), float_interpolation);
		}
	}
}

bool seek(LaneView lane, PlayState& state, const Context& where) {
	state.stop_interpolating();
	state.overriding = 0;
	if (lane.empty()) {
		return false;
	}
	state.value = getValueAtPos(lane, static_cast<uint32_t>(where.pos), where.length, where.reversed);
	int32_t right = lane.first_at_or_after(where.pos + static_cast<int32_t>(!where.reversed));
	if (right == lane.size()) {
		right = 0;
	}
	// The node to the right decides whether the stretch interpolates, whichever way it is played
	if (lane[right].interpolated) {
		int32_t next = right;
		if (where.reversed) {
			next = (right == 0) ? lane.size() - 1 : right - 1;
		}
		setup_interpolation(state, lane[next], where.length, where.pos, where.reversed, where.float_interpolation,
		                    where.now);
	}
	return true;
}

bool grab(LaneView lane, PlayState& state, int32_t pos, int32_t length) {
	if (lane.empty()) {
		return false;
	}
	const int32_t old = state.value;
	state.value = getValueAtPos(lane, static_cast<uint32_t>(pos), length);
	return state.value != old;
}

bool tick_samples(PlayState& state, int32_t samples, int32_t time_per_tick_inverse) {
	if (!state.interpolating()) {
		return false;
	}
	int32_t increment = 0;
	if (state.increment_per_half_tick != 0) [[likely]] {
		increment = saturating_increment(high_word_r(state.increment_per_half_tick, time_per_tick_inverse),
		                                 int64_t{6} * samples);
	}
	else {
		const float half_ticks =
		    static_cast<float>(time_per_tick_inverse) * (1.0f / 4294967296.0f) * 6.0f * static_cast<float>(samples);
		increment = consume_float_increment(state, state.increment_float * half_ticks);
	}
	return apply_increment(state, increment);
}

bool tick_ticks(PlayState& state, int32_t ticks) {
	if (!state.interpolating()) {
		return false;
	}
	const int64_t half_ticks = int64_t{2} * ticks;
	const int32_t increment =
	    (state.increment_per_half_tick != 0)
	        ? saturating_increment(state.increment_per_half_tick, half_ticks)
	        : consume_float_increment(state, state.increment_float * static_cast<float>(half_ticks));
	return apply_increment(state, increment);
}

void override_from(PlayState& state, uint32_t now) {
	state.overriding = (now <= 1) ? 0xFFFFFFFF : now; // 0 and 1 mean off and latched
}

void latch(PlayState& state) {
	state.overriding = 1;
}

void cancel_override(PlayState& state) {
	state.overriding = 0;
}

} // namespace deluge::project::lane_play
