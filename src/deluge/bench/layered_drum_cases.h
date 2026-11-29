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

#include "dsp/core/mono.h"
#include "dsp/core/poly.h"
#include "dsp/core/sample.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/filter/chamberlin_svf.h"
#include "dsp/float/mod/random_slope.h"
#include "dsp/float/osc/tzfm_oscillator.h"
#include "dsp/float/physical/bore.h"
#include "dsp/float/physical/feedback_comb.h"
#include "dsp/float/physical/saturating_loop.h"
#include "dsp/float/shaping/bit_crush.h"
#include "dsp/float/shaping/clip_drive.h"
#include "dsp/float/shaping/folder.h"

#include <array>
#include <cstddef>

/// @file
/// @brief The layered-drum list's cases: the layered drum's kernels (the resonators, the FM layer's carrier,
/// modulator, noise filter and part stage, and the envelope's offset gates) in Mono and in Poly at four lanes.
/// @details Every case runs under flush-to-zero (FloatBenchFlush, cases.h) over layered_drum_cases.cpp's noise input,
/// each component configured once at setup through the layered-drum voicing at 44.1 kHz. The resonators' lines are one
/// SDRAM buffer the cases share in turn, as an engine's arena would hold them. A Poly case's cycles are per
/// channel-sample (kLanes 4).
namespace deluge::bench {

/// @brief A layered-drum resonator (P::K: FeedbackComb, SaturatingLoop or Bore) over its owner-held lines, on the noise
/// at −20 dB: `Mono` for @p N 1, `Poly<K, 4>` for 4. P names `K`, `settings(lane)` and `memory<V>(storage)`.
template <class P, std::size_t N>
class LayeredDrumResonatorCase {
public:
	static constexpr std::size_t kLanes = N; ///< The voices.
	void setup(std::size_t n);               ///< Configures it from rest, its lines zeroed.
	void block(std::size_t n);               ///< Renders one block.

private:
	dsp::Mono<typename P::K> mono_;
	dsp::Poly<typename P::K, 4> poly_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Buffer, 4> out_;
};

/// @brief The resonators' settings and lines, one policy each.
namespace layered_drum_settings {
/// The string's input comb at TUNE 0.6 + l/10.
struct Comb {
	using K = dsp::fp::FeedbackComb<>;
	static K::Settings settings(std::size_t lane);
	template <class V>
	static K::Memory memory(dsp::f32* storage);
};
/// The string's loop at DECAY 0.8, BODY 0.5, TUNE 0.6 + l/10.
struct Loop {
	using K = dsp::fp::SaturatingLoop<>;
	static K::Settings settings(std::size_t lane);
	template <class V>
	static K::Memory memory(dsp::f32* storage);
};
/// The tube at DECAY 0.8, BODY 0.5, TUNE 0.6 + l/10.
struct Tube {
	using K = dsp::fp::Bore<>;
	static K::Settings settings(std::size_t lane);
	template <class V>
	static K::Memory memory(dsp::f32* storage);
};
} // namespace layered_drum_settings

/// @brief The FM carrier in mode @p M at 110·(1 + l/4) Hz, FM depth A = 0.4, its modulator the noise: `Mono` for @p N
/// 1, `Poly<TzfmOscillator, 4>` for 4.
template <dsp::fp::TzfmOscillator::Mode M, std::size_t N>
class TzfmCase {
public:
	static constexpr std::size_t kLanes = N; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Mono<dsp::fp::TzfmOscillator> mono_;
	dsp::Poly<dsp::fp::TzfmOscillator, 4> poly_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Buffer, 4> out_;
};

/// @brief `Poly<RandomSlope, 4>` at MOD RATE 0.5 + l/10, on the noise.
class RandomSlopeCase {
public:
	static constexpr std::size_t kLanes = 4; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Poly<dsp::fp::RandomSlope, 4> poly_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Buffer, 4> out_;
};

/// @brief The layered drum's noise filter on the noise, swept by its magnitude: `Mono<ChamberlinSvf>` (the LP filter)
/// for
/// @p N 1, `Poly<ChamberlinSvf, 4>` with the HP, LP, BP and LP filters' gains for 4.
template <std::size_t N>
class ChamberlinCase {
public:
	static constexpr std::size_t kLanes = N; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Mono<dsp::fp::ChamberlinSvf> mono_;
	dsp::Poly<dsp::fp::ChamberlinSvf, 4> poly_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Signal, 4> cutoff_;
	std::array<dsp::fp::Buffer, 4> out_;
};

/// @brief The part stage: `Poly<Folder, 4>` (PARABOLIC) into `Poly<BitCrush, 4>` into `Poly<ClipDrive, 4>`, on the
/// noise, FOLD/BIT/DRIVE at 0.3 + l/10.
class PartStageCase {
public:
	static constexpr std::size_t kLanes = 4; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Poly<dsp::fp::Folder, 4> fold_;
	dsp::Poly<dsp::fp::BitCrush, 4> crush_;
	dsp::Poly<dsp::fp::ClipDrive, 4> drive_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Buffer, 4> a_;
	std::array<dsp::fp::Signal, 4> a_in_;
	std::array<dsp::fp::Buffer, 4> b_;
	std::array<dsp::fp::Signal, 4> b_in_;
	std::array<dsp::fp::Buffer, 4> out_;
};

/// @brief `Poly<Envelope, 4>` running the layered drum's amp EG, each lane re-gated every block at a different offset
/// (gate_on_at): the countdowns' cost, with a stage change most blocks.
class EnvelopeOffsetCase {
public:
	static constexpr std::size_t kLanes = 4; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Poly<dsp::fp::Envelope, 4> poly_;
	std::array<dsp::fp::Buffer, 4> out_;
	std::size_t n_ = 0;
};

} // namespace deluge::bench
