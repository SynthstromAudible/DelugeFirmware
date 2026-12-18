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
#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/warp/warp_osc.h"
#include "dsp/float/wavetable/table.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/stage.h"
#include "synth/pool/warp_voice.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "float_wavetable_tables.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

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
                                    std::array<warp::Mode, 2> modes, bool feedback = false,
                                    std::size_t super_count = warp::kSuperCopies) {
	warp::Osc<f32> osc;
	osc.set_shape(shape);
	osc.set_rate(rate);
	osc.set_slot(0, modes[0], feedback);
	osc.set_slot(1, modes[1]);
	osc.set_super_count(super_count);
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
	dsp::fp::warp::Decimator<f32> d;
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

[[nodiscard]] WarpSound sound_with(std::array<warp::Mode, 2> osc1_modes, Modulator modulator = Modulator::OtherOsc,
                                   std::size_t super_count = warp::kSuperCopies) {
	WarpSound s;
	s.osc[0] = {.shape = warp::Shape::SAW,
	            .slots = {WarpSlotSound{.mode = osc1_modes[0], .modulator = modulator},
	                      WarpSlotSound{.mode = osc1_modes[1], .modulator = modulator}}};
	s.osc[0].super_count = static_cast<uint8_t>(super_count);
	s.osc[1] = {.shape = warp::Shape::TRIANGLE};
	return s;
}

/// The specs' wavetable, written once (synthetic: the same bytes under every float flag).
[[nodiscard]] const dsp::fp::wavetable::View& table64() {
	static const wavetable_tables::Table t = wavetable_tables::synthetic(64, 41U);
	return t.view;
}

/// Osc 1 of @p shape on table64 with @p modes from osc 2's dry render, osc 2 a triangle with no slots.
[[nodiscard]] WarpSound wavetable_sound(warp::Shape shape, std::array<warp::Mode, 2> modes,
                                        Modulator modulator = Modulator::OtherOsc) {
	WarpSound s = sound_with(modes, modulator);
	s.osc[0].shape = shape;
	s.osc[0].table = &table64();
	return s;
}

/// The engine reference for osc 1 (@p shape on table64, @p modes reading osc 2's dry render) beside osc 2 (a
/// triangle) at @p rate, mixed and, at 2x, decimated, chunk by chunk as the stage renders, over @p blocks blocks.
[[nodiscard]] std::vector<f32> wavetable_reference(const WarpPartControls& c, warp::Shape shape,
                                                   std::array<warp::Mode, 2> modes, warp::Rate rate,
                                                   std::size_t blocks) {
	auto o1 = w0_osc(c, 0, shape, rate, modes);
	o1.set_table(&table64());
	o1.configure(0, c.osc[0], c.slots[0]);
	auto o2 = w0_osc(c, 1, warp::Shape::TRIANGLE, rate, {warp::Mode::OFF, warp::Mode::OFF});
	dsp::fp::warp::Decimator<f32> d;
	const std::size_t factor = std::to_underlying(rate);
	std::vector<f32> out(blocks * kBlock);
	constexpr std::size_t kChunk = WarpStage::kChunk;
	const std::size_t m = kChunk * factor;
	std::vector<f32> y1(m), y2(m), mix(m);
	std::vector<uint32_t> p1(m), p2(m), dry(m);
	for (std::size_t at = 0; at < out.size(); at += kChunk) {
		o2.render(y2, p2, {});
		warp::Inputs<f32> in;
		in.signal = {std::span<const f32>{y2}, std::span<const f32>{y2}};
		in.master = {std::span<const uint32_t>{p2}, std::span<const uint32_t>{p2}};
		o1.render(y1, p1, in, dry);
		for (std::size_t i = 0; i < m; ++i) {
			mix[i] = (y1[i] * c.level1) + (y2[i] * c.level2);
		}
		if (rate == warp::Rate::X2) {
			d.decimate(mix, std::span<f32>{out}.subspan(at, kChunk));
		}
		else {
			std::copy_n(mix.begin(), kChunk, out.begin() + static_cast<std::ptrdiff_t>(at));
		}
	}
	return out;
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
		const std::vector<f32> y = stage(sound_with({warp::Mode::FM_PHASE, warp::Mode::OFF}, Modulator::Self), c, 375);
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
	it("renders SUPER alone at 1x, and at 2x beside any other slot", _ {
		expect(warp_shared_for(sound_with({warp::Mode::SUPER, warp::Mode::OFF})).rate == warp::Rate::X1).to_equal(true);
		WarpSound both = sound_with({warp::Mode::SUPER, warp::Mode::OFF});
		both.osc[1].slots[0] = WarpSlotSound{.mode = warp::Mode::SUPER};
		expect(warp_shared_for(both).rate == warp::Rate::X1).to_equal(true);
		for (const warp::Mode other : {warp::Mode::FM_PHASE, warp::Mode::SYNC_HARD, warp::Mode::FOLD}) {
			expect(warp_shared_for(sound_with({warp::Mode::SUPER, other})).rate == warp::Rate::X2).to_equal(true);
			WarpSound elsewhere = sound_with({warp::Mode::SUPER, warp::Mode::OFF});
			elsewhere.osc[1].slots[0] = WarpSlotSound{.mode = other};
			expect(warp_shared_for(elsewhere).rate == warp::Rate::X2).to_equal(true);
		}
		WarpSound dire = sound_with({warp::Mode::SUPER, warp::Mode::FM_PHASE});
		dire.dire = true;
		expect(warp_shared_for(dire).rate == warp::Rate::X1).to_equal(true);
	});
	it("gives each oscillator its sound's copy count", _ {
		const WarpStage::Shared shared =
		    warp_shared_for(sound_with({warp::Mode::SUPER, warp::Mode::OFF}, Modulator::OtherOsc, 3));
		expect(static_cast<int>(shared.osc[0].super_count)).to_equal(3);
	});
	it("renders SUPER alone as its warp::Osc at 1x, mixed", _ {
		const WarpPartControls c = controls();
		const std::vector<f32> got = stage(sound_with({warp::Mode::SUPER, warp::Mode::OFF}), c, 4);
		auto o1 = w0_osc(c, 0, warp::Shape::SAW, warp::Rate::X1, {warp::Mode::SUPER, warp::Mode::OFF});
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
	it("renders SUPER beside a warp as its warp::Osc at 2x, mixed and decimated", _ {
		const WarpPartControls c = controls();
		for (const auto modes : {std::array{warp::Mode::SUPER, warp::Mode::FM_PHASE},
		                         std::array{warp::Mode::SUPER, warp::Mode::SYNC_HARD},
		                         std::array{warp::Mode::FOLD, warp::Mode::SUPER}}) {
			expect(stage(sound_with(modes), c, 4) == reference_2x(c, modes, 4)).to_equal(true);
		}
	});
	it("lets the other oscillator hear a SUPER oscillator as its plain centre wave", _ {
		WarpPartControls c = controls();
		c.level1 = 0.f; // only osc 2 heard: its modulator must be osc 1's plain saw
		WarpSound super = sound_with({warp::Mode::SUPER, warp::Mode::OFF});
		super.osc[1].slots[0] = WarpSlotSound{.mode = warp::Mode::FM_PHASE, .modulator = Modulator::OtherOsc};
		WarpSound plain = super;
		plain.osc[0].slots = {};
		expect(stage(super, c, 4) == stage(plain, c, 4)).to_equal(true);
	});
	it("renders SUPER in chunks as it renders it whole", _ {
		const WarpPartControls c = controls();
		const WarpSound s = sound_with({warp::Mode::SUPER, warp::Mode::FM_PHASE});
		expect(stage(s, c, 4, 128) == stage(s, c, 16, 32)).to_equal(true);
	});
	context("wavetables", _ {
		WarpPartControls c = controls();
		c.osc[0].position = 0.35f;
		c.osc[0].angle = 45.f;
		it("renders a wavetable oscillator as the engine does", _ {
			const std::vector<f32> got = stage(wavetable_sound(warp::Shape::WAVETABLE_2D, {warp::Mode::FM_PHASE, warp::Mode::OFF}), c, 2);
			const std::vector<f32> want = wavetable_reference(c, warp::Shape::WAVETABLE_2D, {warp::Mode::FM_PHASE, warp::Mode::OFF}, warp::Rate::X2, 2);
			for (std::size_t i = 0; i < got.size(); ++i) { expect(got[i]).to_equal(want[i]); }
		});
		it("routes another oscillator into a wavetable's SCAN", _ {
			const std::vector<f32> got = stage(wavetable_sound(warp::Shape::WAVETABLE, {warp::Mode::SCAN, warp::Mode::OFF}), c, 2);
			const std::vector<f32> want = wavetable_reference(c, warp::Shape::WAVETABLE, {warp::Mode::SCAN, warp::Mode::OFF}, warp::Rate::X2, 2);
			for (std::size_t i = 0; i < got.size(); ++i) { expect(got[i]).to_equal(want[i]); }
		});
		it("renders silence for an oscillator without its table, beside a working one", _ {
			WarpSound missing = wavetable_sound(warp::Shape::WAVETABLE, {warp::Mode::OFF, warp::Mode::OFF});
			missing.osc[0].table = nullptr;
			WarpPartControls quiet = c;
			quiet.level1 = 0.f;
			const std::vector<f32> got = stage(missing, c, 2);
			const std::vector<f32> want = stage(sound_with({warp::Mode::OFF, warp::Mode::OFF}), quiet, 2);
			for (std::size_t i = 0; i < got.size(); ++i) { expect(got[i]).to_equal(want[i]); }
		});
		it("ignores SCAN on a VA shape, and SCAN from SELF", _ {
			const WarpSound va_scan = sound_with({warp::Mode::SCAN, warp::Mode::OFF});
			WarpSound self_scan = wavetable_sound(warp::Shape::WAVETABLE, {warp::Mode::SCAN, warp::Mode::OFF}, Modulator::Self);
			expect(static_cast<int>(warp_shared_for(va_scan).rate)).to_equal(static_cast<int>(warp::Rate::X1));
			expect(static_cast<int>(warp_shared_for(self_scan).rate)).to_equal(static_cast<int>(warp::Rate::X1));
			expect(warp_shared_for(va_scan).own_is_dry[1]).to_be_false();
			// A slot that reads no signal does no modulator work: a SINE beside a resolved-off SCAN is not rendered.
			WarpSound va_sine = sound_with({warp::Mode::SCAN, warp::Mode::FOLD}, Modulator::Sine);
			expect(static_cast<int>(warp_shared_for(va_sine).modulator[0][0])).to_equal(static_cast<int>(Modulator::Self));
			expect(static_cast<int>(warp_shared_for(va_sine).modulator[0][1])).to_equal(static_cast<int>(Modulator::Self));
			const std::vector<f32> a = stage(va_scan, c, 2);
			const std::vector<f32> b = stage(sound_with({warp::Mode::OFF, warp::Mode::OFF}), c, 2);
			for (std::size_t i = 0; i < a.size(); ++i) { expect(a[i]).to_equal(b[i]); }
			const std::vector<f32> x = stage(self_scan, c, 2);
			const std::vector<f32> y = stage(wavetable_sound(warp::Shape::WAVETABLE, {warp::Mode::OFF, warp::Mode::OFF}), c, 2);
			for (std::size_t i = 0; i < x.size(); ++i) { expect(x[i]).to_equal(y[i]); }
		});
		it("ramps a wavetable's position over the block, not its first chunk", _ {
			// A slotless WAVETABLE at 1x, osc 2 silent: block 1 at 0.2, block 2 at 0.7; equal to the engine rendered whole.
			const WarpSound s = wavetable_sound(warp::Shape::WAVETABLE, {warp::Mode::OFF, warp::Mode::OFF});
			const WarpStage::Shared shared = warp_shared_for(s);
			WarpPartControls ca = c;
			ca.level2 = 0.f;
			WarpStage::StateT<f32> state = WarpStage::start(shared, NoteOn{});
			std::vector<f32> got(2 * kBlock);
			auto o1 = w0_osc(ca, 0, warp::Shape::WAVETABLE, warp::Rate::X1, {warp::Mode::OFF, warp::Mode::OFF});
			o1.set_table(&table64());
			std::vector<f32> want(2 * kBlock);
			std::vector<uint32_t> phase(kBlock);
			for (std::size_t b = 0; b < 2; ++b) {
				ca.osc[0].position = b == 0 ? 0.2f : 0.7f;
				const WarpStage::BlockT<f32> block = WarpStage::block(shared, ca);
				WarpStage::render_block(shared, NoCoefficients<f32>{}, block, state, std::span<f32>{got}.subspan(b * kBlock, kBlock));
				o1.configure(0, ca.osc[0], ca.slots[0]);
				o1.render(std::span<f32>{want}.subspan(b * kBlock, kBlock), phase, {});
			}
			for (std::size_t i = 0; i < got.size(); ++i) { expect(got[i]).to_equal(want[i] * ca.level1); }
		});
	});
});
// clang-format on
DELUGE_SPEC(warp_voice_spec, warp_voice_spec_body)
