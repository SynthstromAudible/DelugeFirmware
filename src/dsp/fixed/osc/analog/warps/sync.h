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
#include "dsp/fixed/osc/analog/warp.h"
#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// A synced oscillator's phase, made as it renders: a phase source for stream_unit(). Its master (the sync warper) is
/// only a ramp, so where it wraps is known before the block starts: no master rendered, nothing stored.
///
/// The oscillator runs its own ramp, restarted `fraction` of a sample before the sample each wrap lands in (so that
/// sample's read that far past 0): where it's read is its ramp less a correction that changes at each restart. So it
/// costs a subtraction a vector, and a select in the vector a restart lands in. Between restarts each stretch is a
/// ramp, band limited as any ramp is, plus a polyBLEP for each restart and for each edge crossed in a restart's step.
class SyncedPhase {
public:
	/// @param master The master's state before the block (only its phase is read)
	/// @param slave_phase The slave's phase before the block
	SyncedPhase(int32_t n, const UnitState& master, uint32_t master_increment, uint32_t slave_phase,
	            uint32_t slave_increment)
	    : master_increment_{master_increment} {
		if (master_increment != 0) { // (a master that isn't moving never wraps)
			// The master's reciprocal, for where each restart lands in its sample, and the slave's, for band_limit(),
			// together: NEON's estimate and two Newton steps (driver_internal::reciprocals()), not two VFP divides. Its
			// error, within about 3e-7, moves each restart, and so the slave's phase and the restart's polyBLEP, by
			// that much of a jump the size of the wave: well inside a rounding. (One Newton step, about 1.5e-5, isn't:
			// the specs that sync at whole-number ratios fail from about 8e-6)
			const Argon<float> per = driver_internal::reciprocals(master_increment, slave_increment);
			const float per_increment = scalar_lane<0>(per);
			per_slave_ = slave_increment != 0 ? scalar_lane<1>(per) : 0.f;
			driver_internal::for_each_crossing(
			    n, master.phase, 0u, master_increment, driver_internal::per_increment_estimate(per),
			    [&](int32_t k, uint32_t past) {
				    if (count_ == restarts_.size()) {
					    return; // (only a master past Nyquist, which the caller doesn't send)
				    }
				    // Restarted `fraction` of a sample late, so read that far past 0
				    const float fraction = std::min(static_cast<float>(past) * per_increment, 0.99999f);
				    const auto into = static_cast<uint32_t>(fraction * static_cast<float>(slave_increment));
				    // The ramp reads sample k at slave_phase + (k + 1) · increment; restarted, it's read at `into`
				    const uint32_t ramp = slave_phase + (static_cast<uint32_t>(k + 1) * slave_increment);
				    restarts_[count_++] = {.sample = k, .fraction = fraction, .into = into, .correction = ramp - into};
			    });
		}
		next_ = count_ > 0 ? restarts_[0].sample : kNone;
	}

	template <class Phases>
	[[gnu::always_inline]] void read(int32_t i, Phases& phases) {
		constexpr int32_t kWidth = std::is_same_v<Phases, Argon<uint32_t>> ? 4 : 8;
		if (next_ < i + kWidth) [[unlikely]] {
			// Restarts in these samples (a master above an eighth of the sample rate has several): the lanes from each
			// on take its correction
			using Samples = VecLike<Phases, int32_t>;
			const Argon<int32_t> four = Argon<int32_t>::Iota(0) + Argon<int32_t>{i};
			Samples lanes = widen<Samples>(four);
			if constexpr (kWidth == 8) {
				lanes.b = four + Argon<int32_t>{4};
			}
			Phases correction = widen<Phases>(correction_);
			do {
				correction_ = Argon<uint32_t>{restarts_[taken_++].correction};
				correction = (lanes >= Samples{next_}).Select(widen<Phases>(correction_), correction);
				next_ = taken_ < count_ ? restarts_[taken_].sample : kNone;
			} while (next_ < i + kWidth);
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

	/// The corrections, as band_limit_ramp()'s: each stretch between restarts as a ramp of its own, and the restart's
	/// step on its own. In that step the phase runs on from where the sample before was read to where it had got to
	/// when the master wrapped, then restarts from 0 and runs to where the sample's read. Each edge crossed either side
	/// of the restart gets its polyBLEP at its own place in the step, and the restart one of its own, the core where it
	/// restarted less where it had got to. (An edge just before a restart is the usual case at a whole-number ratio:
	/// the oscillator's own wrap, which the restart's jump alone would leave uncorrected, or, landing exactly on it,
	/// make zero)
	template <OscillatorCore C>
	void band_limit(driver_internal::Corrections& to, int32_t n, uint32_t previous, uint32_t phase, uint32_t increment,
	                const typename C::Coeffs& coeffs) const {
		const EdgeList edges = C::edges(coeffs);
		// For an edge's place in a restart's step: 1 / increment, worked out with the master's (the increment is the
		// slave's the constructor was given)
		const float per_increment = per_slave_;
		int32_t from = 0;                // the stretch starts at this sample,
		uint32_t before = phase;         // its ramp from this phase before it,
		uint32_t read_before = previous; // and the sample before it was read here
		auto stretch = [&](int32_t end) {
			if (end > from) {
				driver_internal::band_limit_ramp(to, from, end - from, read_before, before, increment, edges);
			}
		};
		for (size_t r = 0; r < count_; r++) {
			const Restart& restart = restarts_[r];
			stretch(restart.sample);
			const uint32_t last_read = restart.sample > from
			                               ? before + (static_cast<uint32_t>(restart.sample - from) * increment)
			                               : read_before; // the sample before the restart's
			const uint32_t got_to = last_read + (increment - restart.into);
			Argon<float> v = C::evaluate(coeffs, Lanes<>{Argon<uint32_t>{got_to, 0u, 0u, 0u}});
			to.blep(restart.sample - 1, restart.fraction, v.GetLane<1>() - v.GetLane<0>());
			// Each edge the step crosses: in (last_read, got_to] before the restart, or in (0, into] after it (one at 0
			// is in the restart's jump, as the core at 0 has the value after it). Its polyBLEP goes where the phase
			// passed it: as far before the sample as the phase the sample is read at is past it, got_to − edge + into
			// before the restart (the phase the sample would have been read at, unrestarted), into − edge after
			if constexpr (!kSmoothCore<C>) {
				for (const Edge& edge : edges) {
					const uint32_t ahead = got_to - edge.phase;
					if (ahead < got_to - last_read) {
						to.blep(restart.sample - 1, static_cast<float>(ahead + restart.into) * per_increment,
						        edge.jump);
					}
					const uint32_t after = restart.into - edge.phase;
					if (after < restart.into) {
						to.blep(restart.sample - 1, static_cast<float>(after) * per_increment, edge.jump);
					}
				}
			}
			from = restart.sample;
			before = restart.into - increment;
			read_before = restart.into; // (the stretch's first step, the restart's, is then nothing: done here)
		}
		stretch(n);
	}

	/// Moves the master on, as its oscillator's done: only its phase (it has no sound, so nothing held)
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
	/// A master below Nyquist wraps at most every other sample. Only the first count_ are set: not zeroed, as it's made
	/// every block
	std::array<Restart, (kMaxBlock / 2) + 1> restarts_;
	size_t count_ = 0;
	size_t taken_ = 0; ///< How many read() has passed
	int32_t next_;     ///< The next restart's sample, or kNone
	Argon<uint32_t> correction_{0u};
	uint32_t master_increment_;
	float per_slave_ = 0.f; ///< 1 / the slave's increment (0 if it's 0), for band_limit(): set only if it'll restart
};

/// Hard sync: every time the warper's phase wraps, its oscillator's phase restarts from 0.
///
/// The warper is the master and its oscillator the slave, so the master's pitch is the one you hear and the slave's,
/// above it, sets the timbre. The two swap their pitches round from FM's: the master takes the pitch its oscillator
/// would have played at (so the oscillator's own transpose still sets the pitch heard), and the oscillator plays at
/// the warper's ratio of that (oscillator_increment()): sweep the ratio (the modulator's pitch, or a cable to it) for
/// the classic sync sweep.
/// - Its ratio (WarperSetup::ratio) is that ratio, the slave's pitch over the master's: above 1 for the usual sync
///   sound.
/// - Colour and shape aren't used yet.
struct SyncWarp {
	/// The warper's increment: the master plays at its oscillator's own pitch (@p pitch)
	static uint32_t increment(uint32_t pitch, const BlockParams::Ramp& /*ratio*/) { return pitch; }

	/// And its oscillator, the slave, at the ratio of that
	static uint32_t oscillator_increment(uint32_t pitch, const BlockParams::Ramp& ratio) {
		return ratio_increment(pitch, ratio.start);
	}
};

} // namespace deluge::dsp::fixed::analog
