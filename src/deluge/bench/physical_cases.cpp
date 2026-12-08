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

#include "bench/physical_cases.h"

#include "bench/cases.h"
#include "board_config.h"
#include "dsp/fixed/noise/noise.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/physical/voicing.h"
#include "effects/kinds/sympathetic.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace deluge::bench {

namespace {

namespace voicing = dsp::fp::voicing;
using dsp::f32;
using dsp::fp::delay::Layout;

constexpr f32 kRate = 44100.f;
constexpr uint32_t kStringLength = 2048;
constexpr uint32_t kStretchLength = 1024;
constexpr uint32_t kSeed = 0x5EED'B0D7;

/// @brief The input and output streams: kMaxBlock samples for each of four input lanes and eight output streams.
/// @details Two input sets (excitation and noise), every stream 512 bytes, so no two streams sit a multiple of 1 KB
/// apart (the shared blocks' rule, in cases.cpp).
struct PhysicalBlocks {
	alignas(16) std::array<f32, kMaxBlock * 4> excitation; ///< The noise at −20 dB: the strings' excitation.
	alignas(16) std::array<f32, kMaxBlock * 4> noise;  ///< The noise at full scale: a modal input, a string's noise.
	alignas(16) std::array<f32, kMaxBlock * 8> output; ///< Left/out then right/aux, four streams each.
};

PhysicalBlocks physical_blocks{};

/// The strings' lines, the largest a case uses (four contiguous lanes), in SDRAM as an engine's arena would hold them.
constexpr std::size_t kStringFloats =
    dsp::fp::delay::storage_size<Layout::CONTIGUOUS, dsp::Pack<f32, 4>>(kStringLength);
constexpr std::size_t kStretchFloats =
    dsp::fp::delay::storage_size<Layout::CONTIGUOUS, dsp::Pack<f32, 4>>(kStretchLength);
PLACE_SDRAM_BSS std::array<f32, kStringFloats + kStretchFloats> string_lines;

/// The FIR string cases' lines, one per voice: the same arrays in on-chip SRAM and in SDRAM, so the cases differ only
/// in where the lines are.
constexpr std::size_t kFirLineFloats = dsp::fp::FirString<true>::kLineFloats;
constexpr std::size_t kFirVoices = 16;
alignas(16) std::array<std::array<f32, kFirLineFloats>, kFirVoices> fir_lines_sram{};
alignas(16) PLACE_SDRAM_BSS std::array<std::array<f32, kFirLineFloats>, kFirVoices> fir_lines_sdram;

/// Flush-to-zero for the list, set at the first case's setup on the device.
FloatBenchFlush physical_flush;

void fill_inputs() {
	dsp::fixed::SeededNoise noise{kSeed};
	for (std::size_t i = 0; i < physical_blocks.noise.size(); ++i) {
		const f32 x = static_cast<f32>(noise.render()) * (1.f / 2147483648.f);
		physical_blocks.noise[i] = x;
		physical_blocks.excitation[i] = 0.1f * x;
	}
}

[[nodiscard]] dsp::fp::Signal noise_stream(std::size_t lane, std::size_t n) {
	return {physical_blocks.noise.data() + (lane * kMaxBlock), n};
}
[[nodiscard]] dsp::fp::Signal excitation_stream(std::size_t lane, std::size_t n) {
	return {physical_blocks.excitation.data() + (lane * kMaxBlock), n};
}
[[nodiscard]] dsp::fp::Buffer output_stream(std::size_t stream, std::size_t n) {
	return {physical_blocks.output.data() + (stream * kMaxBlock), n};
}

/// Common setup: flush-to-zero, the tables, the inputs.
void prepare_list() {
	physical_flush.enable();
	voicing::build_tables();
	fill_inputs();
}

[[nodiscard]] voicing::ModalKnobs modal_knobs(f32 hz, std::size_t modes) {
	return {.sample_rate = kRate,
	        .frequency_hz = hz,
	        .structure = 0.4f,
	        .brightness = 0.6f,
	        .damping = 0.6f,
	        .position = 0.3f,
	        .spread = 0.7f,
	        .resolution = modes};
}

template <std::size_t M>
[[nodiscard]] typename dsp::fp::ModalBank<M>::Settings modal_settings(f32 hz) {
	typename dsp::fp::ModalBank<M>::Settings s{};
	voicing::modal_voicing<M>(modal_knobs(hz, M), s);
	return s;
}

template <Layout L>
[[nodiscard]] typename dsp::fp::String<L>::Settings string_settings(f32 hz, bool dispersion) {
	typename dsp::fp::String<L>::Settings s{};
	s.line_length = static_cast<f32>(kStringLength);
	voicing::string_voicing({.sample_rate = kRate,
	                         .frequency_hz = hz,
	                         .structure = dispersion ? 0.9f : 0.25f,
	                         .brightness = 0.6f,
	                         .damping = 0.7f,
	                         .position = 0.3f},
	                        s);
	return s;
}

/// The shared lines as a Memory for V's lanes, zeroed (outside the timed region).
template <Layout L, class V>
[[nodiscard]] typename dsp::fp::String<L>::Memory string_memory() {
	std::fill(string_lines.begin(), string_lines.end(), 0.f);
	f32* stretch = string_lines.data() + dsp::fp::delay::storage_size<L, V>(kStringLength);
	return {.string = {.data = string_lines.data(), .length = kStringLength},
	        .stretch = {.data = stretch, .length = kStretchLength}};
}

} // namespace

template <std::size_t M>
void ModalMonoCase<M>::setup(std::size_t n) {
	prepare_list();
	mono_.configure(modal_settings<M>(110.f));
	mono_.reset();
	in_ = noise_stream(0, n);
	left_ = output_stream(0, n);
	right_ = output_stream(4, n);
}

template <std::size_t M>
void ModalMonoCase<M>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	mono_.render_block(in_, left_, right_);
}

void ModalPolyCase::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		poly_.configure(l, modal_settings<64>(110.f * (1.f + (0.25f * static_cast<f32>(l)))));
		poly_.reset(l);
		in_[l] = noise_stream(l, n);
		left_[l] = output_stream(l, n);
		right_[l] = output_stream(4 + l, n);
	}
}

void ModalPolyCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	poly_.render_block(in_, left_, right_);
}

void ModalBankCase::setup(std::size_t n) {
	prepare_list();
	std::array<dsp::fp::ModalBank<16>::Settings, 4> lanes{};
	voicing::deinterleave_modes<16>(modal_settings<64>(110.f), lanes);
	for (std::size_t l = 0; l < 4; ++l) {
		bank_.configure(l, lanes[l]);
		bank_.reset(l);
	}
	in_ = noise_stream(0, n);
	left_ = output_stream(0, n);
	right_ = output_stream(4, n);
}

void ModalBankCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	bank_.render_block(in_, left_, right_);
}

void ModalConfigureCase::setup(std::size_t /*n*/) {
	prepare_list();
	block_ = 0;
}

void ModalConfigureCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	auto knobs = modal_knobs(110.f, 64);
	knobs.structure = 0.3f + (0.001f * static_cast<f32>(block_ % 256));
	++block_;
	dsp::fp::ModalBank<64>::Settings s{};
	voicing::modal_voicing<64>(knobs, s);
	mono_.configure(s);
}

namespace {
/// The 64 modes at @p hz as the resonator's four lanes.
[[nodiscard]] std::array<dsp::fp::ModalBank<16>::Settings, 4> resonator_lanes(f32 hz) {
	std::array<dsp::fp::ModalBank<16>::Settings, 4> lanes{};
	voicing::deinterleave_modes<16>(modal_settings<64>(hz), lanes);
	return lanes;
}
} // namespace

template <bool Glide>
void ModalResonatorCase<Glide>::setup(std::size_t n) {
	prepare_list();
	resonator_.reset();
	resonator_.configure(resonator_lanes(110.f), dsp::fp::TermChange::JUMP);
	in_ = noise_stream(0, n);
	left_ = output_stream(0, n);
	right_ = output_stream(4, n);
	block_ = 0;
}

template <bool Glide>
void ModalResonatorCase<Glide>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	if constexpr (Glide) {
		resonator_.configure(resonator_lanes(block_ % 2 == 0 ? 165.f : 110.f), dsp::fp::TermChange::GLIDE);
		++block_;
	}
	resonator_.render_block(in_, left_, right_);
}

template class ModalResonatorCase<false>;
template class ModalResonatorCase<true>;

template <Layout L, bool Dispersion>
void StringMonoCase<L, Dispersion>::setup(std::size_t n) {
	prepare_list();
	mono_.configure(string_settings<L>(110.f, Dispersion));
	mono_.reset();
	mono_.set_memory(string_memory<L, f32>());
	excitation_ = excitation_stream(0, n);
	noise_ = noise_stream(0, n);
	out_ = output_stream(0, n);
	aux_ = output_stream(4, n);
}

template <Layout L, bool Dispersion>
void StringMonoCase<L, Dispersion>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	mono_.render_block(excitation_, noise_, out_, aux_);
}

template <Layout L, bool Dispersion, bool Low>
void StringPolyCase<L, Dispersion, Low>::setup(std::size_t n) {
	prepare_list();
	constexpr std::array<f32, 4> kHz =
	    Low ? std::array<f32, 4>{15.f, 18.f, 21.f, 24.f} : std::array<f32, 4>{110.f, 147.f, 196.f, 262.f};
	poly_.set_memory(string_memory<L, dsp::Pack<f32, 4>>());
	for (std::size_t l = 0; l < 4; ++l) {
		poly_.configure(l, string_settings<L>(kHz[l], Dispersion));
		poly_.reset(l);
		excitation_[l] = excitation_stream(l, n);
		noise_[l] = noise_stream(l, n);
		out_[l] = output_stream(l, n);
		aux_[l] = output_stream(4 + l, n);
	}
}

template <Layout L, bool Dispersion, bool Low>
void StringPolyCase<L, Dispersion, Low>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	poly_.render_block(excitation_, noise_, out_, aux_);
}

template <bool Hardware>
void ReciprocalCase<Hardware>::setup(std::size_t /*n*/) {
	prepare_list();
	// Positive operands in [0.5, 1.5): the noise's magnitude, offset.
	for (std::size_t i = 0; i < physical_blocks.excitation.size(); ++i) {
		physical_blocks.excitation[i] = dsp::abs(physical_blocks.noise[i]) + 0.5f;
	}
	in_ = physical_blocks.excitation.data();
	out_ = physical_blocks.output.data();
}

template <bool Hardware>
void ReciprocalCase<Hardware>::block(std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	[[maybe_unused]] const auto flush = physical_flush.scope();
	using P = dsp::Pack<f32, 4>;
	for (std::size_t i = 0; i < n; ++i) {
		const P x = P::load(in_ + (4 * i));
		P r{};
		if constexpr (Hardware) {
			r = reciprocal(x);
		}
		else {
			// The portable seed: the exponent negated through the bits (0x7EF311C7 − bits), then three Newton steps.
			r = dsp::fp::from_bits(dsp::fp::U32Pack<4>{0x7EF311C7U} - dsp::fp::bits(x));
			for (int k = 0; k < 3; ++k) {
				r = r * (P{2.f} - (x * r));
			}
		}
		r.store(out_ + (4 * i));
	}
}

template class ModalMonoCase<16>;
template class ModalMonoCase<32>;
template class ModalMonoCase<64>;
template class StringMonoCase<Layout::CONTIGUOUS, false>;
template class StringMonoCase<Layout::CONTIGUOUS, true>;
template class StringMonoCase<Layout::INTERLEAVED, false>;
template class StringMonoCase<Layout::INTERLEAVED, true>;
template class StringPolyCase<Layout::CONTIGUOUS, false>;
template class StringPolyCase<Layout::CONTIGUOUS, true>;
template class StringPolyCase<Layout::INTERLEAVED, false>;
template class StringPolyCase<Layout::INTERLEAVED, true>;
template class StringPolyCase<Layout::CONTIGUOUS, false, true>;
template <bool Sdram, std::size_t N>
void FirLinesCase<Sdram, N>::setup(std::size_t /*n*/) {
	static_assert(N <= kFirVoices);
	prepare_list();
	for (std::size_t v = 0; v < N; ++v) {
		states_[v] = dsp::fp::FirString<true>::start((110.f * (1.f + (static_cast<f32>(v) / 16.f))) / kRate);
	}
}

template <bool Sdram, std::size_t N>
void FirLinesCase<Sdram, N>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	for (std::size_t v = 0; v < N; ++v) {
		auto& line = Sdram ? fir_lines_sdram[v] : fir_lines_sram[v];
		dsp::fp::FirString<true> string{std::span{line}, states_[v]};
		string.set_tone(0.998f, 0.2f);
		string.render(excitation_stream(v % 4, n).data(), output_stream(v % 8, n).data(), n);
	}
}

template class FirLinesCase<false, 1>;
template class FirLinesCase<false, 4>;
template class FirLinesCase<false, 16>;
template class FirLinesCase<true, 1>;
template class FirLinesCase<true, 4>;
template class FirLinesCase<true, 16>;
namespace {

/// The sympathetic case's host: Large from the FIR cases' SDRAM lines (16 lines, the kind takes 8), Fast from a static
/// on-chip scratch; nothing freed (the case lives for the image).
struct SympatheticHost {
	alignas(16) static inline std::array<f32, 4 * kMaxBlock> scratch{};
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t /*align*/, plugin::Placement where) {
		if (where == plugin::Placement::Large) {
			return bytes <= sizeof(fir_lines_sdram) ? fir_lines_sdram.data() : nullptr;
		}
		return bytes <= sizeof(scratch) ? scratch.data() : nullptr;
	}
	void free(void* /*p*/) {}
};
SympatheticHost sympathetic_host;
effects::kinds::SympatheticFx<SympatheticHost> sympathetic_fx;
alignas(16) std::array<f32, kMaxBlock> sympathetic_left{};
alignas(16) std::array<f32, kMaxBlock> sympathetic_right{};

} // namespace

template <bool Glide>
void SympatheticCase<Glide>::setup(std::size_t n) {
	prepare_list();
	sympathetic_fx.deactivate();
	assert(n <= kMaxBlock);
	[[maybe_unused]] const bool active =
	    sympathetic_fx.activate({.sample_rate = kRate, .max_block = static_cast<uint32_t>(n)}, sympathetic_host);
	assert(active); // the host's arrays hold a kMaxBlock block and all 16 FIR lines
	blocks_ = 0;
}

template <bool Glide>
void SympatheticCase<Glide>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = physical_flush.scope();
	const dsp::fp::Signal in = excitation_stream(0, n);
	std::copy_n(in.data(), n, sympathetic_left.data());
	std::copy_n(in.data(), n, sympathetic_right.data());
	using Fx = effects::kinds::SympatheticFx<SympatheticHost>;
	std::array<plugin::Event, 1> events{};
	std::size_t count = 0;
	if constexpr (Glide) {
		// The root walks 45 → 52 and back a semitone each block
		const auto step = static_cast<f32>(blocks_ % 14);
		events[0] = {.offset = 0,
		             .body = plugin::ParamValue{.id = Fx::kPitch, .value = 45.f + std::min(step, 14.f - step)}};
		count = 1;
	}
	++blocks_;
	plugin::EffectBlock block{.frames = static_cast<uint32_t>(n),
	                          .events = std::span{events.data(), count},
	                          .transport = {},
	                          .left = std::span{sympathetic_left.data(), n},
	                          .right = std::span{sympathetic_right.data(), n}};
	std::ignore = sympathetic_fx.process(block);
}

template class SympatheticCase<false>;
template class SympatheticCase<true>;
template class ReciprocalCase<true>;
template class ReciprocalCase<false>;

} // namespace deluge::bench
