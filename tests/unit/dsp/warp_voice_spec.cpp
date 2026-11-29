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

// The warp stage against W0's oscillator and decimator: no slots is the plain 1x path; a warped oscillator is its
// warp::Osc at 2x, decimated; the other oscillator is read dry; slot order matters; feedback stays bounded at full
// depth; a block rendered in chunks equals it whole; under CPU pressure it renders at 1x with its warps; a parked
// lane is silent; noise is the part's own.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack_f32.h"
#include "dsp/float/filter/halfband.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/warp/warp_osc.h"
#include "synth/pool/warp_voice.h"

#include <array>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::synth::fp;
namespace dsp = deluge::dsp;
namespace warp = deluge::dsp::fp::warp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

static_assert(pool_stage<WarpStage>);

namespace {

using dsp::f32;
constexpr std::size_t kBlock = 128;

/// Two oscillators' controls: osc 1 at 0.013, osc 2 at 0.0071, slots at depth 0.6, level 1 and 0.5.
[[nodiscard]] WarpPartControls controls() {
	WarpPartControls c;
	c.osc = {warp::OscSettings{.frequency = 0.013f}, warp::OscSettings{.frequency = 0.0071f}};
	for (auto& osc_slots : c.slots) {
		for (auto& s : osc_slots) {
			s = {.depth = 0.6f, .ratio = 3.f};
		}
	}
	c.level1 = 1.f;
	c.level2 = 0.5f;
	return c;
}

/// @p blocks blocks of the stage alone over f32 (a Mono bank's lane), concatenated.
[[nodiscard]] std::vector<f32> stage(const WarpSound& sound, const WarpPartControls& c, std::size_t blocks,
                                     std::size_t n = kBlock) {
	const WarpStage::Shared shared = warp_shared_for(sound);
	const WarpStage::BlockT<f32> block = WarpStage::block(shared, c);
	WarpStage::StateT<f32> state = WarpStage::start(shared, NoteOn{});
	std::vector<f32> out(blocks * n);
	for (std::size_t b = 0; b < blocks; ++b) {
		WarpStage::render_block(shared, NoCoefficients<f32>{}, block, state, std::span<f32>{out}.subspan(b * n, n));
	}
	return out;
}

/// One W0 oscillator over f32 at @p rate with @p modes, configured from @p c's osc @p k.
[[nodiscard]] warp::Osc<f32> w0_osc(const WarpPartControls& c, std::size_t k, warp::Shape shape, warp::Rate rate,
                                    std::array<warp::Mode, 2> modes, bool feedback = false) {
	warp::Osc<f32> osc;
	osc.set_shape(shape);
	osc.set_rate(rate);
	osc.set_slot(0, modes[0], feedback);
	osc.set_slot(1, modes[1]);
	osc.configure(0, c.osc[k], c.slots[k]);
	osc.reset();
	return osc;
}

/// The reference for osc 1 with @p modes reading osc 2's dry render, osc 2 (a triangle) with no slots, at 2x,
/// mixed and decimated, over @p blocks blocks.
[[nodiscard]] std::vector<f32> reference_2x(const WarpPartControls& c, std::array<warp::Mode, 2> modes,
                                            std::size_t blocks) {
	auto o1 = w0_osc(c, 0, warp::Shape::SAW, warp::Rate::X2, modes);
	auto o2 = w0_osc(c, 1, warp::Shape::TRIANGLE, warp::Rate::X2, {warp::Mode::OFF, warp::Mode::OFF});
	dsp::fp::HalfbandDecimator<f32> d;
	std::vector<f32> out(blocks * kBlock);
	constexpr std::size_t kChunk = WarpStage::kChunk;
	std::vector<f32> y1(2 * kChunk), y2(2 * kChunk), mix(2 * kChunk);
	std::vector<uint32_t> p1(2 * kChunk), p2(2 * kChunk), dry(2 * kChunk);
	for (std::size_t at = 0; at < out.size(); at += kChunk) {
		o2.render(y2, p2, {});
		warp::Inputs<f32> in;
		in.signal = {std::span<const f32>{y2}, std::span<const f32>{y2}};
		in.master = {std::span<const uint32_t>{p2}, std::span<const uint32_t>{p2}};
		o1.render(y1, p1, in, dry);
		for (std::size_t i = 0; i < mix.size(); ++i) {
			mix[i] = (y1[i] * c.level1) + (y2[i] * c.level2);
		}
		d.decimate(mix, std::span<f32>{out}.subspan(at, kChunk));
	}
	return out;
}

[[nodiscard]] WarpSound sound_with(std::array<warp::Mode, 2> osc1_modes, Modulator modulator = Modulator::OTHER_OSC) {
	WarpSound s;
	s.osc[0] = {.shape = warp::Shape::SAW,
	            .slots = {WarpSlotSound{.mode = osc1_modes[0], .modulator = modulator},
	                      WarpSlotSound{.mode = osc1_modes[1], .modulator = modulator}}};
	s.osc[1] = {.shape = warp::Shape::TRIANGLE};
	return s;
}

} // namespace

// clang-format off
describe warp_voice_spec_body("warp stage", ${
	dsp::fp::FlushToZero ftz;
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	it("renders the plain 1x path with no slot on", _ {
		const WarpPartControls c = controls();
		const std::vector<f32> got = stage(sound_with({warp::Mode::OFF, warp::Mode::OFF}), c, 4);
		auto o1 = w0_osc(c, 0, warp::Shape::SAW, warp::Rate::X1, {warp::Mode::OFF, warp::Mode::OFF});
		auto o2 = w0_osc(c, 1, warp::Shape::TRIANGLE, warp::Rate::X1, {warp::Mode::OFF, warp::Mode::OFF});
		std::vector<f32> y1(got.size()), y2(got.size());
		std::vector<uint32_t> p(got.size());
		o1.render(y1, p, {});
		o2.render(y2, p, {});
		std::size_t off = 0;
		for (std::size_t i = 0; i < got.size(); ++i) {
			if (got[i] != (y1[i] * c.level1) + (y2[i] * c.level2)) { ++off; }
		}
		expect(off).to_equal(std::size_t{0});
	});
	it("renders a warped oscillator as its warp::Osc at 2x, mixed and decimated", _ {
		const WarpPartControls c = controls();
		for (const auto modes : {std::array{warp::Mode::FM_PHASE, warp::Mode::PW_SQUEEZE},
		                         std::array{warp::Mode::SYNC_HARD, warp::Mode::FOLD},
		                         std::array{warp::Mode::RING, warp::Mode::OFF}}) {
			expect(stage(sound_with(modes), c, 4) == reference_2x(c, modes, 4)).to_equal(true);
		}
	});
	it("depends on slot order", _ {
		const WarpPartControls c = controls();
		expect(stage(sound_with({warp::Mode::FM_PHASE, warp::Mode::PW_SQUEEZE}), c, 2)
		       == stage(sound_with({warp::Mode::PW_SQUEEZE, warp::Mode::FM_PHASE}), c, 2)).to_equal(false);
	});
	it("reads the other oscillator's dry render, whatever its own warps", _ {
		WarpPartControls c = controls();
		c.level2 = 0.f; // only osc 1 heard: its modulator must be osc 2 dry
		WarpSound s = sound_with({warp::Mode::FM_PHASE, warp::Mode::OFF});
		s.osc[1].slots = {WarpSlotSound{.mode = warp::Mode::FOLD}, WarpSlotSound{}};
		expect(stage(s, c, 4) == reference_2x(c, {warp::Mode::FM_PHASE, warp::Mode::OFF}, 4)).to_equal(true);
	});
	it("keeps full-depth feedback finite and bounded for a second", _ {
		WarpPartControls c = controls();
		c.slots[0][0].depth = 1.f;
		const std::vector<f32> y = stage(sound_with({warp::Mode::FM_PHASE, warp::Mode::OFF}, Modulator::SELF), c, 375);
		f32 peak = 0.f;
		bool finite = true;
		for (const f32 x : y) {
			finite = finite && std::isfinite(x);
			peak = std::max(peak, std::fabs(x));
		}
		expect(finite).to_equal(true);
		expect(peak).to_be_less_than(4.f);
	});
	it("renders a block in chunks as it renders it whole", _ {
		const WarpPartControls c = controls();
		const WarpSound s = sound_with({warp::Mode::FM_PHASE, warp::Mode::RING});
		expect(stage(s, c, 4, 128) == stage(s, c, 16, 32)).to_equal(true);
		expect(stage(s, c, 8, 64) == stage(s, c, 16, 32)).to_equal(true);
	});
	it("renders at 1x with its warps kept under CPU pressure", _ {
		const WarpPartControls c = controls();
		WarpSound s = sound_with({warp::Mode::RING, warp::Mode::OFF});
		s.dire = true;
		expect(warp_shared_for(s).rate == warp::Rate::X1).to_equal(true);
		const std::vector<f32> got = stage(s, c, 2);
		auto o2 = w0_osc(c, 1, warp::Shape::TRIANGLE, warp::Rate::X1, {warp::Mode::OFF, warp::Mode::OFF});
		auto o1 = w0_osc(c, 0, warp::Shape::SAW, warp::Rate::X1, {warp::Mode::RING, warp::Mode::OFF});
		std::vector<f32> y1(got.size()), y2(got.size());
		std::vector<uint32_t> p1(got.size()), p2(got.size());
		o2.render(y2, p2, {});
		warp::Inputs<f32> in;
		in.signal = {std::span<const f32>{y2}, std::span<const f32>{y2}};
		o1.render(y1, p1, in);
		std::size_t off = 0;
		for (std::size_t i = 0; i < got.size(); ++i) {
			if (got[i] != (y1[i] * c.level1) + (y2[i] * c.level2)) { ++off; }
		}
		expect(off).to_equal(std::size_t{0});
	});
	it("renders a value-initialised lane as silence, block after block", _ {
		using V = dsp::Pack<f32, 4>;
		const WarpStage::Shared shared = warp_shared_for(sound_with({warp::Mode::FM_PHASE, warp::Mode::OFF}));
		const WarpStage::BlockT<V> block{};
		WarpStage::StateT<V> state{};
		std::array<V, kBlock> io{};
		std::size_t loud = 0;
		for (int b = 0; b < 4; ++b) {
			WarpStage::render_block(shared, NoCoefficients<V>{}, block, state, std::span<V>{io});
			for (const V& y : io) {
				for (std::size_t l = 0; l < 4; ++l) { loud += y.get(l) != 0.f ? 1 : 0; }
			}
		}
		expect(loud).to_equal(std::size_t{0});
	});
	it("gives each part its own noise, the same for the same part", _ {
		WarpSound s = sound_with({warp::Mode::OFF, warp::Mode::OFF});
		s.noise = true;
		const WarpStage::Shared shared = warp_shared_for(s);
		const auto a = WarpStage::start(shared, NoteOn{.note = 60.f, .unison_part = 0});
		const auto b = WarpStage::start(shared, NoteOn{.note = 60.f, .unison_part = 0});
		const auto c = WarpStage::start(shared, NoteOn{.note = 60.f, .unison_part = 1});
		expect(a.noise).to_equal(b.noise);
		expect(a.noise).not_().to_equal(c.noise);
	});
});
// clang-format on
DELUGE_SPEC(warp_voice_spec, warp_voice_spec_body)
