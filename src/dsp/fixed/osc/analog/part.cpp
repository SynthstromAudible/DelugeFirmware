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
#include "dsp/fixed/osc/analog/part.h"

#include "dsp/core/buffer_view.h"
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/warps/fm.h"
#include "dsp/fixed/osc/analog/warps/ring.h"
#include "dsp/fixed/osc/analog/warps/sync.h"
#include <algorithm>
#include <argon.hpp>

namespace deluge::dsp::fixed::analog {
// Named rather than anonymous: the DSP library is a unity build
namespace part_internal {

/// 1 / n for each block length n up to kMaxBlock, the same as dividing (a constant expression divides exactly as the
/// VFP does): a load, where the VFP's divide takes about 15 cycles and holds up whatever comes after it. (0 for n = 0)
constexpr std::array<float, kMaxBlock + 1> kPerN = [] {
	std::array<float, kMaxBlock + 1> per_n{};
	for (size_t n = 1; n <= kMaxBlock; n++) {
		per_n[n] = 1.f / static_cast<float>(n);
	}
	return per_n;
}();

/// Whether @p setup is to be rendered at all this block
[[gnu::always_inline]] inline bool sounding(const OscillatorSetup* setup) {
	return setup != nullptr && setup->state != nullptr && !setup->gain.is_zero();
}

/// Oscillator @p setup into @p out (render_unit_into()), read where @p source says. Out of line, a function for each
/// core, phase source and whether it adds, each one loop: the source, passed by value, lives in registers through it
template <OscillatorCore C, bool kAdd, class Source>
[[gnu::noinline]] void write_unit(int32_t* out, int32_t n, const OscillatorSetup& setup, float per_n, Source source) {
	render_unit_into<C, kAdd>(out, n, setup.increment, setup.params, OutputGain::from(setup.gain, per_n),
	                          setup.band_limit, source, *setup.state);
}

/// Oscillator @p setup into @p out, hard synced by @p warper (SyncWarp): its phase restarted wherever the warper, the
/// master, wraps (SyncedPhase, made here so that it too lives in registers through the loop), and the master moved on
template <OscillatorCore C, bool kAdd>
[[gnu::noinline]] void write_synced(int32_t* out, int32_t n, const OscillatorSetup& setup, const WarperSetup& warper,
                                    float per_n) {
	const uint32_t master = SyncWarp::increment(setup.increment, warper.params);
	const uint32_t slave = SyncWarp::oscillator_increment(setup.increment, warper.params);
	SyncedPhase source{n, *warper.state, master, setup.state->phase, slave};
	render_unit_into<C, kAdd>(out, n, slave, setup.params, OutputGain::from(setup.gain, per_n), setup.band_limit,
	                          source, *setup.state);
	source.finish(n, *warper.state);
}

/// A pair: oscillator @p setup (sounding) into @p out, adding to it if @p add, with @p warper on it (which may be
/// off). The warper's part comes first, the same whatever the oscillator's core: an FM or ring warper's sine rendered
/// into the scratch block its oscillator's pass then reads. A sync warper renders nothing
[[gnu::always_inline]] inline void render_pair(int32_t* out, int32_t n, const OscillatorSetup& setup,
                                               const WarperSetup& warper, float per_n, bool add, Scratch& scratch) {
	// The oscillator, of core C, read where `source` says
	const auto write = [&]<class C>(auto source) __attribute__((always_inline)) {
		if (add) {
			write_unit<C, true>(out, n, setup, per_n, source);
		}
		else {
			write_unit<C, false>(out, n, setup, per_n, source);
		}
	};
	switch (warper.state != nullptr ? warper.type : WarpType::OFF) {
	case WarpType::OFF:
		with_core(setup.model, [&]<class C>() {
			if constexpr (kSmoothCore<C>) {
				// A smooth core (a sine) has the one loop, FM'd or not: on its own it reads zeros for offsets. On the
				// plain ramp it'd be a loop of its own that's no quicker (llvm-mca)
				write.template operator()<C>(StoredOffsets{kNoOffsets.data()});
			}
			else {
				write.template operator()<C>(PlainRamp{});
			}
		});
		return;
	case WarpType::FM: {
		const FmWarp::Core::Coeffs sine = FmWarp::Core::coeffs(warper.params); // once, for the sine and its slew
		const uint32_t increment = FmWarp::increment(setup.increment, warper.params);
		const Argon<float> depths = FmWarp::depths(warper.params);
		FmWarp::render(sine, scalar_lane<0>(depths), scalar_lane<1>(depths), increment, n, per_n, *warper.state,
		               scratch.offsets.data());
		with_core(setup.model, [&]<class C>() {
			if constexpr (kSmoothCore<C>) {
				write.template operator()<C>(StoredOffsets{scratch.offsets.data()});
			}
			else {
				// A core with edges is band limited from where it read each sample, bounded by how fast the sine moves
				// it
				const uint32_t slew = setup.band_limit ? FmWarp::slew(warper.params, sine, increment, per_n) : 0u;
				write.template operator()<C>(RecordedOffsets{scratch.offsets.data(), slew});
			}
		});
		return;
	}
	case WarpType::RING:
		RingWarp::render(warper.params, RingWarp::increment(setup.increment, warper.params), n, per_n, *warper.state,
		                 scratch.multipliers.data());
		with_core(setup.model,
		          [&]<class C>() { write.template operator()<C>(Multiplied{scratch.multipliers.data()}); });
		return;
	case WarpType::SYNC:
		with_core(setup.model, [&]<class C>() {
			if (add) {
				write_synced<C, true>(out, n, setup, warper, per_n);
			}
			else {
				write_synced<C, false>(out, n, setup, warper, per_n);
			}
		});
		return;
	}
}

/// Warper @p warper (on) over a block its oscillator isn't heard in: moved on as if it had rendered, so it's where it
/// should be when the oscillator's heard again. @p pitch is the oscillator's increment (0 if there's none)
[[gnu::noinline]] void advance_unheard(const WarperSetup& warper, uint32_t pitch, int32_t n) {
	UnitState& state = *warper.state;
	if (warper.type == WarpType::SYNC) {
		state.phase += SyncWarp::increment(pitch, warper.params) * static_cast<uint32_t>(n);
		state.read_phase = state.phase;
		state.held = 0.f; // a master has no sound
		return;
	}
	// FM's and ring's sine: where it would have got to, and the sample it would be holding (its last, read there)
	using Sine = FmWarp::Core;
	state.phase += FmWarp::increment(pitch, warper.params) * static_cast<uint32_t>(n);
	state.read_phase = state.phase;
	Argon<float> last = Sine::evaluate(Sine::coeffs(warper.params), Lanes<>{Argon<uint32_t>{state.phase}});
	state.held = last.GetLane<0>();
}

} // namespace part_internal

void render_part(const std::array<const OscillatorSetup*, 2>& oscillators, const std::array<WarperSetup, 2>& warpers,
                 Buffer out, Output output, Scratch& scratch) {
	using namespace part_internal;
	const auto n = static_cast<int32_t>(out.size());
	const float per_n = kPerN[n];
	int32_t* raw = raw_view(out).data();
	bool add = output == Output::ADD; // the first pair to write overwrites, unless the output's to be added to
	for (const size_t pair : {size_t{0}, size_t{1}}) {
		const OscillatorSetup* setup = oscillators[pair];
		const WarperSetup& warper = warpers[pair];
		if (!sounding(setup)) {
			if (warper.type != WarpType::OFF && warper.state != nullptr) [[unlikely]] {
				advance_unheard(warper, setup != nullptr ? setup->increment : 0u, n);
			}
			continue;
		}
		render_pair(raw, n, *setup, warper, per_n, add, scratch);
		add = true;
	}
	if (!add) {
		std::fill_n(raw, n, 0); // nothing sounding, and the output's to be overwritten
	}
}

} // namespace deluge::dsp::fixed::analog
