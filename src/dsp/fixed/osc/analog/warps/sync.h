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
	[[gnu::always_inline]] static Argon<float> evaluate(const Coeffs& /*coeffs*/, const Lanes<>& /*x*/) {
		return Argon<float>{0.f};
	}
	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array
		return none;
	}
};
static_assert(OscillatorCore<SilentCore>);

/// A synced unit's phase, made as it renders (a phase source for stream_unit(): a fused sync warper, part.cpp). The
/// master is only a ramp, nothing warping it, so where it wraps is known before the block starts: no master rendered,
/// no resets list, no phase buffer.
///
/// The slave runs its own ramp, restarted at each wrap exactly as SyncWarp::publish() and the driver's
/// ramp_with_resets() would restart it, to the bit: where it's read is its ramp less a correction that changes at each
/// restart. So it costs a subtraction a vector, and a select in the vector a restart lands in. Between restarts each
/// stretch is a ramp, which band_limit() band limits as the plain path does, plus a polyBLEP for each restart.
class SyncedPhase {
public:
	static constexpr bool kPlain = false;
	static constexpr bool kTight = false;
	static constexpr bool kBandLimits = true;

	/// Whether a master at @p increment can be: it must move, and wrap at most once in 8 samples, so a pass
	/// (stream_unit() renders up to 8) takes at most one restart
	static bool fusable(uint32_t increment) { return increment != 0 && increment <= 0x20000000u; }

	/// @param master The master's state before the block (only its phase is read)
	/// @param slave_phase The slave's phase before the block
	SyncedPhase(int32_t n, const UnitState& master, uint32_t master_increment, uint32_t slave_phase,
	            uint32_t slave_increment)
	    : master_increment_{master_increment} {
		const float per_increment = 1.f / static_cast<float>(master_increment);
		driver_internal::for_each_crossing(
		    n, master.phase, 0u, master_increment, driver_internal::per_increment_estimate(master_increment),
		    [&](int32_t k, uint32_t past) {
			    // As publish() and ramp_with_resets(): restarted `fraction` of a sample late, so read that far past 0
			    const float fraction = std::min(static_cast<float>(past) * per_increment, 0.99999f);
			    const auto into = static_cast<uint32_t>(fraction * static_cast<float>(slave_increment));
			    // The ramp reads sample k at slave_phase + (k + 1) · increment; restarted, it's read at `into`
			    const uint32_t ramp = slave_phase + (static_cast<uint32_t>(k + 1) * slave_increment);
			    restarts_[count_++] = {.sample = k, .fraction = fraction, .into = into, .correction = ramp - into};
		    });
		next_ = count_ > 0 ? restarts_[0].sample : kNone;
	}

	template <class Phases>
	[[gnu::always_inline]] void read(int32_t i, Phases& phases) {
		constexpr int32_t kWidth = std::is_same_v<Phases, Argon<uint32_t>> ? 4 : 8;
		if (next_ < i + kWidth) [[unlikely]] {
			// A restart in these samples: the lanes from it on take its correction
			using Samples = VecLike<Phases, int32_t>;
			const Restart& restart = restarts_[taken_++];
			const Argon<int32_t> four = Argon<int32_t>::Iota(0) + Argon<int32_t>{i};
			Samples lanes = widen<Samples>(four);
			if constexpr (kWidth == 8) {
				lanes.b = four + Argon<int32_t>{4};
			}
			const Argon<uint32_t> restarted{restart.correction};
			const Phases correction =
			    (lanes >= Samples{next_}).Select(widen<Phases>(restarted), widen<Phases>(correction_));
			correction_ = restarted;
			next_ = taken_ < count_ ? restarts_[taken_].sample : kNone;
			phases = phases - correction;
			return;
		}
		phases = phases - widen<Phases>(correction_);
	}

	/// Where sample n − 1 was read: its ramp less the last restart's correction (all of them are in the block, so the
	/// passes have taken them all)
	uint32_t last_read(uint32_t ramp_end, int32_t /*n*/) const {
		return count_ > 0 ? ramp_end - restarts_[count_ - 1].correction : ramp_end;
	}
	/// Where its last sample was read, restarts and all: its running phase carries on from there
	static uint32_t phase_after(uint32_t /*ramp_end*/, uint32_t last_read) { return last_read; }

	/// The corrections, as band_limit_ramp_to(): each stretch between restarts as a ramp of its own (its first step,
	/// the restart's, tested for no edge, as the stored path skips it), and a polyBLEP for each restart, the core where
	/// it restarted less where it had got to (as the driver's band_limit_resets())
	template <OscillatorCore C, class Sink>
	void band_limit(Sink&& add, int32_t n, uint32_t previous, uint32_t phase, uint32_t increment,
	                const typename C::Coeffs& coeffs, const ParamRamps& ramps) const {
		const EdgeList edges = C::edges(coeffs);
		int32_t from = 0;                // the stretch starts at this sample,
		uint32_t before = phase;         // its ramp from this phase before it,
		uint32_t read_before = previous; // and the sample before it was read here
		auto stretch = [&](int32_t to) {
			if (to > from) {
				driver_internal::band_limit_ramp_to<C>([&](int32_t k, float value) { add(from + k, value); }, to - from,
				                                       read_before, before, increment, coeffs, ramps.part(from, to),
				                                       edges);
			}
		};
		for (size_t r = 0; r < count_; r++) {
			const Restart& restart = restarts_[r];
			stretch(restart.sample);
			const uint32_t last_read = restart.sample > from
			                               ? before + (static_cast<uint32_t>(restart.sample - from) * increment)
			                               : read_before; // the sample before the restart's
			const uint32_t got_to = last_read + (increment - restart.into);
			Argon<float> v = C::evaluate(coeffs, ramps.lanes_at(Argon<uint32_t>{got_to, 0u, 0u, 0u}, restart.sample));
			const float jump = v.GetLane<1>() - v.GetLane<0>();
			const float t = restart.fraction;
			const float u = 1.f - t;
			add(restart.sample - 1, 0.5f * jump * t * t);
			add(restart.sample, -0.5f * jump * u * u);
			from = restart.sample;
			before = restart.into - increment;
			read_before = restart.into; // (its first step is then nothing: no edge tested in the restart's step)
		}
		stretch(n);
	}

	/// Moves the master on, as its target's done: only its phase, as the driver moves a silent unit's
	void finish(int32_t n, UnitState& master) const {
		master.phase += master_increment_ * static_cast<uint32_t>(n);
		master.read_phase = master.phase;
		master.held = 0.f;
	}

private:
	static constexpr int32_t kNone = INT32_MAX; ///< No restart left

	struct Restart {
		int32_t sample;
		float fraction;      ///< How far into its sample's step it restarted
		uint32_t into;       ///< Where its sample's read: that far past 0
		uint32_t correction; ///< The ramp less where it's read, from here on
	};
	std::array<Restart, (kMaxBlock / 4) + 1> restarts_; ///< Only the first count_ are set: not zeroed, made every block
	size_t count_ = 0;
	size_t taken_ = 0; ///< How many read() has passed
	int32_t next_;     ///< The next restart's sample, or kNone
	Argon<uint32_t> correction_{0u};
	uint32_t master_increment_;
};

/// Hard sync: every time the warper's phase wraps, its target's phase restarts from 0.
///
/// The warper is the master and its target the slave, so the master's pitch is the one you hear and the slave's,
/// above it, sets the timbre. The two swap their pitches round from FM's: the master takes the pitch its target
/// would have played at (so the oscillator's own transpose still sets the pitch heard), and the target plays at the
/// warper's ratio of that (target_increment()): sweep the ratio (the modulator's pitch, or a cable to it) for the
/// classic sync sweep.
/// - Timbre is that ratio, the slave's pitch over the master's: above 1 for the usual sync sound.
/// - Colour and shape aren't used yet.
/// - A warped warper (warper 2 on warper 1) syncs on its own warped phase, wrapping where that wraps.
struct SyncWarp {
	using Core = SilentCore;

	/// The master plays at its target's pitch
	static uint32_t increment(TargetPitch target, const BlockParams& /*params*/) { return target.increment; }

	/// And its target, the slave, at the ratio of that
	static uint32_t target_increment(TargetPitch target, const BlockParams& params) {
		return ratio_increment(target.increment, params.timbre.start);
	}

	/// Fused (part.cpp): no warper rendered, its target's phase restarted as it renders (SyncedPhase), band limited
	static constexpr bool kFusesBandLimited = true;
	static bool fusable(uint32_t increment) { return SyncedPhase::fusable(increment); }
	static SyncedPhase fuse(const Fusing& fusing) {
		return {fusing.n, fusing.state, fusing.increment, fusing.target.phase, fusing.target_increment};
	}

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
