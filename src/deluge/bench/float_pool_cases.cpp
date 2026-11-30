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
/// @brief The float_pool list's cases: the BLEP voice through fp::VoicePool, held at one shape or churning between
/// two. One pool, a static, serves every case.

#include "bench/cases.h"

#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>

namespace deluge::bench {

namespace {

/// @brief Samples rendered at setup to bring the held parts into sustain: the program's stages end well within.
constexpr std::size_t kSustainSamples = 8192;

/// @brief The pool every case sets up afresh.
std::optional<FloatPool> float_pool_storage;

/// @brief A part's block values: FloatBlepVoiceSettings' lane (note − 60).
void pool_controls(const FloatPool::Part& part, FloatPool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const dsp::f32 t = part.on.note - 60.f;
	synth::fp::write_blocks(
	    {.frequency = 0.0041f + (0.0137f * t), .cutoff = 0.03f + (0.05f * t), .q = 0.8f + t, .gain = 0.3f + (0.2f * t)},
	    blocks);
}

/// @brief The pool, made afresh for blocks of @p n with @p parts parts noted on and rendered into sustain.
FloatPool& fresh_pool(std::size_t n, std::size_t parts) {
	FloatPool& pool = float_pool_storage.emplace();
	pool.set_shared(synth::fp::shared_for(
	    {.envelope = {.program = float_voice_program(0)}, .fade_samples = static_cast<dsp::f32>(n)}));
	for (std::size_t p = 0; p < parts; ++p) {
		std::ignore = pool.note_on({.note = 60.f + static_cast<dsp::f32>(p)}, static_cast<uint32_t>(p + 1));
	}
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, pool_controls);
	}
	return pool;
}

} // namespace

template <std::size_t kParts>
void FloatPoolCase<kParts>::setup(std::size_t n) {
	flush_.enable();
	std::ignore = fresh_pool(n, kParts);
}

template <std::size_t kParts>
void FloatPoolCase<kParts>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	float_pool_storage->render(n, pool_controls);
}

template class FloatPoolCase<1>;
template class FloatPoolCase<2>;
template class FloatPoolCase<3>;
template class FloatPoolCase<4>;
template class FloatPoolCase<5>;
template class FloatPoolCase<8>;

void FloatPoolChurnCase::setup(std::size_t n) {
	flush_.enable();
	std::ignore = fresh_pool(n, 2);
	block_ = 0;
	order_ = 2;
	third_ = 0;
}

void FloatPoolChurnCase::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	FloatPool& pool = *float_pool_storage;
	switch (block_ % 3) {
	case 0:
		third_ = pool.note_on({.note = 62.f}, ++order_);
		break;
	case 1:
		pool.release(third_);
		pool.cull(1); // the released part goes first
		break;
	default:
		break;
	}
	++block_;
	pool.render(n, pool_controls);
}

namespace {

/// @brief The warp pool every warp case sets up afresh.
std::optional<FloatWarpPool> float_warp_pool_storage;

/// @brief The warp cases' sounds (WarpPoolSound): osc 2 a triangle in each.
[[nodiscard]] synth::fp::WarpSound warp_sound(WarpPoolSound sound, bool dire) {
	using dsp::fp::warp::Mode;
	using synth::fp::WarpSlotSound;
	synth::fp::WarpSound s;
	switch (sound) {
	case WarpPoolSound::PLAIN:
		s.osc[0] = {.shape = dsp::fp::warp::Shape::SAW,
		            .slots = {WarpSlotSound{.mode = Mode::FM_PHASE}, WarpSlotSound{.mode = Mode::FOLD}}};
		break;
	case WarpPoolSound::SUPER:
		s.osc[0] = {.shape = dsp::fp::warp::Shape::SAW, .slots = {WarpSlotSound{.mode = Mode::SUPER}, WarpSlotSound{}}};
		break;
	case WarpPoolSound::SUPER_PM:
		s.osc[0] = {.shape = dsp::fp::warp::Shape::SAW,
		            .slots = {WarpSlotSound{.mode = Mode::SUPER}, WarpSlotSound{.mode = Mode::FM_PHASE}}};
		break;
	}
	s.osc[1] = {.shape = dsp::fp::warp::Shape::TRIANGLE};
	s.dire = dire;
	return s;
}

/// @brief The warp source's Shared for the case being set up, which the controls read.
synth::fp::WarpStage::Shared warp_shared{};

void warp_pool_controls(const FloatWarpPool::Part& part, FloatWarpPool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const dsp::f32 t = part.on.note - 60.f;
	const dsp::f32 f = 0.0041f + (0.0137f * t);
	synth::fp::WarpPartControls c;
	c.osc = {dsp::fp::warp::OscSettings{.frequency = f}, dsp::fp::warp::OscSettings{.frequency = f * 0.5f}};
	c.slots[0] = {dsp::fp::warp::SlotSettings{.depth = 0.6f}, dsp::fp::warp::SlotSettings{.depth = 0.3f}};
	c.level1 = 0.6f;
	c.level2 = 0.4f;
	std::get<0>(blocks) = synth::fp::WarpStage::block(warp_shared, c);
	std::get<1>(blocks) = synth::fp::SvfStage::block({.cutoff = 0.03f + (0.05f * t), .q = 0.8f + t});
	std::get<2>(blocks).gain = 0.3f + (0.2f * t);
}

} // namespace

template <std::size_t kParts, bool kDire, WarpPoolSound kSound>
void FloatWarpPoolCase<kParts, kDire, kSound>::setup(std::size_t n) {
	flush_.enable();
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	warp_shared = synth::fp::warp_shared_for(warp_sound(kSound, kDire));
	FloatWarpPool& pool = float_warp_pool_storage.emplace();
	pool.set_shared(
	    {warp_shared, synth::fp::SvfStage::Shared{},
	     synth::fp::AmpStage::Shared{.program = dsp::fp::Envelope::coefficients({.program = float_voice_program(0)}),
	                                 .fade_samples = static_cast<dsp::f32>(n)}});
	for (std::size_t p = 0; p < kParts; ++p) {
		std::ignore = pool.note_on({.note = 60.f + static_cast<dsp::f32>(p)}, static_cast<uint32_t>(p + 1));
	}
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, warp_pool_controls);
	}
}

template <std::size_t kParts, bool kDire, WarpPoolSound kSound>
void FloatWarpPoolCase<kParts, kDire, kSound>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	float_warp_pool_storage->render(n, warp_pool_controls);
}

template class FloatWarpPoolCase<1>;
template class FloatWarpPoolCase<2>;
template class FloatWarpPoolCase<4>;
template class FloatWarpPoolCase<4, true>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::SUPER>;
template class FloatWarpPoolCase<2, false, WarpPoolSound::SUPER>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::SUPER>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::SUPER_PM>;
template class FloatWarpPoolCase<2, false, WarpPoolSound::SUPER_PM>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::SUPER_PM>;

} // namespace deluge::bench
