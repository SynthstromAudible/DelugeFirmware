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

#include "bench/macro_cases.h"

#include "bench/cases.h"
#include "dsp/fixed/noise/noise.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/shaping/macro_curves.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace deluge::bench {

namespace {

using dsp::f32;
using Mode = dsp::fp::EventOscillator::Mode;

constexpr f32 kRate = 44100.f;
constexpr uint32_t kSeed = 0x5EED'3AC0;

/// The input and output streams: kMaxBlock samples per lane.
/// @details Every stream is 512 bytes, so no two sit a multiple of 1 KB apart (the shared blocks' rule, in cases.cpp).
struct MacroBlocks {
	alignas(16) std::array<f32, kMaxBlock * 4> noise;     ///< Noise at full scale.
	alignas(16) std::array<f32, kMaxBlock * 4> other;     ///< A second noise stream (the terrain's y).
	alignas(16) std::array<f32, kMaxBlock * 4> magnitude; ///< |noise|: the vactrol's level.
	alignas(16) std::array<f32, kMaxBlock * 4> work;      ///< An intermediate stream (shaped audio, vactrol state).
	alignas(16) std::array<f32, kMaxBlock * 8> output;    ///< Left/out then right/aux, four streams each.
	alignas(16) std::array<f32, kMaxBlock * 4> positive;  ///< |noise| + 0.5: the rsqrt's operands.
};

MacroBlocks macro_blocks{};

/// Flush-to-zero for the list, set at the first case's setup on the device.
FloatBenchFlush macro_flush;

void fill_inputs() {
	dsp::fixed::SeededNoise noise{kSeed};
	for (std::size_t i = 0; i < macro_blocks.noise.size(); ++i) {
		const f32 x = static_cast<f32>(noise.render()) * (1.f / 2147483648.f);
		const f32 y = static_cast<f32>(noise.render()) * (1.f / 2147483648.f);
		macro_blocks.noise[i] = x;
		macro_blocks.other[i] = y;
		macro_blocks.magnitude[i] = dsp::abs(x);
		macro_blocks.positive[i] = dsp::abs(x) + 0.5f;
	}
}

template <std::size_t Size>
[[nodiscard]] dsp::fp::Signal stream(const std::array<f32, Size>& from, std::size_t lane, std::size_t n) {
	return {from.data() + (lane * kMaxBlock), n};
}
[[nodiscard]] dsp::fp::Buffer work_stream(std::size_t lane, std::size_t n) {
	return {macro_blocks.work.data() + (lane * kMaxBlock), n};
}
[[nodiscard]] dsp::fp::Buffer output_stream(std::size_t stream, std::size_t n) {
	return {macro_blocks.output.data() + (stream * kMaxBlock), n};
}

/// Common setup: flush-to-zero, the curves, the inputs.
void prepare_list() {
	macro_flush.enable();
	dsp::fp::build_macro_curves();
	fill_inputs();
}

/// 110·(1 + l/4) Hz as f/fs.
[[nodiscard]] f32 pitch(std::size_t lane) {
	return 110.f * (1.f + (0.25f * static_cast<f32>(lane))) / kRate;
}

} // namespace

namespace macro_settings {

template <Mode M>
dsp::fp::EventOscillator::Settings Event<M>::settings(std::size_t lane) {
	return {.frequency = pitch(lane),
	        .master_frequency = 0.5f * pitch(lane),
	        .pw = 0.3f,
	        .waveshape = 0.6f,
	        .phase_mod = 1.f,
	        .mode = M};
}

dsp::fp::FmPair::Settings Fm::settings(std::size_t lane) {
	return {
	    .carrier_frequency = pitch(lane), .modulator_frequency = 2.5f * pitch(lane), .amount = 2.f, .feedback = 0.3f};
}

dsp::fp::QuadratureSine::Settings Quadrature::settings(std::size_t lane) {
	return {.frequency = pitch(lane)};
}

dsp::fp::HarmonicBank<24>::Settings Harmonic::settings(std::size_t lane) {
	dsp::fp::HarmonicBank<24>::Settings s{.frequency = pitch(lane), .first_harmonic = 1};
	for (std::size_t h = 0; h < 24; ++h) {
		s.amplitudes[h] = 1.f / static_cast<f32>(h + 1);
	}
	return s;
}

dsp::fp::Grainlet::Settings GrainletOsc::settings(std::size_t lane) {
	return {.carrier_frequency = pitch(lane),
	        .formant_frequency = 800.f / kRate,
	        .carrier_shape = 0.4f,
	        .carrier_bleed = 0.2f};
}

dsp::fp::ZOscillator::Settings ZOsc::settings(std::size_t lane) {
	return {.carrier_frequency = pitch(lane), .formant_frequency = 1200.f / kRate, .carrier_shape = 0.6f, .mode = 0.4f};
}

} // namespace macro_settings

template <class P>
void MacroMonoCase<P>::setup(std::size_t n) {
	prepare_list();
	mono_.configure(P::settings(0));
	mono_.reset();
	left_ = output_stream(0, n);
	right_ = output_stream(4, n);
}

template <class P>
void MacroMonoCase<P>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = macro_flush.scope();
	if constexpr (dsp::stereo_output_kernel<typename P::K>) {
		mono_.render_block(left_, right_);
	}
	else {
		mono_.render_block(left_);
	}
}

template <class P>
void MacroPolyCase<P>::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		poly_.configure(l, P::settings(l));
		poly_.reset(l);
		left_[l] = output_stream(l, n);
		right_[l] = output_stream(4 + l, n);
	}
}

template <class P>
void MacroPolyCase<P>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = macro_flush.scope();
	if constexpr (dsp::stereo_output_kernel<typename P::K>) {
		poly_.render_block(left_, right_);
	}
	else {
		poly_.render_block(left_);
	}
}

void HarmonicStrideCase::setup(std::size_t n) {
	prepare_list();
	std::array<dsp::fp::HarmonicBankStride4<6>::Settings, 4> lanes{};
	dsp::fp::deinterleave_harmonics<6>(macro_settings::Harmonic::settings(0), lanes);
	for (std::size_t l = 0; l < 4; ++l) {
		bank_.configure(l, lanes[l]);
		bank_.reset(l);
	}
	out_ = output_stream(0, n);
}

void HarmonicStrideCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = macro_flush.scope();
	bank_.render_block(out_);
}

void ShaperFolderCase::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		shaper_.configure(l, {.shape = 0.2f + (0.2f * static_cast<f32>(l))});
		folder_.configure(l, {.gain = 0.3f, .mode = dsp::fp::Folder::Mode::FOLD});
		in_[l] = stream(macro_blocks.noise, l, n);
		shaped_[l] = work_stream(l, n);
		shaped_in_[l] = work_stream(l, n);
		out_[l] = output_stream(l, n);
	}
}

void ShaperFolderCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = macro_flush.scope();
	shaper_.render_block(in_, shaped_);
	folder_.render_block(shaped_in_, out_);
}

void TerrainCase::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		terrain_.configure(l, {.terrain = 2.5f});
		x_[l] = stream(macro_blocks.noise, l, n);
		y_[l] = stream(macro_blocks.other, l, n);
		out_[l] = output_stream(l, n);
	}
}

void TerrainCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = macro_flush.scope();
	terrain_.render_block(x_, y_, out_);
}

template <std::size_t N, LpgPart P>
void LpgVactrolCase<N, P>::setup(std::size_t n) {
	prepare_list();
	const dsp::fp::Vactrol::Settings vactrol{
	    .attack = 0.01f, .short_decay = 0.003f, .decay_tail = -0.002f, .mode = dsp::fp::Vactrol::Mode::LEVEL};
	for (std::size_t l = 0; l < 4; ++l) {
		vactrol_poly_.configure(l, vactrol);
		lpg_poly_.configure(l, {.colour = 0.5f});
		level_[l] = stream(macro_blocks.magnitude, l, n);
		audio_[l] = stream(macro_blocks.noise, l, n);
		s_[l] = work_stream(l, n);
		s_in_[l] = work_stream(l, n);
		out_[l] = output_stream(l, n);
	}
	vactrol_.configure(vactrol);
	lpg_.configure({.colour = 0.5f});
	if constexpr (P == LpgPart::GATE) {
		// The gate alone reads a real vactrol output, rendered here once: the vactrol's states are left where it ends.
		[[maybe_unused]] const auto flush = macro_flush.scope();
		if constexpr (N == 1) {
			vactrol_.render_block(level_[0], s_[0]);
		}
		else {
			vactrol_poly_.render_block(level_, s_);
		}
	}
}

template <std::size_t N, LpgPart P>
void LpgVactrolCase<N, P>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = macro_flush.scope();
	if constexpr (N == 1) {
		if constexpr (P != LpgPart::GATE) {
			vactrol_.render_block(level_[0], s_[0]);
		}
		if constexpr (P != LpgPart::VACTROL) {
			lpg_.render_block(audio_[0], s_in_[0], out_[0]);
		}
	}
	else {
		if constexpr (P != LpgPart::GATE) {
			vactrol_poly_.render_block(level_, s_);
		}
		if constexpr (P != LpgPart::VACTROL) {
			lpg_poly_.render_block(audio_, s_in_, out_);
		}
	}
}

void SvfLowHighCase::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		svf_.configure(l, {.cutoff = 300.f * (1.f + static_cast<f32>(l)) / kRate, .q = 8.f});
		in_[l] = stream(macro_blocks.noise, l, n);
		lp_[l] = output_stream(l, n);
		hp_[l] = output_stream(4 + l, n);
	}
}

void SvfLowHighCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = macro_flush.scope();
	svf_.render_block(in_, lp_, hp_);
}

template <bool Hardware>
void RsqrtCase<Hardware>::setup(std::size_t /*n*/) {
	prepare_list();
	in_ = macro_blocks.positive.data();
	out_ = macro_blocks.output.data();
}

template <bool Hardware>
void RsqrtCase<Hardware>::block(std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	[[maybe_unused]] const auto flush = macro_flush.scope();
	using P = dsp::Pack<f32, 4>;
	for (std::size_t i = 0; i < n; ++i) {
		const P x = P::load(in_ + (4 * i));
		P r{};
		if constexpr (Hardware) {
			r = rsqrt(x);
		}
		else {
			// The portable seed: 0x5F3759DF − bits/2, then three Newton steps r ← r·(1.5 − x/2·r²).
			r = dsp::fp::from_bits(dsp::fp::U32Pack<4>{0x5F3759DFU} - (dsp::fp::bits(x) >> 1));
			const P half = x * P{0.5f};
			for (int k = 0; k < 3; ++k) {
				r = r * (P{1.5f} - ((half * r) * r));
			}
		}
		r.store(out_ + (4 * i));
	}
}

template struct macro_settings::Event<Mode::SAW>;
template class MacroMonoCase<macro_settings::Event<Mode::SAW>>;
template class MacroPolyCase<macro_settings::Event<Mode::SAW>>;
template class MacroMonoCase<macro_settings::Event<Mode::SLOPE>>;
template class MacroPolyCase<macro_settings::Event<Mode::SLOPE>>;
template class MacroMonoCase<macro_settings::Event<Mode::SHAPE>>;
template class MacroPolyCase<macro_settings::Event<Mode::SHAPE>>;
template class MacroMonoCase<macro_settings::Event<Mode::SHAPE_SYNC>>;
template class MacroPolyCase<macro_settings::Event<Mode::SHAPE_SYNC>>;
template class MacroMonoCase<macro_settings::Event<Mode::PHASE_SYNC>>;
template class MacroPolyCase<macro_settings::Event<Mode::PHASE_SYNC>>;
template class MacroMonoCase<macro_settings::Event<Mode::SAW_NOTCH>>;
template class MacroPolyCase<macro_settings::Event<Mode::SAW_NOTCH>>;
template class MacroMonoCase<macro_settings::Fm>;
template class MacroPolyCase<macro_settings::Fm>;
template class MacroPolyCase<macro_settings::Quadrature>;
template class MacroMonoCase<macro_settings::Harmonic>;
template class MacroPolyCase<macro_settings::Harmonic>;
template class MacroPolyCase<macro_settings::GrainletOsc>;
template class MacroPolyCase<macro_settings::ZOsc>;
template class LpgVactrolCase<1>;
template class LpgVactrolCase<4>;
template class LpgVactrolCase<1, LpgPart::VACTROL>;
template class LpgVactrolCase<4, LpgPart::VACTROL>;
template class LpgVactrolCase<1, LpgPart::GATE>;
template class LpgVactrolCase<4, LpgPart::GATE>;
template class RsqrtCase<true>;
template class RsqrtCase<false>;

namespace sample_lanes_settings {

dsp::fp::ClipDrive::Settings Clip::settings() {
	return {.drive = 0.6f};
}
dsp::fp::Folder::Settings Parabolic::settings() {
	return {.mode = dsp::fp::Folder::Mode::PARABOLIC, .amount = 0.3f};
}
dsp::fp::Folder::Settings Fold::settings() {
	return {.gain = 0.3f, .mode = dsp::fp::Folder::Mode::FOLD};
}

} // namespace sample_lanes_settings

template <class P, KernelPlacement Where>
void SampleLanesKernelCase<P, Where>::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		in_[l] = stream(macro_blocks.noise, l, n);
		out_[l] = output_stream(l, n);
	}
	if constexpr (Where == KernelPlacement::Mono) {
		mono_.configure(P::settings());
		mono_.reset();
	}
	else if constexpr (Where == KernelPlacement::SampleLanes) {
		lanes_.configure(P::settings());
		lanes_.reset();
	}
	else {
		for (std::size_t l = 0; l < 4; ++l) {
			poly_.configure(l, P::settings());
			poly_.reset(l);
		}
	}
}

template <class P, KernelPlacement Where>
void SampleLanesKernelCase<P, Where>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = macro_flush.scope();
	if constexpr (Where == KernelPlacement::Mono) {
		mono_.render_block(in_[0], out_[0]);
	}
	else if constexpr (Where == KernelPlacement::SampleLanes) {
		lanes_.render_block(in_[0], out_[0]);
	}
	else {
		poly_.render_block(in_, out_);
	}
}

template class SampleLanesKernelCase<sample_lanes_settings::Clip, KernelPlacement::Mono>;
template class SampleLanesKernelCase<sample_lanes_settings::Clip, KernelPlacement::SampleLanes>;
template class SampleLanesKernelCase<sample_lanes_settings::Clip, KernelPlacement::Poly>;
template class SampleLanesKernelCase<sample_lanes_settings::Parabolic, KernelPlacement::Mono>;
template class SampleLanesKernelCase<sample_lanes_settings::Parabolic, KernelPlacement::SampleLanes>;
template class SampleLanesKernelCase<sample_lanes_settings::Parabolic, KernelPlacement::Poly>;
template class SampleLanesKernelCase<sample_lanes_settings::Fold, KernelPlacement::Mono>;
template class SampleLanesKernelCase<sample_lanes_settings::Fold, KernelPlacement::SampleLanes>;
template class SampleLanesKernelCase<sample_lanes_settings::Fold, KernelPlacement::Poly>;

} // namespace deluge::bench
