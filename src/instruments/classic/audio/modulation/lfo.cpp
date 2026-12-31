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

/// @file
/// @brief The LFO's block and its events: seating a wave, a note-on and a transport resync.
module deluge.instruments.classic.audio.modulation;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.instruments.classic.types;

namespace deluge::instruments::classic::audio::modulation {
namespace {

static_assert(std::to_underlying(types::LFOType::Sine) == 0 && std::to_underlying(types::LFOType::Triangle) == 1
              && std::to_underlying(types::LFOType::Square) == 2 && std::to_underlying(types::LFOType::Saw) == 3
              && std::to_underlying(types::LFOType::SampleAndHold) == 4
              && std::to_underlying(types::LFOType::RandomWalk) == 5
              && std::to_underlying(types::LFOType::Warbler) == 6);

/// The phase at a wave's negative extreme: the saw's at half a turn, the sine's at three quarters; the others start
/// at 0 (the square's positive extreme, kept as it always was).
[[nodiscard]] dsp::UQ<32> negative_extreme(types::LFOType shape) {
	switch (shape) {
	case types::LFOType::Saw:
		return dsp::uq<32>(0.5);
	case types::LFOType::Sine:
		return dsp::uq<32>(0.75);
	default:
		return dsp::UQ<32>{};
	}
}

/// The phase at a wave's zero crossing: the triangle's at a quarter turn, the sine's at 0.
[[nodiscard]] dsp::UQ<32> zero(types::LFOType shape) {
	return shape == types::LFOType::Triangle ? dsp::uq<32>(0.25) : dsp::UQ<32>{};
}

} // namespace

void Lfo::seat(types::LFOType shape) {
	switch (shape) {
	case types::LFOType::Sine:
		wave.emplace<lfo_wave::Sine>();
		break;
	case types::LFOType::Triangle:
		wave.emplace<lfo_wave::Triangle>();
		break;
	case types::LFOType::Square:
		wave.emplace<lfo_wave::Square>();
		break;
	case types::LFOType::Saw:
		wave.emplace<lfo_wave::Saw>();
		break;
	case types::LFOType::SampleAndHold:
		wave.emplace<lfo_wave::SampleHold>();
		break;
	case types::LFOType::RandomWalk:
		wave.emplace<lfo_wave::RandomWalk>();
		break;
	case types::LFOType::Warbler:
		wave.emplace<lfo_wave::Warbler>();
		break;
	}
	period_open = false;
}

void Lfo::select(types::LFOType shape) {
	if (wave.index() != std::to_underlying(shape)) [[unlikely]] {
		seat(shape);
	}
}

template <class Wave>
[[gnu::always_inline]] inline dsp::Q<31> Lfo::run(Wave& w, const LfoBlock& b, dsp::fixed::Cong& noise) {
	const dsp::UQ<32> increment = Wave::increment(b.increment);
	const dsp::UQ<32> end = dsp::advanced(phase, increment, b.samples);
	const bool starts = (phase == dsp::UQ<32>{} && !period_open) || (end < phase && end != dsp::UQ<32>{});
	const lfo_wave::Block block{.phase = phase, .increment = increment, .samples = b.samples, .period_starts = starts};
	dsp::Q<31> value;
	if constexpr (requires { Wave::value(phase); }) {
		value = Wave::value(block.phase);
	}
	else {
		value = w.render(block, noise);
	}
	// A read of no samples leaves the phase where it is: its period has had its draw if one started
	period_open = b.samples == 0 && (period_open || starts);
	phase = end;
	return value;
}

dsp::Q<31> Lfo::render(const LfoBlock& block, dsp::fixed::Cong& noise) {
	select(block.shape);
	switch (wave.index()) {
	case 0:
		return run(*std::get_if<0>(&wave), block, noise);
	case 1:
		return run(*std::get_if<1>(&wave), block, noise);
	case 2:
		return run(*std::get_if<2>(&wave), block, noise);
	case 3:
		return run(*std::get_if<3>(&wave), block, noise);
	case 4:
		return run(*std::get_if<4>(&wave), block, noise);
	case 5:
		return run(*std::get_if<5>(&wave), block, noise);
	default:
		return run(*std::get_if<6>(&wave), block, noise);
	}
}

dsp::Q<31> Lfo::note_on(types::LFOType shape, dsp::fixed::Cong& noise) {
	seat(shape);
	phase = negative_extreme(shape);
	// A read of no samples: a wave starting at phase 0 has its period's draw here, and its first block holds it
	return render({.samples = 0, .shape = shape, .increment = {}}, noise);
}

void Lfo::resync(types::LFOType shape, types::LfoResync kind, dsp::UQ<32> offset) {
	if (kind == types::LfoResync::ResetState) {
		seat(shape);
	}
	else {
		select(shape);
	}
	const bool from_zero = shape == types::LFOType::Sine || shape == types::LFOType::Triangle;
	phase = add_wrap(from_zero ? zero(shape) : negative_extreme(shape), offset);
	period_open = false;
}

} // namespace deluge::instruments::classic::audio::modulation
