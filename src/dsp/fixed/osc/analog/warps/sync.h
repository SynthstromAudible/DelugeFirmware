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
#pragma once

#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/effects.h"
#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// A unit with no sound, only a phase: a sync warper's, which is heard only through its target's restarts. The driver
/// skips rendering it (kSilent): its samples aren't written, only its phase and where it read
struct SilentCore {
	static constexpr bool kSilent = true;
	static constexpr bool kSmooth = true;
	struct Coeffs {};
	static Coeffs coeffs(const BlockParams& /*params*/) { return {}; }
	[[gnu::always_inline]] static Argon<float> evaluate(const Coeffs& /*coeffs*/, const Lanes& /*x*/) {
		return Argon<float>{0.f};
	}
	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array
		return none;
	}
};
static_assert(OscillatorCore<SilentCore>);

/// Hard sync: every time the warper's phase wraps, its target's phase restarts from 0.
///
/// The warper is the master and its target the slave, so the warper sets the pitch you hear, and the target's own
/// pitch above it sets the timbre: sweep the target's pitch (its transpose, or a cable to its pitch) for the classic
/// sync sweep.
/// - The warper's pitch follows the target's base pitch, the note before the target's own transpose (TargetPitch), so
///   transposing or sweeping the target moves the timbre and not the pitch.
/// - Timbre is the ratio to that, continuously: 2^(timbre · kRatioOctaves), so 0 is the note itself.
/// - Colour and shape aren't used yet.
/// - A warped warper (warper 2 on warper 1) syncs on its own warped phase, wrapping where that wraps.
struct SyncWarp {
	using Core = SilentCore;

	/// How many octaves full-scale timbre moves the ratio, each way
	static constexpr float kRatioOctaves = 8.f;

	static uint32_t increment(TargetPitch target, const BlockParams& params) {
		return ratio_increment(target.base_increment, params.timbre.start, kRatioOctaves);
	}

	static BlockParams::Ramp feedback(const BlockParams& /*params*/) { return {.start = 0.f, .end = 0.f}; }

	/// A reset for each forward wrap of the warper's phase
	static void publish(const UnitOutput& rendered, const BlockParams& /*params*/, EffectsBuilder& target) {
		const UnitTrack& track = rendered.track;
		const auto n = static_cast<int32_t>(rendered.samples.size());
		if (track.increment == 0) {
			return;
		}
		if (track.phases == nullptr) {
			// A plain ramp: step from wrap to wrap, as the driver steps from edge to edge
			const float per_increment = 1.f / static_cast<float>(track.increment);
			driver_internal::for_each_crossing(
			    n, track.start, 0u, track.increment, driver_internal::per_increment_estimate(track.increment),
			    [&](int32_t k, uint32_t past) {
				    target.add_reset(
				        {.sample = k, .fraction = std::min(static_cast<float>(past) * per_increment, 0.99999f)});
			    });
			return;
		}
		// A warped phase: each sample's step tested, forward wraps only
		uint32_t previous = track.before;
		for (int32_t k = 0; k < n; k++) {
			const uint32_t now = track.phases[k];
			const auto step = static_cast<int32_t>(now - previous);
			if (step > 0 && now < static_cast<uint32_t>(step)) {
				target.add_reset(
				    {.sample = k, .fraction = std::min(static_cast<float>(now) / static_cast<float>(step), 0.99999f)});
			}
			previous = now;
		}
	}
};
static_assert(Warp<SyncWarp>);

} // namespace deluge::dsp::fixed::analog
