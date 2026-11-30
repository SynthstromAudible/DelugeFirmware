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
/// @brief The float_warp list's cases: one warped oscillator over N voices, and the half-band decimator alone.
/// @details The blocks are SRAM statics sized for kMaxBlock output samples at 2x; the modulator and master blocks are
/// filled at setup and read every block.

#include "bench/cases.h"

#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace deluge::bench {

namespace {

constexpr std::size_t kRenderMax = 2 * kMaxBlock;

/// @brief One voice type's blocks at the render rate.
template <class V>
struct WarpBlocks {
	using P = dsp::fp::U32Of<V>;
	alignas(16) std::array<V, kRenderMax> render{}; ///< The oscillator's render-rate output.
	alignas(16) std::array<V, kRenderMax> signal{}; ///< The modulator.
	alignas(16) std::array<P, kRenderMax> phase{};  ///< The oscillator's phase scratch.
	alignas(16) std::array<P, kRenderMax> master{}; ///< A hard sync's master phase.
	alignas(16) std::array<V, kMaxBlock> out{};     ///< The output-rate block.
	dsp::fp::warp::Osc<V> osc;                      ///< The oscillator timed: each case sets it up afresh.
	dsp::fp::HalfbandDecimator<V> decimator;        ///< The decimator timed: each case resets it.
};

WarpBlocks<dsp::f32> warp_blocks_mono{};
WarpBlocks<dsp::Pack<dsp::f32, 4>> warp_blocks_poly4{};

/// @return The blocks for voice type @p V.
template <class V>
WarpBlocks<V>& warp_blocks() {
	if constexpr (std::same_as<V, dsp::f32>) {
		return warp_blocks_mono;
	}
	else {
		return warp_blocks_poly4;
	}
}

/// @return f0/fs of lane @p lane at 44.1 kHz: 110 Hz · 1.5^lane.
[[nodiscard]] dsp::f32 lane_frequency(std::size_t lane) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	dsp::f32 f = 110.f / 44100.f;
	for (std::size_t i = 0; i < lane; ++i) {
		f = f * 1.5f;
	}
	return f;
}

/// @return A triangle in [−1, 1] at @p cycles_per_sample, sample @p i: the modulator, libm-free.
[[nodiscard]] dsp::f32 triangle_at(dsp::f32 cycles_per_sample, std::size_t i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const dsp::f32 t = cycles_per_sample * static_cast<dsp::f32>(i);
	const dsp::f32 f = t - static_cast<dsp::f32>(static_cast<int32_t>(t));
	const dsp::f32 d = f - 0.5f;
	return (4.f * (d < 0.f ? -d : d)) - 1.f;
}

} // namespace

template <std::size_t N>
void FloatWarpCase<N>::setup(std::size_t n) {
	flush_.enable();
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	auto& b = warp_blocks<V>();
	const std::size_t factor = std::to_underlying(settings_.rate);
	b.osc = dsp::fp::warp::Osc<V>{};
	b.osc.set_shape(dsp::fp::warp::Shape::SAW);
	b.osc.set_rate(settings_.rate);
	b.osc.set_slot(0, settings_.modes[0], settings_.feedback);
	b.osc.set_slot(1, settings_.modes[1]);
	for (std::size_t lane = 0; lane < N; ++lane) {
		b.osc.configure(lane, {.frequency = lane_frequency(lane)},
		                {{{.depth = settings_.depth, .ratio = 2.f}, {.depth = settings_.depth, .ratio = 2.f}}});
	}
	b.osc.reset();
	b.decimator.reset();
	const dsp::f32 render_f0 = lane_frequency(0) / static_cast<dsp::f32>(factor);
	const uint32_t master_inc = dsp::fp::increment_of(render_f0);
	for (std::size_t i = 0; i < n * factor; ++i) {
		b.signal[i] = V{triangle_at(2.f * render_f0, i)};
		b.master[i] = dsp::fp::U32Of<V>{static_cast<uint32_t>(i + 1) * master_inc};
	}
}

template <std::size_t N>
void FloatWarpCase<N>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	auto& b = warp_blocks<V>();
	const std::size_t render_n = n * std::to_underlying(settings_.rate);
	dsp::fp::warp::Inputs<V> in;
	const std::span<const V> signal{b.signal.data(), render_n};
	in.signal = {signal, signal};
	if (settings_.modes[0] == dsp::fp::warp::Mode::SYNC_HARD) {
		in.master = {std::span<const dsp::fp::U32Of<V>>{b.master.data(), render_n}, {}};
	}
	const std::span<V> render{b.render.data(), render_n};
	b.osc.render(render, std::span{b.phase.data(), render_n}, in);
	if (settings_.rate == dsp::fp::warp::Rate::X2) {
		b.decimator.decimate(render, std::span{b.out.data(), n});
	}
}

template <class V, class D>
void FloatHalfbandCase<V, D>::setup(std::size_t n) {
	flush_.enable();
	auto& b = warp_blocks<V>();
	decimator_.reset();
	for (std::size_t i = 0; i < 2 * n; ++i) {
		b.render[i] = V{triangle_at(0.013f, i)};
	}
}

template <class V, class D>
void FloatHalfbandCase<V, D>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	auto& b = warp_blocks<V>();
	decimator_.decimate(std::span<const V>{b.render.data(), 2 * n}, std::span{b.out.data(), n});
}

template class FloatWarpCase<1>;
template class FloatWarpCase<4>;
template class FloatHalfbandCase<dsp::f32, dsp::fp::HalfbandDecimator<dsp::f32>>;
template class FloatHalfbandCase<dsp::Pack<dsp::f32, 4>, dsp::fp::HalfbandDecimator<dsp::Pack<dsp::f32, 4>>>;
template class FloatHalfbandCase<dsp::f32, Halfband35Decimator<dsp::f32>>;
template class FloatHalfbandCase<dsp::Pack<dsp::f32, 4>, Halfband35Decimator<dsp::Pack<dsp::f32, 4>>>;
template class FloatHalfbandCase<dsp::f32, dsp::fp::AllpassHalfbandDecimator<dsp::f32, 4>>;
template class FloatHalfbandCase<dsp::Pack<dsp::f32, 4>, dsp::fp::AllpassHalfbandDecimator<dsp::Pack<dsp::f32, 4>, 4>>;
template class FloatHalfbandCase<dsp::f32, dsp::fp::AllpassHalfbandDecimator<dsp::f32, 5>>;
template class FloatHalfbandCase<dsp::Pack<dsp::f32, 4>, dsp::fp::AllpassHalfbandDecimator<dsp::Pack<dsp::f32, 4>, 5>>;
template class FloatHalfbandCase<dsp::f32, dsp::fp::AllpassHalfbandDecimator<dsp::f32, 6>>;
template class FloatHalfbandCase<dsp::Pack<dsp::f32, 4>, dsp::fp::AllpassHalfbandDecimator<dsp::Pack<dsp::f32, 4>, 6>>;

} // namespace deluge::bench
