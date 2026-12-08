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
#include "dsp/core/mono.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly.h"
#include "dsp/core/sample.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/physical/fir_string.h"
#include "dsp/float/physical/modal_bank.h"
#include "dsp/float/physical/modal_resonator.h"
#include "dsp/float/physical/string.h"

#include <array>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief The physical list's cases: fp::ModalBank in its three placements and its per-block voicing, fp::String in
/// both modes and both line layouts, the reduced-rate string, and the hardware reciprocal against a portable one.
/// @details Every case runs under flush-to-zero (FloatBenchFlush, cases.h) over physical_cases.cpp's noise input.
/// Each component is configured once, at setup, from the voicing layer at 44.1 kHz; the configure case times the
/// voicing and the configure alone, so that per-block cost reads apart from the per-sample one. The strings' lines
/// are one SDRAM buffer every string case shares in turn, as an engine's arena would hold them.
namespace deluge::bench {

/// @brief `Mono<ModalBank<M>>`, M modes at 110 Hz, from the noise input into left and right.
template <std::size_t M>
class ModalMonoCase {
public:
	using Component = dsp::Mono<dsp::fp::ModalBank<M>>; ///< The component timed.
	void setup(std::size_t n);                          ///< Voices and configures it from rest.
	void block(std::size_t n);                          ///< Renders one block.
	[[nodiscard]] const Component& component() const { return mono_; }

private:
	Component mono_;
	dsp::fp::Signal in_;
	dsp::fp::Buffer left_;
	dsp::fp::Buffer right_;
};

/// @brief `Poly<ModalBank<64>, 4>`: four 64-mode resonators, one per lane (lanes as voices), at 110·(1 + l/4) Hz.
/// Cycles per channel-sample.
class ModalPolyCase {
public:
	static constexpr std::size_t kLanes = 4;                ///< The voices.
	using Component = dsp::Poly<dsp::fp::ModalBank<64>, 4>; ///< The component timed.
	void setup(std::size_t n);
	void block(std::size_t n);
	[[nodiscard]] const Component& component() const { return poly_; }

private:
	Component poly_;
	std::array<dsp::fp::Signal, 4> in_;
	std::array<dsp::fp::Buffer, 4> left_;
	std::array<dsp::fp::Buffer, 4> right_;
};

/// @brief `Bank<ModalBank<16>, 4, mix::Sum>`: one 64-mode resonator, mode i in lane i mod 4 (lanes as modes). Cycles
/// per input sample: the whole resonator's work.
class ModalBankCase {
public:
	using Component = dsp::Bank<dsp::fp::ModalBank<16>, 4, dsp::mix::Sum>; ///< The component timed.
	void setup(std::size_t n);
	void block(std::size_t n);
	[[nodiscard]] const Component& component() const { return bank_; }

private:
	Component bank_;
	dsp::fp::Signal in_;
	dsp::fp::Buffer left_;
	dsp::fp::Buffer right_;
};

/// @brief One block's `modal_voicing<64>` and `Mono<ModalBank<64>>::configure`, no render: the per-block reconfigure.
/// The structure knob moves every block, so the voicing never repeats.
class ModalConfigureCase {
public:
	using Component = dsp::Mono<dsp::fp::ModalBank<64>>; ///< The component configured.
	void setup(std::size_t n);
	void block(std::size_t n);
	[[nodiscard]] const Component& component() const { return mono_; }

private:
	Component mono_;
	std::size_t block_ = 0;
};

/// @brief `fp::ModalResonator`: the 64 modes as four lanes of 16, rendered modes outer, at 110 Hz; the modal kind's
/// resonator. With @p Glide it glides every block (110 Hz to 165 Hz and back), voiced once a block at its target and
/// its terms ramped across the block, as the kind glides.
template <bool Glide>
class ModalResonatorCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	dsp::fp::ModalResonator resonator_;
	dsp::fp::Signal in_;
	dsp::fp::Buffer left_;
	dsp::fp::Buffer right_;
	uint32_t block_ = 0;
};

/// @brief `Mono<String<L>>` at 110 Hz, PLAIN or (@p Dispersion) DISPERSION at structure 0.9, excited by the noise
/// input at −20 dB.
template <dsp::fp::delay::Layout L, bool Dispersion>
class StringMonoCase {
public:
	using Component = dsp::Mono<dsp::fp::String<L>>; ///< The component timed.
	void setup(std::size_t n);
	void block(std::size_t n);
	[[nodiscard]] const Component& component() const { return mono_; }

private:
	Component mono_;
	dsp::fp::Signal excitation_;
	dsp::fp::Signal noise_;
	dsp::fp::Buffer out_;
	dsp::fp::Buffer aux_;
};

/// @brief `Poly<String<L>, 4>`, lanes at different pitches: 110, 147, 196 and 262 Hz, or (@p Low) 15, 18, 21 and
/// 24 Hz, all four in the reduced-rate range. Cycles per channel-sample.
template <dsp::fp::delay::Layout L, bool Dispersion, bool Low = false>
class StringPolyCase {
public:
	static constexpr std::size_t kLanes = 4;            ///< The strings.
	using Component = dsp::Poly<dsp::fp::String<L>, 4>; ///< The component timed.
	void setup(std::size_t n);
	void block(std::size_t n);
	[[nodiscard]] const Component& component() const { return poly_; }

private:
	Component poly_;
	std::array<dsp::fp::Signal, 4> excitation_;
	std::array<dsp::fp::Signal, 4> noise_;
	std::array<dsp::fp::Buffer, 4> out_;
	std::array<dsp::fp::Buffer, 4> aux_;
};

/// @brief @p N held fp::FirString voices (lanes as time) at 110·(1 + v/16) Hz, each over its own line and state,
/// driven by the excitation stream: the lines in on-chip SRAM, or (@p Sdram) in SDRAM, as a voice pool's slot-owned
/// lines would be. Cycles per sample of all N: what the lines' placement costs.
template <bool Sdram, std::size_t N>
class FirLinesCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	std::array<dsp::fp::FirStringState, N> states_{};
};

/// @brief deluge.fx.sympathetic at its defaults over the noise stream, a stereo block processed in place: its eight
/// strings' lines in SDRAM (the Large placement it asks), its scratch on-chip; with @p Glide the root moves every block
/// (a cabled LOWEST_HELD_NOTE moving), so every string glides. Cycles per frame: the kind's cost_per_sample.
template <bool Glide>
class SympatheticCase {
public:
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	std::size_t blocks_ = 0;
};

/// @brief 1/x over Pack<f32, 4>, a block of four-lane frames: NEON's estimate refined twice (@p Hardware, the
/// library's `reciprocal`), or a portable form written here, a bit-trick seed refined three times, to confirm the
/// choice. Cycles per channel-sample.
template <bool Hardware>
class ReciprocalCase {
public:
	static constexpr std::size_t kLanes = 4; ///< The lanes.
	void setup(std::size_t n);
	void block(std::size_t n);

private:
	const dsp::f32* in_ = nullptr;
	dsp::f32* out_ = nullptr;
};

} // namespace deluge::bench
