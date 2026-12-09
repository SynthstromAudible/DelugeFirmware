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

#include "bench/layered_drum_cases.h"

#include "bench/cases.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "dsp/fixed/noise/noise.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/physical/layered_drum_voicing.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace deluge::bench {

namespace {

using dsp::f32;
using Layout = dsp::fp::delay::Layout;
namespace vv = dsp::fp::voicing;
using P4 = dsp::Pack<f32, 4>;

constexpr f32 kRate = 44100.f;
constexpr uint32_t kSeed = 0x5EED'D7A0;

/// The lines' lengths: the string's loop up to 2400 samples at 48 kHz, its comb up to 192, the tube's sections up to
/// 1200 and 600.
constexpr uint32_t kLoopLength = 4096;
constexpr uint32_t kCombLength = 256;
constexpr uint32_t kTubeA = 2048;
constexpr uint32_t kTubeB = 1024;

/// The largest set of lines a case uses: the tube's four, four contiguous lanes each.
constexpr std::size_t kLineFloats = (2 * dsp::fp::delay::storage_size<Layout::CONTIGUOUS, P4>(kTubeA))
                                    + (2 * dsp::fp::delay::storage_size<Layout::CONTIGUOUS, P4>(kTubeB));
static_assert(kLineFloats >= dsp::fp::delay::storage_size<Layout::CONTIGUOUS, P4>(kLoopLength));

/// The resonators' lines, in SDRAM as an engine's arena would hold them; the cases take them in turn.
PLACE_SDRAM_BSS std::array<f32, kLineFloats> layered_drum_lines;

/// The input and output streams: kMaxBlock samples per lane.
/// @details Every stream is 512 bytes, so no two sit a multiple of 1 KB apart (the shared blocks' rule, in cases.cpp).
struct LayeredDrumBlocks {
	alignas(16) std::array<f32, kMaxBlock * 4> noise;     ///< Noise at full scale.
	alignas(16) std::array<f32, kMaxBlock * 4> quiet;     ///< The noise at −20 dB: the resonators' send.
	alignas(16) std::array<f32, kMaxBlock * 4> magnitude; ///< |noise|: the noise filters' cutoff.
	alignas(16) std::array<f32, kMaxBlock * 4> work_a;    ///< An intermediate stream.
	alignas(16) std::array<f32, kMaxBlock * 4> work_b;    ///< A second intermediate stream.
	alignas(16) std::array<f32, kMaxBlock * 4> output;    ///< Four output streams.
};

LayeredDrumBlocks layered_drum_blocks{};

/// Flush-to-zero for the list, set at the first case's setup on the device.
FloatBenchFlush layered_drum_flush;

void fill_inputs() {
	dsp::fixed::SeededNoise noise{kSeed};
	for (std::size_t i = 0; i < layered_drum_blocks.noise.size(); ++i) {
		const f32 x = static_cast<f32>(noise.render()) * (1.f / 2147483648.f);
		layered_drum_blocks.noise[i] = x;
		layered_drum_blocks.quiet[i] = 0.1f * x;
		layered_drum_blocks.magnitude[i] = dsp::abs(x);
	}
}

template <std::size_t Size>
[[nodiscard]] dsp::fp::Signal stream(const std::array<f32, Size>& from, std::size_t lane, std::size_t n) {
	return {from.data() + (lane * kMaxBlock), n};
}
template <std::size_t Size>
[[nodiscard]] dsp::fp::Buffer buffer(std::array<f32, Size>& from, std::size_t lane, std::size_t n) {
	return {from.data() + (lane * kMaxBlock), n};
}

/// Common setup: flush-to-zero, the saw bands, the inputs, the lines zeroed.
void prepare_list() {
	layered_drum_flush.enable();
	dsp::fp::build_saw_bands();
	fill_inputs();
	std::ranges::fill(layered_drum_lines, 0.f);
}

/// TUNE 0.6 + l/10, so each lane rings at its own period.
[[nodiscard]] f32 tune(std::size_t lane) {
	return 0.6f + (0.1f * static_cast<f32>(lane));
}

/// 110·(1 + l/4) Hz as f/fs.
[[nodiscard]] f32 pitch(std::size_t lane) {
	return 110.f * (1.f + (0.25f * static_cast<f32>(lane))) / kRate;
}

} // namespace

namespace layered_drum_settings {

dsp::fp::FeedbackComb<>::Settings Comb::settings(std::size_t lane) {
	auto s = vv::layered_drum_string_voicing(0.8f, 0.5f, tune(lane), kRate).comb;
	s.line_length = static_cast<f32>(kCombLength);
	return s;
}
template <class V>
dsp::fp::FeedbackComb<>::Memory Comb::memory(f32* storage) {
	return {.line = {.data = storage, .length = kCombLength}};
}

dsp::fp::SaturatingLoop<>::Settings Loop::settings(std::size_t lane) {
	auto s = vv::layered_drum_string_voicing(0.8f, 0.5f, tune(lane), kRate).string;
	s.line_length = static_cast<f32>(kLoopLength);
	return s;
}
template <class V>
dsp::fp::SaturatingLoop<>::Memory Loop::memory(f32* storage) {
	return {.line = {.data = storage, .length = kLoopLength}};
}

dsp::fp::Bore<>::Settings Tube::settings(std::size_t lane) {
	auto s = vv::layered_drum_tube_voicing(0.8f, 0.5f, tune(lane), kRate).tube;
	s.line_length = static_cast<f32>(kTubeA);
	return s;
}
template <class V>
dsp::fp::Bore<>::Memory Tube::memory(f32* storage) {
	const std::size_t a = dsp::fp::delay::storage_size<Layout::CONTIGUOUS, V>(kTubeA);
	const std::size_t b = dsp::fp::delay::storage_size<Layout::CONTIGUOUS, V>(kTubeB);
	return {.a_fwd = {.data = storage, .length = kTubeA},
	        .a_back = {.data = storage + a, .length = kTubeA},
	        .b_fwd = {.data = storage + (2 * a), .length = kTubeB},
	        .b_back = {.data = storage + (2 * a) + b, .length = kTubeB}};
}

} // namespace layered_drum_settings

template <class P, std::size_t N>
void LayeredDrumResonatorCase<P, N>::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		in_[l] = stream(layered_drum_blocks.quiet, l, n);
		out_[l] = buffer(layered_drum_blocks.output, l, n);
	}
	if constexpr (N == 1) {
		mono_.configure(P::settings(0));
		mono_.reset();
		mono_.set_memory(P::template memory<f32>(layered_drum_lines.data()));
	}
	else {
		for (std::size_t l = 0; l < 4; ++l) {
			poly_.configure(l, P::settings(l));
			poly_.reset(l);
		}
		poly_.set_memory(P::template memory<P4>(layered_drum_lines.data()));
	}
}

template <class P, std::size_t N>
void LayeredDrumResonatorCase<P, N>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = layered_drum_flush.scope();
	if constexpr (N == 1) {
		mono_.render_block(in_[0], out_[0]);
	}
	else {
		poly_.render_block(in_, out_);
	}
}

template <dsp::fp::TzfmOscillator::Mode M, std::size_t N>
void TzfmCase<M, N>::setup(std::size_t n) {
	prepare_list();
	const auto settings = [](std::size_t l) {
		return dsp::fp::TzfmOscillator::Settings{
		    .frequency = pitch(l), .depth = vv::layered_drum_depth(0.4f, kRate), .mode = M};
	};
	for (std::size_t l = 0; l < 4; ++l) {
		in_[l] = stream(layered_drum_blocks.noise, l, n);
		out_[l] = buffer(layered_drum_blocks.output, l, n);
		poly_.configure(l, settings(l));
		poly_.reset(l);
	}
	mono_.configure(settings(0));
	mono_.reset();
}

template <dsp::fp::TzfmOscillator::Mode M, std::size_t N>
void TzfmCase<M, N>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = layered_drum_flush.scope();
	if constexpr (N == 1) {
		mono_.render_block(in_[0], out_[0]);
	}
	else {
		poly_.render_block(in_, out_);
	}
}

void RandomSlopeCase::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		poly_.configure(l, {.rate = vv::layered_drum_random_rate(0.5f + (0.1f * static_cast<f32>(l)), kRate)});
		poly_.reset(l);
		in_[l] = stream(layered_drum_blocks.noise, l, n);
		out_[l] = buffer(layered_drum_blocks.output, l, n);
	}
}

void RandomSlopeCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = layered_drum_flush.scope();
	poly_.render_block(in_, out_);
}

template <std::size_t N>
void ChamberlinCase<N>::setup(std::size_t n) {
	prepare_list();
	constexpr std::array<int, 4> kSources{2, 3, 4, 3};
	for (std::size_t l = 0; l < 4; ++l) {
		auto s = vv::layered_drum_noise_filter(kSources[l], kRate);
		s.mode = dsp::fp::ChamberlinSvf::Mode::LOW; // one mode for the pack; the gains differ by lane
		poly_.configure(l, s);
		poly_.reset(l);
		in_[l] = stream(layered_drum_blocks.noise, l, n);
		cutoff_[l] = stream(layered_drum_blocks.magnitude, l, n);
		out_[l] = buffer(layered_drum_blocks.output, l, n);
	}
	mono_.configure(vv::layered_drum_noise_filter(3, kRate));
	mono_.reset();
}

template <std::size_t N>
void ChamberlinCase<N>::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = layered_drum_flush.scope();
	if constexpr (N == 1) {
		mono_.render_block(in_[0], cutoff_[0], out_[0]);
	}
	else {
		poly_.render_block(in_, cutoff_, out_);
	}
}

void PartStageCase::setup(std::size_t n) {
	prepare_list();
	for (std::size_t l = 0; l < 4; ++l) {
		const f32 knob = 0.3f + (0.1f * static_cast<f32>(l));
		fold_.configure(l,
		                {.gain = 0.f, .mode = dsp::fp::Folder::Mode::PARABOLIC, .amount = vv::layered_drum_fold(knob)});
		crush_.configure(l, {.levels = vv::layered_drum_bit_levels(knob)});
		drive_.configure(l, {.drive = vv::layered_drum_drive(knob)});
		fold_.reset(l);
		crush_.reset(l);
		drive_.reset(l);
		in_[l] = stream(layered_drum_blocks.noise, l, n);
		a_[l] = buffer(layered_drum_blocks.work_a, l, n);
		a_in_[l] = stream(layered_drum_blocks.work_a, l, n);
		b_[l] = buffer(layered_drum_blocks.work_b, l, n);
		b_in_[l] = stream(layered_drum_blocks.work_b, l, n);
		out_[l] = buffer(layered_drum_blocks.output, l, n);
	}
}

void PartStageCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = layered_drum_flush.scope();
	fold_.render_block(in_, a_);
	crush_.render_block(a_in_, b_);
	drive_.render_block(b_in_, out_);
}

void EnvelopeOffsetCase::setup(std::size_t n) {
	prepare_list();
	n_ = n;
	for (std::size_t l = 0; l < 4; ++l) {
		// A short AD per lane, so every block crosses stages.
		poly_.configure(l,
		                vv::layered_drum_amp_eg(vv::LayeredDrumEg::AD, 0.05f * static_cast<f32>(l), 0.1f, 0.5f, kRate));
		poly_.reset(l);
		out_[l] = buffer(layered_drum_blocks.output, l, n);
	}
}

void EnvelopeOffsetCase::block(std::size_t /*n*/) {
	[[maybe_unused]] const auto flush = layered_drum_flush.scope();
	for (std::size_t l = 0; l < 4; ++l) {
		poly_.on<&dsp::fp::Envelope::gate_on_at>(l, static_cast<uint32_t>((n_ * (l + 1)) / 5));
	}
	poly_.render_block(out_);
}

template class LayeredDrumResonatorCase<layered_drum_settings::Comb, 1>;
template class LayeredDrumResonatorCase<layered_drum_settings::Comb, 4>;
template class LayeredDrumResonatorCase<layered_drum_settings::Loop, 1>;
template class LayeredDrumResonatorCase<layered_drum_settings::Loop, 4>;
template class LayeredDrumResonatorCase<layered_drum_settings::Tube, 1>;
template class LayeredDrumResonatorCase<layered_drum_settings::Tube, 4>;
template class TzfmCase<dsp::fp::TzfmOscillator::Mode::SINE, 1>;
template class TzfmCase<dsp::fp::TzfmOscillator::Mode::SINE, 4>;
template class TzfmCase<dsp::fp::TzfmOscillator::Mode::SAW, 1>;
template class TzfmCase<dsp::fp::TzfmOscillator::Mode::SAW, 4>;
template class ChamberlinCase<1>;
template class ChamberlinCase<4>;

} // namespace deluge::bench
