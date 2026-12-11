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

#include "dsp/core/bank.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly.h"
#include "dsp/core/sample.h"
#include "dsp/core/sample_lanes.h"
#include "dsp/float/envelope/vactrol.h"
#include "dsp/float/filter/low_pass_gate.h"
#include "dsp/float/filter/svf_low_high.h"
#include "dsp/float/osc/event_oscillator.h"
#include "dsp/float/osc/fm_pair.h"
#include "dsp/float/osc/grainlet.h"
#include "dsp/float/osc/harmonic_bank.h"
#include "dsp/float/osc/quadrature_sine.h"
#include "dsp/float/osc/z_oscillator.h"
#include "dsp/float/shaping/clip_drive.h"
#include "dsp/float/shaping/folder.h"
#include "dsp/float/shaping/table_shaper.h"
#include "dsp/float/shaping/terrain.h"

#include <array>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief The macro list's cases: the Macro engine's primitive kernels (MI's macro-oscillator families A, B, C and I)
/// in Mono and in Poly at four lanes, the harmonic bank in both placements, and rsqrt two ways.
/// @details Every case runs under flush-to-zero (FloatBenchFlush, cases.h) over macro_cases.cpp's noise input, each
/// component configured once at setup at 44.1 kHz pitches. A Poly case's cycles are per channel-sample (kLanes 4).
namespace deluge::bench {

/// @brief The settings a macro case configures lane @p l with, for the kernel K: one policy per case.
/// @details Each policy names `K` and `static K::Settings settings(std::size_t lane)`.
namespace macro_settings {

/// EventOscillator in mode M at 110·(1 + l/4) Hz, pw 0.3, waveshape 0.6, its master an octave under.
template <dsp::fp::EventOscillator::Mode M>
struct Event {
	using K = dsp::fp::EventOscillator;
	static K::Settings settings(std::size_t lane);
};
/// FmPair at 110·(1 + l/4) Hz, ratio 1:2.5, amount 2, feedback 0.3.
struct Fm {
	using K = dsp::fp::FmPair;
	static K::Settings settings(std::size_t lane);
};
/// QuadratureSine at 110·(1 + l/4) Hz.
struct Quadrature {
	using K = dsp::fp::QuadratureSine;
	static K::Settings settings(std::size_t lane);
};
/// HarmonicBank<24> at 110·(1 + l/4) Hz, amplitudes 1/h.
struct Harmonic {
	using K = dsp::fp::HarmonicBank<24>;
	static K::Settings settings(std::size_t lane);
};
/// Grainlet at 110·(1 + l/4) Hz, formant 800 Hz, shape 0.4, bleed 0.2.
struct GrainletOsc {
	using K = dsp::fp::Grainlet;
	static K::Settings settings(std::size_t lane);
};
/// ZOscillator at 110·(1 + l/4) Hz, formant 1.2 kHz, shape 0.6, mode 0.4.
struct ZOsc {
	using K = dsp::fp::ZOscillator;
	static K::Settings settings(std::size_t lane);
};

} // namespace macro_settings

/// @brief `Mono<K>` of a generator (one output, or two for a stereo-output K), configured by policy P.
template <class P>
class MacroMonoCase {
public:
	using Component = dsp::Mono<typename P::K>; ///< The component timed.
	void setup(std::size_t n);                  ///< Configures it from rest.
	void block(std::size_t n);                  ///< Renders one block.
	[[nodiscard]] const Component& component() const { return mono_; }

private:
	Component mono_;
	dsp::fp::Buffer left_;
	dsp::fp::Buffer right_;
};

/// @brief `Poly<K, 4>` of a generator, lane l configured by policy P. Cycles per channel-sample.
template <class P>
class MacroPolyCase {
public:
	static constexpr std::size_t kLanes = 4;       ///< The voices.
	using Component = dsp::Poly<typename P::K, 4>; ///< The component timed.
	void setup(std::size_t n);
	void block(std::size_t n);
	[[nodiscard]] const Component& component() const { return poly_; }

private:
	Component poly_;
	std::array<dsp::fp::Buffer, 4> left_;
	std::array<dsp::fp::Buffer, 4> right_;
};

/// @brief `Bank<HarmonicBankStride4<6>, 4, mix::Sum>`: one 24-harmonic voice with lanes as harmonics. Cycles per
/// output sample: the whole voice's work.
class HarmonicStrideCase {
public:
	using Component = dsp::Bank<dsp::fp::HarmonicBankStride4<6>, 4, dsp::mix::Sum>; ///< The component timed.
	void setup(std::size_t n);
	void block(std::size_t n);
	[[nodiscard]] const Component& component() const { return bank_; }

private:
	Component bank_;
	dsp::fp::Buffer out_;
};

/// @brief `Poly<TableShaper, 4>` into `Poly<Folder, 4>` (FOLD), the waveshaping model's chain, from the noise input.
class ShaperFolderCase {
public:
	static constexpr std::size_t kLanes = 4; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Poly<dsp::fp::TableShaper, 4> shaper_;
	dsp::Poly<dsp::fp::Folder, 4> folder_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Buffer, 4> shaped_;
	std::array<dsp::fp::Signal, 4> shaped_in_;
	std::array<dsp::fp::Buffer, 4> out_;
};

/// @brief `Poly<Terrain, 4>` at index 2.5, x and y from two noise streams.
class TerrainCase {
public:
	static constexpr std::size_t kLanes = 4; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Poly<dsp::fp::Terrain, 4> terrain_;
	std::array<dsp::fp::Signal, 4> x_;
	std::array<dsp::fp::Signal, 4> y_;
	std::array<dsp::fp::Buffer, 4> out_;
};

/// @brief What an LpgVactrolCase times.
enum class LpgPart : uint8_t {
	BOTH,    ///< The vactrol into the gate.
	VACTROL, ///< The vactrol alone.
	GATE,    ///< The gate alone, on a vactrol output rendered once in setup.
};

/// @brief A vactrol (LEVEL, from the noise's magnitude) into a low-pass gate on the noise: every model's last stage,
/// in Mono (one lane) or Poly at four, both kernels or either alone. Cycles per channel-sample.
template <std::size_t N, LpgPart P = LpgPart::BOTH>
class LpgVactrolCase {
public:
	static constexpr std::size_t kLanes = N; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Poly<dsp::fp::Vactrol, 4> vactrol_poly_;
	dsp::Poly<dsp::fp::LowPassGate, 4> lpg_poly_;
	dsp::Mono<dsp::fp::Vactrol> vactrol_;
	dsp::Mono<dsp::fp::LowPassGate> lpg_;
	std::array<dsp::fp::Signal, 4> level_;
	std::array<dsp::fp::Signal, 4> audio_;
	std::array<dsp::fp::Buffer, 4> s_;
	std::array<dsp::fp::Signal, 4> s_in_;
	std::array<dsp::fp::Buffer, 4> out_;
};

/// @brief `Poly<SvfLowHigh, 4>` at 300·(1 + l) Hz, Q 8, on the noise, into low- and high-pass.
class SvfLowHighCase {
public:
	static constexpr std::size_t kLanes = 4; ///< The voices.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Poly<dsp::fp::SvfLowHigh, 4> svf_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Buffer, 4> lp_;
	std::array<dsp::fp::Buffer, 4> hp_;
};

/// @brief 1/√x over Pack<f32, 4>: NEON's estimate refined twice (@p Hardware, the library's `rsqrt`), or a portable
/// form written here, the bit-trick seed refined three times, to confirm the choice. Cycles per channel-sample.
template <bool Hardware>
class RsqrtCase {
public:
	static constexpr std::size_t kLanes = 4; ///< The lanes.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	const dsp::f32* in_ = nullptr;
	dsp::f32* out_ = nullptr;
};

/// @brief Where a placement case puts its one kernel: Mono, SampleLanes at four (one voice, its consecutive samples in
/// the lanes) or Poly at four (four voices, the ceiling; cycles per channel-sample).
enum class KernelPlacement : uint8_t { Mono, SampleLanes, Poly };

namespace sample_lanes_settings {
/// ClipDrive at drive 0.6, on the noise.
struct Clip {
	using K = dsp::fp::ClipDrive;
	static K::Settings settings();
};
/// Folder PARABOLIC at amount 0.3, on the noise: arithmetic only.
struct Parabolic {
	using K = dsp::fp::Folder;
	static K::Settings settings();
};
/// Folder FOLD at gain 0.3, on the noise: a curve read, a gather per lane.
struct Fold {
	using K = dsp::fp::Folder;
	static K::Settings settings();
};
} // namespace sample_lanes_settings

/// @brief One kernel of policy @p P, fed the noise, placed by @p Where: the placement's own measure, beside the
/// voice-level breakover.
template <class P, KernelPlacement Where>
class SampleLanesKernelCase {
public:
	/// The voices: four for Poly (cycles per channel-sample), else one.
	static constexpr std::size_t kLanes = Where == KernelPlacement::Poly ? 4 : 1;
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::Mono<typename P::K> mono_;
	dsp::SampleLanes<typename P::K, 4> lanes_;
	dsp::Poly<typename P::K, 4> poly_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Buffer, 4> out_;
};

} // namespace deluge::bench
