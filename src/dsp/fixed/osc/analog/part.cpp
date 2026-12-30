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
#include "dsp/fixed/osc/analog/warps/phase_distortion.h"
#include "dsp/fixed/osc/analog/warps/ring.h"
#include "dsp/fixed/osc/analog/warps/sync.h"
#include <algorithm>
#include <argon.hpp>
#include <type_traits>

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

/// Oscillator @p setup into @p out (render_unit_into()), read where @p source says, added onto @p onto: @p out, or
/// silence() to overwrite it. Out of line, a function for each core and phase source, each one loop: the source, passed
/// by value, lives in registers through it. It only adds, onto silence to overwrite, so there's one loop for each, not
/// one that adds and one that overwrites (a kilobyte or more of code each)
template <OscillatorCore C, class Source>
[[gnu::noinline]] void write_unit(int32_t* out, int32_t n, const OscillatorSetup& setup, float per_n,
                                  const int32_t* onto, Source source) {
	render_unit_into<C, true>(out, n, setup.increment, setup.params, OutputGain::from(setup.gain, per_n),
	                          setup.band_limit, source, *setup.state, onto);
}

/// The core a synced oscillator of core @p C is rendered with
template <OscillatorCore C>
using SyncedCore = std::conditional_t<std::is_same_v<C, SineCore>, SyncedSineCore, C>;

/// Oscillator @p setup into @p out, added onto @p onto as write_unit()'s is, hard synced by @p warper (SyncWarp): its
/// phase restarted wherever the warper, the master, wraps (SyncedPhase, made here so that it too lives in registers
/// through the loop), and the master moved on
template <OscillatorCore C>
[[gnu::noinline]] void write_synced(int32_t* out, int32_t n, const OscillatorSetup& setup, const WarperSetup& warper,
                                    float per_n, const int32_t* onto) {
	const uint32_t master = SyncWarp::increment(setup.increment, warper.ratio);
	const uint32_t slave = SyncWarp::oscillator_increment(setup.increment, warper.ratio);
	SyncedPhase source{n, *warper.state, master, setup.state->phase, slave};
	render_unit_into<SyncedCore<C>, true>(out, n, slave, setup.params, OutputGain::from(setup.gain, per_n),
	                                      setup.band_limit, source, *setup.state, onto);
	source.finish(n, *warper.state);
}

/// A pair: oscillator @p setup (sounding) into @p out, added onto @p onto (@p out, or silence() to overwrite it), with
/// @p warper on it (which may be off). The warper's part comes first, the same whatever the oscillator's core: an FM or
/// ring warper's sine rendered into the scratch block its oscillator's pass then reads. A sync warper renders nothing
[[gnu::always_inline]] inline void render_pair(int32_t* out, int32_t n, const OscillatorSetup& setup,
                                               const WarperSetup& warper, float per_n, const int32_t* onto,
                                               Scratch& scratch) {
	// The oscillator, of core C, read where `source` says
	const auto write = [&]<class C>(auto source)
	                       __attribute__((always_inline)) { write_unit<C>(out, n, setup, per_n, onto, source); };
	// Read at the phase offsets in the scratch block
	const auto write_offset = [&]() __attribute__((always_inline)) {
		with_core(setup.model, [&]<class C>() {
			if constexpr (kSmoothCore<C>) {
				write.template operator()<C>(StoredOffsets{scratch.offsets.data()});
			}
			else {
				// A core with edges is band limited from where it read each sample
				write.template operator()<C>(RecordedOffsets{scratch.offsets.data()});
			}
		});
	};
	switch (warper.state != nullptr ? warper.type : WarpType::OFF) {
	case WarpType::PHASE_DISTORTION:
		if (!PhaseDistortionWarp::is_off(warper.params)) {
			PhaseDistortionWarp::render(warper, setup.model, setup.state->phase, setup.increment, n, per_n,
			                            scratch.offsets.data());
			write_offset();
			return;
		}
		// Its bends move on, in step with the oscillator for when it's back
		PhaseDistortionWarp::advance(*warper.state, PhaseDistortionWarp::increment(setup.increment, warper.ratio), n);
		[[fallthrough]];
	case WarpType::OFF:
		with_core(setup.model, [&]<class C>() { write.template operator()<C>(PlainRamp{}); });
		return;
	case WarpType::FM: {
		const uint32_t increment = FmWarp::increment(setup.increment, warper.ratio);
		FmWarp::render(warper.params, increment, n, per_n, *warper.state, scratch.offsets.data());
		write_offset();
		return;
	}
	case WarpType::RING:
		RingWarp::render(warper.params, RingWarp::increment(setup.increment, warper.ratio), n, per_n, *warper.state,
		                 scratch.multipliers.data());
		with_core(setup.model,
		          [&]<class C>() { write.template operator()<C>(Multiplied{scratch.multipliers.data()}); });
		return;
	case WarpType::SYNC:
		with_core(setup.model, [&]<class C>() { write_synced<C>(out, n, setup, warper, per_n, onto); });
		return;
	}
}

/// Warper @p warper (on) over a block its oscillator isn't heard in: moved on as if it had rendered, so it's where it
/// should be when the oscillator's heard again. @p pitch is the oscillator's increment (0 if there's none)
[[gnu::noinline]] void advance_unheard(const WarperSetup& warper, uint32_t pitch, int32_t n) {
	if (warper.type == WarpType::PHASE_DISTORTION) {
		return; // its bends are in step with its oscillator, which waits too
	}
	UnitState& state = *warper.state;
	if (warper.type == WarpType::SYNC) {
		state.phase += SyncWarp::increment(pitch, warper.ratio) * static_cast<uint32_t>(n);
		state.read_phase = state.phase;
		state.held = 0.f; // a master has no sound
		return;
	}
	// FM's and ring's sine: where it would have got to, and the sample it would be holding (its last, read there)
	using Sine = FmWarp::Core;
	state.phase += FmWarp::increment(pitch, warper.ratio) * static_cast<uint32_t>(n);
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
	// Every pair adds: the first to write onto silence if the block's to be overwritten, the rest onto it
	const int32_t* onto = output == Output::ADD ? raw : silence();
	for (const size_t pair : {size_t{0}, size_t{1}}) {
		const OscillatorSetup* setup = oscillators[pair];
		const WarperSetup& warper = warpers[pair];
		if (!sounding(setup)) {
			if (warper.type != WarpType::OFF && warper.state != nullptr) [[unlikely]] {
				advance_unheard(warper, setup != nullptr ? setup->increment : 0u, n);
			}
			continue;
		}
		render_pair(raw, n, *setup, warper, per_n, onto, scratch);
		onto = raw;
	}
	if (onto != raw) {
		std::fill_n(raw, n, 0); // nothing sounding, and the output's to be overwritten
	}
}

} // namespace deluge::dsp::fixed::analog
