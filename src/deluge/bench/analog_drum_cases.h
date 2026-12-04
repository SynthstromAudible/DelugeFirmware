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

#include "bench/analog_drums.h"
#include "dsp/core/mono.h"
#include "dsp/fixed/envelope/expo_decay.h"
#include "dsp/fixed/envelope/strike.h"
#include "dsp/fixed/filter/chamberlin_svf.h"
#include "dsp/fixed/filter/leaky_integrator.h"
#include "dsp/fixed/osc/square_cluster.h"

#include <cstddef>
#include <cstdint>
#include <optional>

/// @file
/// @brief The analog-drum list's cases: the fixed drum kernels in Mono (none is lane-packable), and the four
/// drums assembled from them (bench/analog_drums.h), each configured once at setup through analog_drum_voicing at
/// 44.1 kHz with MI's word, as the voicing ships. The triggered cases retrigger every eight blocks, on the block's
/// first sample.
namespace deluge::bench {

/// @brief Mono<Strike>: the bass drum's 8.4× pulse, with a pedestal, retriggered.
class StrikeCase {
public:
	static constexpr std::size_t kLanes = 1; ///< One voice.
	void setup(std::size_t n);               ///< Configures it from rest.
	void block(std::size_t n);               ///< Renders one block.

private:
	dsp::Mono<dsp::fixed::Strike> mono_;
	dsp::Q<27> level_{}; ///< The pulse's level, from the voicing at setup: block() is timed, so it never voices.
	std::size_t count_ = 0;
};

/// @brief Mono<ChamberlinSvf<P>> on full-scale noise (Q27, so ±1 of 16): the bass drum's resonator (BAND, punch) for
/// P = 1, the hat's coloration (HIGH, two passes, full punch) for 2.
template <int P>
class AnalogDrumSvfCase {
public:
	static constexpr std::size_t kLanes = 1; ///< One voice.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Mono<dsp::fixed::ChamberlinSvf<P>> mono_;
};

/// @brief Mono<SquareCluster<6>>: the hat's metal.
class SquareClusterCase {
public:
	static constexpr std::size_t kLanes = 1; ///< One voice.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Mono<dsp::fixed::SquareCluster<6>> mono_;
};

/// @brief Mono<LeakyIntegrator> on the noise: the bass drum's tone filter at its middle setting.
class LeakyIntegratorCase {
public:
	static constexpr std::size_t kLanes = 1; ///< One voice.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Mono<dsp::fixed::LeakyIntegrator> mono_;
};

/// @brief Mono<ExpoDecay>: the FM drum's amplitude envelope, retriggered.
class ExpoDecayCase {
public:
	static constexpr std::size_t kLanes = 1; ///< One voice.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Mono<dsp::fixed::ExpoDecay> mono_;
	std::size_t count_ = 0;
};

/// @brief One of MI's drums (bench/analog_drums.h: BassDrum, SnareDrum, Hat, FmDrum) at MI's middle knobs,
/// retriggered; the snare and the FM drum read the noise. For the FM drum, @p Noise is its fourth knob: 32768 leaves
/// noise and overdrive off, below it overdrives, above it blends noise.
template <class Drum, uint16_t Noise = 32768>
class AnalogDrumCase {
public:
	static constexpr std::size_t kLanes = 1; ///< One voice.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	std::optional<Drum> drum_;
	std::size_t count_ = 0;
};

} // namespace deluge::bench
