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

// Spec helpers for the fixed oscillator kernels: one built at a phase, and its next samples as words.
#pragma once

#include "dsp/core/buffer_view.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/types.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace oscillator_kernels {

/// @brief @p K's oscillator for @p settings, its phase at @p phase.
template <deluge::dsp::generator_kernel K>
deluge::dsp::Mono<K> at_phase(const typename K::Settings& settings, deluge::dsp::UQ<32> phase) {
	deluge::dsp::Mono<K> osc{settings};
	osc.template on<&K::seek>(phase);
	return osc;
}

/// @brief The next @p N samples of @p osc, as words.
template <std::size_t N, typename K>
std::array<int32_t, N> next(deluge::dsp::Mono<K>& osc) {
	std::array<int32_t, N> out{};
	osc.render_block(deluge::dsp::typed_view(std::span{out}));
	return out;
}

/// @brief One step of @p K from @p state, as words: the kernel's own vector, without Mono.
template <deluge::dsp::generator_kernel K>
std::array<int32_t, 4> step(const typename K::Settings& settings, typename K::State& state) {
	return K::step(K::coefficients(settings), deluge::dsp::EmptyBlock{}, state).raw().to_array();
}

} // namespace oscillator_kernels
