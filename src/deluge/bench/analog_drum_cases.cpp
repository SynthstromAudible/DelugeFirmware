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

#include "bench/analog_drum_cases.h"

#include "bench/cases.h"
#include "dsp/fixed/noise/noise.h"
#include "dsp/fixed/voicing/analog_drum_voicing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::bench {

namespace {

using dsp::f32;
using dsp::Q;
namespace fx = dsp::fixed;
namespace pv = dsp::fixed::analog_drum;

constexpr f32 kRate = 44100.F;
constexpr uint32_t kSeed = 0x9EA5'D7A0;
/// MI's knobs at their middles.
constexpr std::array<uint16_t, 4> kKnobs{32768, 32768, 32768, 32768};
/// Blocks between retriggers.
constexpr std::size_t kRetrigger = 8;

/// @brief The input and output streams, kMaxBlock samples each.
struct AnalogDrumBlocks {
	alignas(16) std::array<Q<27>, kMaxBlock> noise27;  ///< Full-scale noise at Q27 (±1 of its 16).
	alignas(16) std::array<Q<31>, kMaxBlock> noise31;  ///< Noise at full scale, Q31: the snare's and FM drum's.
	alignas(16) std::array<Q<27>, kMaxBlock> output27; ///< A Q27 output.
	alignas(16) std::array<Q<31>, kMaxBlock> output31; ///< A Q31 output.
};

AnalogDrumBlocks analog_drum_blocks{};

void fill_inputs() {
	fx::SeededNoise noise{kSeed};
	for (std::size_t i = 0; i < kMaxBlock; ++i) {
		// Boundary: the generator's word is a full-scale Q31 sample.
		const Q<31> x = Q<31>::from_raw(noise.render());
		analog_drum_blocks.noise31[i] = x;
		analog_drum_blocks.noise27[i] = dsp::as_floor<Q<27>>(x);
	}
}

[[nodiscard]] std::span<const Q<27>> noise27(std::size_t n) {
	return std::span<const Q<27>>{analog_drum_blocks.noise27}.first(n);
}
[[nodiscard]] std::span<Q<27>> out27(std::size_t n) {
	return std::span{analog_drum_blocks.output27}.first(n);
}
[[nodiscard]] std::span<Q<31>> out31(std::size_t n) {
	return std::span{analog_drum_blocks.output31}.first(n);
}

/// @brief Whether this block retriggers, counting it.
[[nodiscard]] bool retrigger(std::size_t& count) {
	return (count++ % kRetrigger) == 0;
}

} // namespace

void StrikeCase::setup(std::size_t /*n*/) {
	fill_inputs();
	const pv::BassDrumSettings s = pv::bass_drum(kKnobs, false, kRate);
	fx::Strike::Settings strike = s.pulse_down;
	strike.pedestal = s.pedestal_gate.pedestal;
	mono_.configure(strike);
	mono_.reset();
	level_ = s.up_level;
	count_ = 0;
}

void StrikeCase::block(std::size_t n) {
	if (retrigger(count_)) {
		mono_.on<&fx::Strike::trigger_at>(uint32_t{0}, level_);
	}
	mono_.render_block(out27(n));
}

template <int P>
void AnalogDrumSvfCase<P>::setup(std::size_t /*n*/) {
	fill_inputs();
	if constexpr (P == 1) {
		mono_.configure(pv::bass_drum(kKnobs, false, kRate).resonator);
	}
	else {
		auto s = pv::hat(kRate).coloration;
		s.punch = 1.F;
		mono_.configure(s);
	}
	mono_.reset();
}

template <int P>
void AnalogDrumSvfCase<P>::block(std::size_t n) {
	mono_.render_block(noise27(n), out27(n));
}

void SquareClusterCase::setup(std::size_t /*n*/) {
	fill_inputs();
	mono_.configure(pv::hat(kRate).metal);
	mono_.reset();
}

void SquareClusterCase::block(std::size_t n) {
	mono_.render_block(out27(n));
}

void LeakyIntegratorCase::setup(std::size_t /*n*/) {
	fill_inputs();
	mono_.configure(pv::bass_drum(kKnobs, false, kRate).tone);
	mono_.reset();
}

void LeakyIntegratorCase::block(std::size_t n) {
	mono_.render_block(noise27(n), out27(n));
}

void ExpoDecayCase::setup(std::size_t /*n*/) {
	fill_inputs();
	mono_.configure(pv::fm_drum(kKnobs, false, false, kRate).am);
	mono_.reset();
	count_ = 0;
}

void ExpoDecayCase::block(std::size_t n) {
	if (retrigger(count_)) {
		mono_.on<&fx::ExpoDecay::trigger_at>(uint32_t{0});
	}
	mono_.render_block(std::span{analog_drum_blocks.output31}.first(n));
}

template <class Drum, uint16_t Noise>
void AnalogDrumCase<Drum, Noise>::setup(std::size_t /*n*/) {
	fill_inputs();
	if constexpr (std::is_same_v<Drum, analog_drum::BassDrum>) {
		drum_.emplace(pv::bass_drum(kKnobs, false, kRate));
	}
	else if constexpr (std::is_same_v<Drum, analog_drum::SnareDrum>) {
		drum_.emplace(pv::snare_drum(kKnobs, false, kRate));
	}
	else if constexpr (std::is_same_v<Drum, analog_drum::Hat>) {
		drum_.emplace(pv::hat(kRate));
	}
	else {
		drum_.emplace(pv::fm_drum({kKnobs[0], kKnobs[1], kKnobs[2], Noise}, false, false, kRate));
	}
	count_ = 0;
}

template <class Drum, uint16_t Noise>
void AnalogDrumCase<Drum, Noise>::block(std::size_t n) {
	if (retrigger(count_)) {
		drum_->trigger_at(0);
	}
	if constexpr (std::is_same_v<Drum, analog_drum::SnareDrum>) {
		drum_->render(out31(n), noise27(n));
	}
	else if constexpr (std::is_same_v<Drum, analog_drum::FmDrum>) {
		drum_->render(out31(n), std::span<const Q<31>>{analog_drum_blocks.noise31}.first(n));
	}
	else {
		drum_->render(out31(n));
	}
}

template class AnalogDrumSvfCase<1>;
template class AnalogDrumSvfCase<2>;
template class AnalogDrumCase<analog_drum::BassDrum>;
template class AnalogDrumCase<analog_drum::SnareDrum>;
template class AnalogDrumCase<analog_drum::Hat>;
template class AnalogDrumCase<analog_drum::FmDrum>;
template class AnalogDrumCase<analog_drum::FmDrum, 16384>;
template class AnalogDrumCase<analog_drum::FmDrum, 49152>;

} // namespace deluge::bench
