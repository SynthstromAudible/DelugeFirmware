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

// fp::warp::Osc: the unwarped saw's harmonics, exact identities (harmonic ×2 = double pitch; syncs repeat at the
// master's period; a noise sync resets on its crossing), slot order, bounded feedback, the 2x path's fundamental, and
// every lane of a pack equal to the scalar stage in every mode.

#include "dsp/core/pack_f32.h"
#include "dsp/core/types.h"
#include "dsp/fixed/osc/supersaw_tuning.h"
#include "dsp/float/flush_to_zero.h"
#include "dsp/float/math/blep.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/math/sine.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/output_warps.h"
#include "dsp/float/warp/warp_osc.h"
#include "dsp/float/wavetable/read.h"
#include "dsp/float/wavetable/rotate.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "dsp/float/wavetable/table.h"
#include "float_wavetable_tables.h"
#include "warp_osc_records.h"
#include "warp_spec_support.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

// The spec's own float arithmetic rounds as written, as the stage's does, so its twin built with unsafe-math float
// flags (warp_osc_unsafe_math_spec) holds the stage to the same results.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

struct Setup {
	warp::Shape shape = warp::Shape::SAW;
	warp::Rate rate = warp::Rate::X1;
	std::array<warp::Mode, 2> modes{warp::Mode::OFF, warp::Mode::OFF};
	bool feedback = false;                        ///< Slot 0 is FM_PHASE with feedback.
	bool feedback1 = false;                       ///< Slot 1 is FM_PHASE with feedback.
	std::size_t super_count = warp::kSuperCopies; ///< SUPER's copies.
	warp::OscSettings osc{};
	std::array<warp::SlotSettings, 2> slots{};
	const wavetable::View* table = nullptr; ///< WAVETABLE's table.
};

/// The scalar stage's output for @p s over @p n render-rate samples, both slots reading @p signal and @p master.
[[nodiscard]] std::vector<f32> render(const Setup& s, std::size_t n, std::span<const f32> signal = {},
                                      std::span<const uint32_t> master = {}) {
	warp::Osc<f32> osc;
	osc.set_shape(s.shape);
	osc.set_rate(s.rate);
	osc.set_slot(0, s.modes[0], s.feedback);
	osc.set_slot(1, s.modes[1], s.feedback1);
	osc.set_super_count(s.super_count);
	osc.set_table(s.table);
	osc.configure(0, s.osc, s.slots);
	osc.reset();
	std::vector<f32> out(n);
	std::vector<uint32_t> phase(n);
	std::vector<uint32_t> dry(n);
	warp::Inputs<f32> in;
	in.signal = {signal, signal};
	in.master = {master, master};
	osc.render(out, phase, in, dry);
	return out;
}

/// A sine at @p freq cycles per sample, @p n samples.
[[nodiscard]] std::vector<f32> sine(double freq, std::size_t n) {
	std::vector<f32> x(n);
	for (std::size_t i = 0; i < n; ++i) {
		x[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * freq * static_cast<double>(i)));
	}
	return x;
}

constexpr std::array kAllModes{warp::Mode::FM_LINEAR,  warp::Mode::FM_PHASE, warp::Mode::SYNC_HARD,
                               warp::Mode::SYNC_RATIO, warp::Mode::RING,     warp::Mode::AM,
                               warp::Mode::PW_SQUEEZE, warp::Mode::PW_ASYM,  warp::Mode::PW_HARMONIC,
                               warp::Mode::FOLD,       warp::Mode::DRIVE};

/// The specs' 64-frame wavetable, written once (synthetic: the same bytes under every float flag).
[[nodiscard]] const wavetable::View& table64() {
	static const wavetable_tables::Table t = wavetable_tables::synthetic(64, 41U);
	return t.view;
}

/// FNV-1a over the samples' bits: the digest a record pins.
[[nodiscard]] uint32_t digest(std::span<const f32> out) {
	uint32_t h = 2166136261U;
	for (const f32 x : out) {
		h = (h ^ std::bit_cast<uint32_t>(x)) * 16777619U;
	}
	return h;
}

constexpr std::array kShapes{warp::Shape::SAW, warp::Shape::TRIANGLE, warp::Shape::SINE, warp::Shape::PULSE};
/// The other slot beside SUPER: off, each phasor warp, each read warp and each output warp.
constexpr std::array kBesideSuper{warp::Mode::OFF,         warp::Mode::FM_LINEAR,  warp::Mode::SYNC_HARD,
                                  warp::Mode::FM_PHASE,    warp::Mode::PW_SQUEEZE, warp::Mode::PW_ASYM,
                                  warp::Mode::PW_HARMONIC, warp::Mode::RING,       warp::Mode::AM,
                                  warp::Mode::FOLD,        warp::Mode::DRIVE};

/// @p s with its SUPER slot off: the plain oscillator it must equal at one copy or wet 0.
[[nodiscard]] Setup plain_of(Setup s) {
	for (warp::Mode& m : s.modes) {
		if (m == warp::Mode::SUPER) {
			m = warp::Mode::OFF;
		}
	}
	return s;
}

/// SUPER's reference for @p s (SUPER in slot 0; slot 1 off, a phasor warp or a read warp, no feedback): each copy
/// rendered alone by the plain oscillator, at its increment, SUPER's band and its starting phases, then scaled by its
/// gain and summed in copy order, as SUPER sums. With @p then, the second half of the samples renders under its slot
/// settings (its modes must be @p s's).
[[nodiscard]] std::vector<f32> super_reference(const Setup& s, std::size_t n, std::span<const f32> signal,
                                               std::span<const uint32_t> master, const Setup* then = nullptr) {
	const warp::OscModes modes{.shape = s.shape,
	                           .rate = s.rate,
	                           .slot = s.modes,
	                           .super_count = static_cast<uint8_t>(s.super_count),
	                           .table = s.table};
	const warp::OscBlockT<f32> block = warp::osc_block(modes, s.osc, s.slots);
	const warp::OscBlockT<f32> block_then = warp::osc_block(modes, s.osc, then != nullptr ? then->slots : s.slots);
	const std::size_t split = then != nullptr ? n / 2 : n;
	warp::OscModes plain = modes;
	plain.slot[0] = warp::Mode::OFF;
	warp::Inputs<f32> in;
	in.signal = {signal, signal};
	in.master = {master, master};
	std::vector<f32> sum(n);
	std::vector<f32> y(n);
	std::vector<uint32_t> phase(n);
	std::vector<uint32_t> dry(n);
	for (std::size_t k = 0; k < s.super_count; ++k) {
		warp::OscBlockT<f32> b = block;
		b.inc = warp::super_increment(block, k);
		warp::OscBlockT<f32> b_then = block_then;
		b_then.inc = warp::super_increment(block_then, k);
		warp::OscStateT<f32> st{};
		if (k > 0) {
			st.phase = supersaw::side_phase(0, k - 1);
			st.dry_phase = st.phase;
			st.rot_prev = st.phase; // a copy at rest at its side phase has not wrapped
			st.rot_prev_dry = st.phase;
		}
		for (const auto& [at, len, bk] :
		     {std::tuple{std::size_t{0}, split, &b}, std::tuple{split, n - split, &b_then}}) {
			if (len == 0) {
				continue;
			}
			warp::Inputs<f32> part;
			part.signal = {signal.subspan(at, len), signal.subspan(at, len)};
			part.master = {master.subspan(at, len), master.subspan(at, len)};
			warp::render_osc(plain, *bk, st, std::span<f32>{y}.subspan(at, len), std::span<uint32_t>{phase}.first(len),
			                 part, std::span<uint32_t>{dry}.first(len));
		}
		for (std::size_t i = 0; i < n; ++i) {
			const f32 g = warp::super_gain(block, k);
			sum[i] = k == 0 ? g * y[i] : sum[i] + (g * y[i]);
		}
	}
	return sum;
}

/// @p x through slot @p s's output warp under @p setup, as the oscillator applies it, the modulator at @p signal.
[[nodiscard]] f32 output_warp(const Setup& setup, std::size_t s, f32 x, f32 signal) {
	const warp::OscModes modes{.shape = setup.shape, .rate = setup.rate, .slot = setup.modes};
	const warp::OscBlockT<f32> b = warp::osc_block(modes, setup.osc, setup.slots);
	switch (setup.modes[s]) {
	case warp::Mode::RING:
		return warp::ring(x, signal);
	case warp::Mode::AM:
		return warp::am(x, signal, b.slot[s].depth);
	case warp::Mode::FOLD:
		return warp::fold(x, b.slot[s].depth);
	case warp::Mode::DRIVE:
		return warp::drive(x, b.slot[s].depth);
	default:
		return x;
	}
}

/// A master phasor at 0.0057 cycles per sample, @p n samples.
[[nodiscard]] std::vector<uint32_t> master_phasor(std::size_t n) {
	std::vector<uint32_t> master(n);
	for (std::size_t i = 0; i < n; ++i) {
		master[i] = static_cast<uint32_t>(i + 1) * increment_of(0.0057f);
	}
	return master;
}

/// Every pinned render: each mode alone at 1x and 2x, slot order both ways, feedback, each shape with no slots, a 2x
/// render through the decimator, then SUPER in each shape, at three copies, beside four modes and beside feedback.
/// Each is 512 render-rate samples at 0.013 cycles per output sample (a saw unless the entry names a shape), slot
/// depth 0.6 and ratio 3, the modulator a sine at 0.0031, a hard sync's master a phasor at 0.0057.
[[nodiscard]] std::vector<std::pair<std::string, uint32_t>> pinned_digests() {
	constexpr std::size_t kN = 512;
	const std::vector<f32> signal = sine(0.0031, kN);
	std::vector<uint32_t> master(kN);
	for (std::size_t i = 0; i < kN; ++i) {
		master[i] = static_cast<uint32_t>(static_cast<uint64_t>(i) * 24481565ULL); // 0.0057 · 2^32 per sample
	}
	std::vector<std::pair<std::string, uint32_t>> out;
	const auto add = [&](const std::string& name, const Setup& s) {
		const std::vector<f32> y = render(s, kN, signal, master);
		out.emplace_back(name, digest(y));
	};
	const warp::OscSettings osc{.frequency = 0.013f, .pulse_width = 0.3f};
	const std::array<warp::SlotSettings, 2> slots{warp::SlotSettings{.depth = 0.6f, .ratio = 3.f},
	                                              warp::SlotSettings{.depth = 0.6f, .ratio = 3.f}};
	for (const warp::Mode m : kAllModes) {
		for (const warp::Rate r : {warp::Rate::X1, warp::Rate::X2}) {
			add("mode" + std::to_string(static_cast<int>(m)) + (r == warp::Rate::X1 ? "_x1" : "_x2"),
			    {.rate = r, .modes = {m, warp::Mode::OFF}, .osc = osc, .slots = slots});
		}
	}
	add("pm_then_squeeze",
	    {.rate = warp::Rate::X2, .modes = {warp::Mode::FM_PHASE, warp::Mode::PW_SQUEEZE}, .osc = osc, .slots = slots});
	add("squeeze_then_pm",
	    {.rate = warp::Rate::X2, .modes = {warp::Mode::PW_SQUEEZE, warp::Mode::FM_PHASE}, .osc = osc, .slots = slots});
	add("fold_then_drive",
	    {.rate = warp::Rate::X2, .modes = {warp::Mode::FOLD, warp::Mode::DRIVE}, .osc = osc, .slots = slots});
	add("feedback", {.rate = warp::Rate::X2,
	                 .modes = {warp::Mode::FM_PHASE, warp::Mode::OFF},
	                 .feedback = true,
	                 .osc = osc,
	                 .slots = slots});
	for (const warp::Shape sh : {warp::Shape::SAW, warp::Shape::TRIANGLE, warp::Shape::SINE, warp::Shape::PULSE}) {
		add("shape" + std::to_string(static_cast<int>(sh)), {.shape = sh, .osc = osc});
	}
	{
		const std::vector<f32> wide =
		    render({.rate = warp::Rate::X2, .modes = {warp::Mode::FOLD, warp::Mode::OFF}, .osc = osc, .slots = slots},
			       kN, signal, master);
		warp::Decimator<f32> d;
		std::vector<f32> y(kN / 2);
		d.decimate(wide, y);
		out.emplace_back("decimated", digest(y));
	}
	for (const warp::Shape sh : kShapes) {
		add("super_shape" + std::to_string(static_cast<int>(sh)),
		    {.shape = sh, .modes = {warp::Mode::SUPER, warp::Mode::OFF}, .osc = osc, .slots = slots});
	}
	add("super_count3", {.modes = {warp::Mode::SUPER, warp::Mode::OFF}, .super_count = 3, .osc = osc, .slots = slots});
	for (const warp::Mode m : {warp::Mode::FM_LINEAR, warp::Mode::SYNC_HARD, warp::Mode::FM_PHASE, warp::Mode::FOLD}) {
		add("super_mode" + std::to_string(static_cast<int>(m)),
		    {.rate = warp::Rate::X2, .modes = {warp::Mode::SUPER, m}, .osc = osc, .slots = slots});
	}
	add("super_feedback", {.rate = warp::Rate::X2,
	                       .modes = {warp::Mode::SUPER, warp::Mode::FM_PHASE},
	                       .feedback1 = true,
	                       .osc = osc,
	                       .slots = slots});
	const warp::OscSettings wt{.frequency = 0.013f, .position = 0.35f};
	add("wavetable_x2",
	    {.shape = warp::Shape::WAVETABLE, .rate = warp::Rate::X2, .osc = wt, .slots = slots, .table = &table64()});
	add("wavetable_pm", {.shape = warp::Shape::WAVETABLE,
	                     .rate = warp::Rate::X2,
	                     .modes = {warp::Mode::FM_PHASE, warp::Mode::OFF},
	                     .osc = wt,
	                     .slots = slots,
	                     .table = &table64()});
	add("wavetable_sync", {.shape = warp::Shape::WAVETABLE,
	                       .rate = warp::Rate::X2,
	                       .modes = {warp::Mode::SYNC_HARD, warp::Mode::OFF},
	                       .osc = wt,
	                       .slots = slots,
	                       .table = &table64()});
	const warp::OscSettings wt45{.frequency = 0.013f, .position = 0.35f, .angle = 45.f};
	const warp::OscSettings wt90{.frequency = 0.013f, .position = 0.35f, .angle = 90.f};
	add("wavetable2d_a45", {.shape = warp::Shape::WAVETABLE_2D, .osc = wt45, .slots = slots, .table = &table64()});
	add("wavetable2d_a90", {.shape = warp::Shape::WAVETABLE_2D, .osc = wt90, .slots = slots, .table = &table64()});
	const std::array<warp::SlotSettings, 2> half{warp::SlotSettings{.depth = 0.6f, .ratio = 3.f, .wet = 0.5f},
	                                             warp::SlotSettings{.depth = 0.6f, .ratio = 3.f}};
	add("wavetable2d_fmlin_wet", {.shape = warp::Shape::WAVETABLE_2D,
	                              .modes = {warp::Mode::FM_LINEAR, warp::Mode::OFF},
	                              .osc = wt45,
	                              .slots = half,
	                              .table = &table64()});
	add("wavetable2d_feedback", {.shape = warp::Shape::WAVETABLE_2D,
	                             .modes = {warp::Mode::FM_PHASE, warp::Mode::OFF},
	                             .feedback = true,
	                             .osc = wt45,
	                             .slots = slots,
	                             .table = &table64()});
	const std::array<warp::SlotSettings, 2> scan{warp::SlotSettings{.depth = 0.6f}, warp::SlotSettings{}};
	add("wavetable_scan", {.shape = warp::Shape::WAVETABLE,
	                       .rate = warp::Rate::X2,
	                       .modes = {warp::Mode::SCAN, warp::Mode::OFF},
	                       .osc = wt,
	                       .slots = scan,
	                       .table = &table64()});
	add("wavetable2d_scan", {.shape = warp::Shape::WAVETABLE_2D,
	                         .rate = warp::Rate::X2,
	                         .modes = {warp::Mode::SCAN, warp::Mode::OFF},
	                         .osc = wt45,
	                         .slots = scan,
	                         .table = &table64()});
	add("super_wavetable", {.shape = warp::Shape::WAVETABLE,
	                        .modes = {warp::Mode::SUPER, warp::Mode::OFF},
	                        .osc = wt,
	                        .slots = slots,
	                        .table = &table64()});
	add("super_wavetable2d", {.shape = warp::Shape::WAVETABLE_2D,
	                          .modes = {warp::Mode::SUPER, warp::Mode::OFF},
	                          .osc = wt45,
	                          .slots = slots,
	                          .table = &table64()});
	add("wavetable2d_pm", {.shape = warp::Shape::WAVETABLE_2D,
	                       .rate = warp::Rate::X2,
	                       .modes = {warp::Mode::FM_PHASE, warp::Mode::OFF},
	                       .osc = wt45,
	                       .slots = slots,
	                       .table = &table64()});
	return out;
}

} // namespace

// clang-format off
describe warp_osc_spec_body("warped oscillator", ${
	fp::FlushToZero ftz;
	build_saw_bands();
	build_tri_bands();
	it("renders the band-limited saw's harmonics with no slots", _ {
		const std::vector<f32> y = render({.osc = {.frequency = 0.04f}}, 1600);
		for (int k = 1; k <= 5; ++k) {
			const double expected = 2.0 / (std::numbers::pi * k);
			expect(warp_spec::bin(y, 0.04 * k)).to_be_within(0.02 * expected).of(expected);
		}
	});
	it("doubles the pitch exactly with a harmonic ratio of 2", _ {
		const std::vector<f32> warped = render({.modes = {warp::Mode::PW_HARMONIC, warp::Mode::OFF},
		                                        .osc = {.frequency = 1.f / 64.f}, .slots = {{{.depth = 0.125f}, {}}}},
		                                       512);
		const std::vector<f32> doubled = render({.osc = {.frequency = 2.f / 64.f}}, 512);
		for (std::size_t i = 0; i < 512; ++i) { expect(warped[i]).to_equal(doubled[i]); }
	});
	it("repeats at the base pitch under a ratio sync", _ {
		const std::vector<f32> y = render({.modes = {warp::Mode::SYNC_RATIO, warp::Mode::OFF},
		                                   .osc = {.frequency = 1.f / 128.f}, .slots = {{{.ratio = 2.5f}, {}}}},
		                                  512);
		for (std::size_t i = 128; i < 384; ++i) { expect(y[i + 128]).to_equal(y[i]); }
		// An unwarped saw at this pitch repeats too: the sync must also have changed the wave.
		const std::vector<f32> plain = render({.osc = {.frequency = 1.f / 128.f}}, 512);
		double largest = 0.0;
		for (std::size_t i = 0; i < 512; ++i) {
			largest = std::max(largest, std::abs(static_cast<double>(y[i] - plain[i])));
		}
		expect(largest).to_be_greater_than(0.5);
	});
	it("repeats at the master's pitch under a hard sync", _ {
		std::vector<uint32_t> master(512);
		for (std::size_t i = 0; i < 512; ++i) { master[i] = static_cast<uint32_t>(i + 1) * (uint32_t{1} << 25); }
		const std::vector<f32> y =
		    render({.modes = {warp::Mode::SYNC_HARD, warp::Mode::OFF}, .osc = {.frequency = 0.0123f}}, 512, {}, master);
		for (std::size_t i = 128; i < 384; ++i) { expect(y[i + 128]).to_equal(y[i]); }
	});
	it("resets on a noise modulator's rising crossing", _ {
		std::vector<f32> signal(64, -1.f);
		std::fill(signal.begin() + 40, signal.end(), 1.f);
		const std::vector<f32> y =
		    render({.modes = {warp::Mode::SYNC_HARD, warp::Mode::OFF}, .osc = {.frequency = 0.0123f}}, 64, signal);
		expect(y[40]).to_equal(0.f); // the saw read at phase 0
		expect(y[39]).not_().to_equal(0.f);
	});
	it("depends on slot order", _ {
		const warp::OscSettings osc{.frequency = 0.01f};
		const std::vector<f32> a = render({.modes = {warp::Mode::PW_SQUEEZE, warp::Mode::PW_HARMONIC}, .osc = osc,
		                                   .slots = {{{.depth = 0.5f}, {.depth = 0.3f}}}},
		                                  400);
		const std::vector<f32> b = render({.modes = {warp::Mode::PW_HARMONIC, warp::Mode::PW_SQUEEZE}, .osc = osc,
		                                   .slots = {{{.depth = 0.3f}, {.depth = 0.5f}}}},
		                                  400);
		double largest = 0.0;
		for (std::size_t i = 0; i < 400; ++i) {
			largest = std::max(largest, std::abs(static_cast<double>(a[i] - b[i])));
		}
		expect(largest).to_be_greater_than(1e-2);
	});
	it("keeps full-depth feedback finite and bounded for a second", _ {
		const std::vector<f32> y = render({.modes = {warp::Mode::FM_PHASE, warp::Mode::OFF}, .feedback = true,
		                                   .osc = {.frequency = 0.005f}, .slots = {{{.depth = 1.f}, {}}}},
		                                  44100);
		for (f32 v : y) {
			expect(std::isfinite(v)).to_be_true();
			expect(std::abs(v)).to_be_less_than(1.2f);
		}
	});
	it("keeps the fundamental through the 2x path and its decimator", _ {
		const std::vector<f32> y2 = render({.rate = warp::Rate::X2, .osc = {.frequency = 0.04f}}, 2 * (1600 + 64));
		warp::Decimator<f32> d;
		std::vector<f32> y(y2.size() / 2);
		d.decimate(y2, y);
		const std::vector<f32> window(y.begin() + 64, y.end());
		const double expected = 2.0 / std::numbers::pi;
		expect(warp_spec::bin(window, 0.04)).to_be_within(0.01 * expected).of(expected);
	});
	it("runs every lane as the scalar stage, bit for bit, in every mode", _ {
		constexpr std::size_t kN = 256;
		for (warp::Mode mode : kAllModes) {
			for (bool feedback : {false, true}) {
				if (feedback && mode != warp::Mode::FM_PHASE) { continue; }
				warp::Osc<Pack<f32, 4>> packed;
				packed.set_shape(warp::Shape::PULSE);
				packed.set_rate(warp::Rate::X2);
				packed.set_slot(0, mode, feedback);
				packed.set_slot(1, warp::Mode::PW_ASYM);
				std::array<std::vector<f32>, 4> signal;
				std::array<std::vector<uint32_t>, 4> master;
				std::vector<Pack<f32, 4>> signal_packed(kN);
				std::vector<U32Pack<4>> master_packed(kN);
				std::array<Setup, 4> setups;
				for (std::size_t l = 0; l < 4; ++l) {
					const auto lane = static_cast<f32>(l + 1);
					setups[l] = {.shape = warp::Shape::PULSE, .rate = warp::Rate::X2,
					             .modes = {mode, warp::Mode::PW_ASYM}, .feedback = feedback,
					             .osc = {.frequency = 0.01f * lane, .pulse_width = 0.3f},
					             .slots = {{{.depth = 0.2f * lane, .ratio = 0.5f + lane}, {.depth = 0.5f}}}};
					packed.configure(l, setups[l].osc, setups[l].slots);
					signal[l] = sine(0.003 * static_cast<double>(l + 1), kN);
					master[l].resize(kN);
					for (std::size_t i = 0; i < kN; ++i) {
						master[l][i] = static_cast<uint32_t>(i + 1) * increment_of(0.007f * lane);
						signal_packed[i].set(l, signal[l][i]);
						master_packed[i].set(l, master[l][i]);
					}
				}
				packed.reset();
				std::vector<Pack<f32, 4>> out(kN);
				std::vector<U32Pack<4>> phase(kN);
				warp::Inputs<Pack<f32, 4>> in;
				const bool sync_from_master = mode == warp::Mode::SYNC_HARD;
				const std::span<const Pack<f32, 4>> packed_signal{signal_packed};
				in.signal = {packed_signal, packed_signal};
				if (sync_from_master) { in.master = {std::span<const U32Pack<4>>{master_packed}, {}}; }
				packed.render(out, phase, in);
				for (std::size_t l = 0; l < 4; ++l) {
					const std::vector<f32> scalar = sync_from_master ? render(setups[l], kN, signal[l], master[l])
					                                                 : render(setups[l], kN, signal[l]);
					for (std::size_t i = 0; i < kN; ++i) { expect(out[i].get(l)).to_equal(scalar[i]); }
				}
			}
		}
	});
	it("pins every mode's output by digest", _ {
		const auto got = pinned_digests();
		if (std::getenv("WARP_OSC_PRINT") != nullptr) {
			for (const auto& [name, d] : got) { std::printf("    {\"%s\", 0x%08xU},\n", name.c_str(), d); }
		}
		expect(got.size()).to_equal(warp_records::kOscDigests.size());
		for (std::size_t i = 0; i < got.size() && i < warp_records::kOscDigests.size(); ++i) {
			expect(got[i].first).to_equal(std::string{warp_records::kOscDigests[i].name});
			expect(got[i].second).to_equal(warp_records::kOscDigests[i].digest);
		}
	});
	it("renders a read warp at wet 0 as its silent modulator", _ {
		const std::vector<f32> signal = sine(0.0031, 512);
		const std::vector<f32> none(512, 0.f);
		Setup s{.rate = warp::Rate::X2, .modes = {warp::Mode::FM_PHASE, warp::Mode::OFF},
		        .osc = {.frequency = 0.013f}, .slots = {warp::SlotSettings{.depth = 0.6f, .wet = 0.f}, {}}};
		expect(render(s, 512, signal) == render(s, 512, none)).to_equal(true);
	});
	it("renders an output warp at wet 0 as no warp, and at wet 0.5 halfway", _ {
		const std::vector<f32> signal = sine(0.0031, 512);
		const warp::OscSettings osc{.frequency = 0.013f};
		const auto ring = [&](f32 wet) {
			return render({.modes = {warp::Mode::RING, warp::Mode::OFF}, .osc = osc,
			               .slots = {warp::SlotSettings{.depth = 0.6f, .wet = wet}, {}}}, 512, signal);
		};
		expect(ring(0.f) == render({.osc = osc}, 512)).to_equal(true);
		const std::vector<f32> dry = ring(0.f);
		const std::vector<f32> wet = ring(1.f);
		const std::vector<f32> half = ring(0.5f);
		std::size_t off = 0;
		for (std::size_t i = 0; i < 512; ++i) {
			if (half[i] != dry[i] + ((wet[i] - dry[i]) * 0.5f)) { ++off; }
		}
		expect(off).to_equal(std::size_t{0});
	});
	it("renders a phasor warp at wet 0 as its dry phasor", _ {
		const std::vector<f32> signal = sine(0.0031, 512);
		const std::vector<f32> none(512, 0.f);
		const auto fm = [&](f32 wet, const std::vector<f32>& sig) {
			return render({.rate = warp::Rate::X2, .modes = {warp::Mode::FM_LINEAR, warp::Mode::OFF},
			               .osc = {.frequency = 0.013f}, .slots = {warp::SlotSettings{.depth = 0.6f, .wet = wet}, {}}},
			              512, sig);
		};
		expect(fm(0.f, signal) == fm(1.f, none)).to_equal(true);
	});
	it("gives SUPER's copies Szabo's increments and gains, normalised to one copy's power", _ {
		const warp::OscModes modes{.slot = {warp::Mode::SUPER, warp::Mode::OFF}};
		const warp::OscBlockT<f32> b = warp::osc_block(modes, {.frequency = 0.01f}, {{{.depth = 0.5f}, {}}});
		expect(warp::super_increment(b, 0)).to_equal(b.inc);
		const double detune = 0.3 * 0.3; // spread 0.6 · 0.5, squared
		double power = 0.0;
		for (std::size_t k = 0; k < warp::kSuperCopies; ++k) {
			const double ratio = static_cast<double>(warp::super_increment(b, k)) / static_cast<double>(b.inc);
			// The offset is worked out to 2^-24 of a cycle, as linear FM's is.
			expect(ratio).to_be_within(1e-5).of(1.0 + (static_cast<double>(supersaw::kDetuneOffsets[k]) * detune));
			const auto g = static_cast<double>(warp::super_gain(b, k));
			power += g * g;
		}
		expect(power).to_be_within(1e-5).of(1.0);
		expect(warp::super_gain(b, 1)).to_be_greater_than(0.f);
	});
	it("reads SUPER's copies from the band of the widest copy", _ {
		const f32 spread = supersaw::kMaxSpread * 1.f;
		const f32 rate = 1.f + (0.11002313f * (spread * spread));
		// A pitch just below a band boundary, so the widest copy's band is not the centre's.
		f32 f = 0.01f;
		while (saw_band_for(f) == saw_band_for(f * rate)) { f = f * 1.01f; }
		const warp::OscModes modes{.slot = {warp::Mode::SUPER, warp::Mode::OFF}};
		const warp::OscBlockT<f32> b = warp::osc_block(modes, {.frequency = f}, {{{.depth = 1.f}, {}}});
		expect(b.band).to_equal(static_cast<uint32_t>(band_offset(saw_band_for(f * rate))));
		const warp::OscBlockT<f32> p = warp::osc_block(warp::OscModes{}, {.frequency = f}, {});
		expect(b.band).not_().to_equal(p.band);
	});
	it("gives SUPER at wet 0 or one copy the plain oscillator's block values", _ {
		const warp::OscBlockT<f32> p = warp::osc_block(warp::OscModes{}, {.frequency = 0.02f}, {});
		const warp::OscModes modes{.slot = {warp::Mode::SUPER, warp::Mode::OFF}};
		const warp::OscBlockT<f32> dry =
		    warp::osc_block(modes, {.frequency = 0.02f}, {{{.depth = 1.f, .wet = 0.f}, {}}});
		expect(dry.band).to_equal(p.band);
		expect(warp::super_gain(dry, 0)).to_equal(1.f);
		for (std::size_t k = 1; k < warp::kSuperCopies; ++k) { expect(warp::super_gain(dry, k)).to_equal(0.f); }
		warp::OscModes one = modes;
		one.super_count = 1;
		const warp::OscBlockT<f32> single = warp::osc_block(one, {.frequency = 0.02f}, {{{.depth = 1.f}, {}}});
		expect(single.band).to_equal(p.band);
		expect(warp::super_gain(single, 0)).to_equal(1.f);
	});
	it("starts SUPER's side phasors a golden ratio of a cycle apart", _ {
		const warp::OscStateT<f32> st{};
		for (std::size_t i = 0; i + 1 < warp::kSuperCopies; ++i) {
			expect(st.super_phase[i]).to_equal(supersaw::side_phase(0, i));
			expect(st.super_dry_phase[i]).to_equal(supersaw::side_phase(0, i));
		}
	});
	it("renders SUPER at one copy or wet 0 as the plain oscillator, in every shape beside every mode", _ {
		const std::vector<f32> signal = sine(0.0031, 512);
		const std::vector<uint32_t> master = master_phasor(512);
		for (warp::Shape sh : kShapes) {
			for (warp::Mode other : kBesideSuper) {
				for (f32 other_wet : {1.f, 0.5f}) {
					const Setup s{.shape = sh, .rate = warp::Rate::X2, .modes = {warp::Mode::SUPER, other},
					              .osc = {.frequency = 0.013f, .pulse_width = 0.3f},
					              .slots = {{{.depth = 0.7f}, {.depth = 0.6f, .ratio = 3.f, .wet = other_wet}}}};
					const std::vector<f32> plain = render(plain_of(s), 512, signal, master);
					Setup one = s;
					one.super_count = 1;
					expect(render(one, 512, signal, master) == plain).to_equal(true);
					Setup dry = s;
					dry.slots[0].wet = 0.f;
					expect(render(dry, 512, signal, master) == plain).to_equal(true);
				}
			}
		}
	});
	it("renders SUPER as its copies rendered alone and summed, bit for bit", _ {
		const std::vector<f32> signal = sine(0.0031, 512);
		const std::vector<uint32_t> master = master_phasor(512);
		for (warp::Shape sh : kShapes) {
			for (warp::Mode other : kBesideSuper) {
				if (warp::is_output_warp(other)) { continue; }
				for (f32 other_wet : {1.f, 0.5f}) {
					for (std::size_t count : {std::size_t{3}, std::size_t{4}, std::size_t{5}, warp::kSuperCopies}) {
						const Setup s{.shape = sh, .rate = warp::Rate::X2, .modes = {warp::Mode::SUPER, other},
						              .super_count = count, .osc = {.frequency = 0.013f, .pulse_width = 0.3f},
						              .slots = {{{.depth = 0.7f, .wet = 0.8f},
						                         {.depth = 0.6f, .ratio = 3.f, .wet = other_wet}}}};
						const std::vector<f32> got = render(s, 512, signal, master);
						const std::vector<f32> want = super_reference(s, 512, signal, master);
						for (std::size_t i = 0; i < 512; ++i) { expect(got[i]).to_equal(want[i]); }
					}
				}
			}
		}
	});
	it("runs an output warp beside SUPER once, on the copies' sum", _ {
		const std::vector<f32> signal = sine(0.0031, 512);
		for (warp::Mode other : {warp::Mode::RING, warp::Mode::AM, warp::Mode::FOLD, warp::Mode::DRIVE}) {
			const Setup s{.rate = warp::Rate::X2, .modes = {warp::Mode::SUPER, other},
			              .osc = {.frequency = 0.013f}, .slots = {{{.depth = 0.7f}, {.depth = 0.6f}}}};
			Setup alone = s;
			alone.modes[1] = warp::Mode::OFF;
			const std::vector<f32> sum = render(alone, 512, signal);
			const std::vector<f32> got = render(s, 512, signal);
			for (std::size_t i = 0; i < 512; ++i) { expect(got[i]).to_equal(output_warp(s, 1, sum[i], signal[i])); }
		}
	});
	it("runs every lane of SUPER as the scalar stage, bit for bit", _ {
		constexpr std::size_t kN = 256;
		for (warp::Mode other : kBesideSuper) {
			warp::Osc<Pack<f32, 4>> packed;
			packed.set_shape(warp::Shape::PULSE);
			packed.set_rate(warp::Rate::X2);
			packed.set_slot(0, warp::Mode::SUPER);
			packed.set_slot(1, other);
			packed.set_super_count(5);
			std::vector<Pack<f32, 4>> signal_packed(kN);
			std::array<std::vector<f32>, 4> signal;
			std::array<Setup, 4> setups;
			for (std::size_t l = 0; l < 4; ++l) {
				const auto lane = static_cast<f32>(l + 1);
				setups[l] = {.shape = warp::Shape::PULSE, .rate = warp::Rate::X2,
				             .modes = {warp::Mode::SUPER, other}, .super_count = 5,
				             .osc = {.frequency = 0.01f * lane, .pulse_width = 0.3f},
				             .slots = {{{.depth = 0.2f * lane, .wet = 0.2f * lane}, {.depth = 0.5f, .wet = 0.2f * lane}}}};
				packed.configure(l, setups[l].osc, setups[l].slots);
				signal[l] = sine(0.003 * static_cast<double>(l + 1), kN);
				for (std::size_t i = 0; i < kN; ++i) { signal_packed[i].set(l, signal[l][i]); }
			}
			packed.reset();
			std::vector<Pack<f32, 4>> out(kN);
			std::vector<U32Pack<4>> phase(kN);
			std::vector<U32Pack<4>> dry(kN);
			warp::Inputs<Pack<f32, 4>> in;
			const std::span<const Pack<f32, 4>> packed_signal{signal_packed};
			in.signal = {packed_signal, packed_signal};
			packed.render(out, phase, in, dry);
			for (std::size_t l = 0; l < 4; ++l) {
				const std::vector<f32> scalar = render(setups[l], kN, signal[l]);
				for (std::size_t i = 0; i < kN; ++i) { expect(out[i].get(l)).to_equal(scalar[i]); }
			}
		}
	});
	it("renders SUPER beside feedback at one copy as the plain feedback oscillator", _ {
		const Setup s{.rate = warp::Rate::X2, .modes = {warp::Mode::SUPER, warp::Mode::FM_PHASE}, .feedback1 = true,
		              .super_count = 1, .osc = {.frequency = 0.013f}, .slots = {{{.depth = 0.7f}, {.depth = 0.4f}}}};
		expect(render(s, 512) == render(plain_of(s), 512)).to_equal(true);
	});
	it("keeps SUPER with full-depth feedback finite and bounded for a second", _ {
		const std::vector<f32> y = render({.modes = {warp::Mode::SUPER, warp::Mode::FM_PHASE}, .feedback1 = true,
		                                   .osc = {.frequency = 0.005f}, .slots = {{{.depth = 1.f}, {.depth = 1.f}}}},
		                                  44100);
		for (f32 v : y) {
			expect(std::isfinite(v)).to_be_true();
			expect(std::abs(v)).to_be_less_than(3.f);
		}
	});
	it("runs every lane of SUPER beside feedback as the scalar stage, bit for bit", _ {
		constexpr std::size_t kN = 256;
		warp::Osc<Pack<f32, 4>> packed;
		packed.set_rate(warp::Rate::X2);
		packed.set_slot(0, warp::Mode::SUPER);
		packed.set_slot(1, warp::Mode::FM_PHASE, true);
		std::array<Setup, 4> setups;
		for (std::size_t l = 0; l < 4; ++l) {
			const auto lane = static_cast<f32>(l + 1);
			setups[l] = {.rate = warp::Rate::X2, .modes = {warp::Mode::SUPER, warp::Mode::FM_PHASE}, .feedback1 = true,
			             .osc = {.frequency = 0.01f * lane},
			             .slots = {{{.depth = 0.2f * lane}, {.depth = 0.1f * lane, .wet = 0.2f * lane}}}};
			packed.configure(l, setups[l].osc, setups[l].slots);
		}
		packed.reset();
		std::vector<Pack<f32, 4>> out(kN);
		std::vector<U32Pack<4>> phase(kN);
		packed.render(out, phase, warp::Inputs<Pack<f32, 4>>{});
		for (std::size_t l = 0; l < 4; ++l) {
			const std::vector<f32> scalar = render(setups[l], kN);
			for (std::size_t i = 0; i < kN; ++i) { expect(out[i].get(l)).to_equal(scalar[i]); }
		}
	});
	context("wavetable", _ {
		const wavetable::View& t = table64();
		const auto wt = [&](f32 position, f32 frequency = 0.01f) {
			return Setup{.shape = warp::Shape::WAVETABLE, .osc = {.frequency = frequency, .position = position},
			             .table = &t};
		};
		const auto band_of = [](const Setup& s) {
			const warp::OscModes m{.shape = s.shape, .rate = s.rate, .slot = s.modes, .table = s.table};
			return warp::osc_block(m, s.osc, s.slots);
		};
		const auto reference = [&](const Setup& s, uint32_t phase, f32 y) {
			const warp::OscBlockT<f32> b = band_of(s);
			const auto* base = reinterpret_cast<const std::byte*>(t.samples);
			return wavetable::read_flat<f32>(base, b.band, b.band_bits, b.wt_row_bytes,
			                                 wavetable::stored_frames(t.frames), phase, y) * b.wt_gain;
		};
		it("reads a wavetable at the phase and the position", _ {
			const Setup s = wt(0.4f);
			const std::vector<f32> y = render(s, 64);
			const uint32_t inc = band_of(s).inc;
			for (std::size_t i = 0; i < y.size(); ++i) {
				expect(y[i]).to_equal(reference(s, static_cast<uint32_t>(i + 1) * inc, 0.4f));
			}
		});
		it("ramps the position across the block", _ {
			warp::Osc<f32> osc;
			osc.set_shape(warp::Shape::WAVETABLE);
			osc.set_table(&t);
			osc.configure(0, {.frequency = 0.01f, .position = 0.2f}, {});
			osc.reset();
			std::vector<f32> a(64);
			std::vector<f32> b(64);
			std::vector<uint32_t> phase(64);
			osc.render(a, phase, {});
			const uint32_t inc = band_of(wt(0.2f)).inc;
			for (std::size_t i = 0; i < 64; ++i) {
				expect(a[i]).to_equal(reference(wt(0.2f), static_cast<uint32_t>(i + 1) * inc, 0.2f));
			}
			osc.configure(0, {.frequency = 0.01f, .position = 0.6f}, {});
			osc.render(b, phase, {});
			f32 value = 0.2f;
			const f32 step = ramp_step(0.6f, 0.2f, ramp_inverse(64));
			for (std::size_t i = 0; i < 64; ++i) {
				const f32 y = ramp_next(value, step);
				expect(b[i]).to_equal(reference(wt(0.2f), static_cast<uint32_t>(i + 65) * inc, y));
			}
		});
		it("clamps the position", _ {
			const std::vector<f32> one = render(wt(1.f), 64);
			const std::vector<f32> zero = render(wt(0.f), 64);
			const std::vector<f32> over = render(wt(1.7f), 64);
			const std::vector<f32> under = render(wt(-0.3f), 64);
			const std::vector<f32> nan = render(wt(std::numeric_limits<f32>::quiet_NaN()), 64);
			for (std::size_t i = 0; i < 64; ++i) {
				expect(over[i]).to_equal(one[i]);
				expect(under[i]).to_equal(zero[i]);
				expect(nan[i]).to_equal(zero[i]);
			}
		});
		it("renders silence without a table", _ {
			const std::vector<f32> signal = sine(0.0031, 64);
			const std::vector<uint32_t> master = master_phasor(64);
			const std::array<warp::SlotSettings, 2> half{warp::SlotSettings{.depth = 0.6f, .wet = 0.5f},
			                                              warp::SlotSettings{.depth = 0.6f, .wet = 0.5f}};
			for (const auto& [mode, feedback] : std::array<std::pair<warp::Mode, bool>, 5>{
			         {{warp::Mode::OFF, false}, {warp::Mode::FM_PHASE, false}, {warp::Mode::FM_PHASE, true},
			          {warp::Mode::SYNC_HARD, false}, {warp::Mode::FM_LINEAR, false}}}) {
				Setup s = wt(0.5f);
				s.table = nullptr;
				s.modes = {mode, warp::Mode::OFF};
				s.feedback = feedback;
				s.slots = half;
				for (const f32 v : render(s, 64, signal, master)) { expect(v).to_equal(0.f); }
			}
		});
		it("chooses the saw's band", _ {
			for (const f32 f : {0.01f, 0.05f, 0.2f}) {
				for (const warp::Rate r : {warp::Rate::X1, warp::Rate::X2}) {
					Setup w = wt(0.5f, f);
					w.rate = r;
					w.modes = {warp::Mode::FM_PHASE, warp::Mode::OFF};
					w.slots = {warp::SlotSettings{.depth = 0.7f}, warp::SlotSettings{}};
					Setup saw = w;
					saw.shape = warp::Shape::SAW;
					saw.table = nullptr;
					expect(band_of(w).band_bits).to_equal(band_of(saw).band_bits);
				}
			}
		});
		it("reads the same position in the fused and dry reads", _ {
			warp::Osc<f32> plain;
			warp::Osc<f32> fused;
			warp::Osc<f32> dry;
			plain.set_shape(warp::Shape::WAVETABLE);
			fused.set_shape(warp::Shape::WAVETABLE);
			dry.set_shape(warp::Shape::WAVETABLE);
			fused.set_slot(0, warp::Mode::FM_PHASE, true);
			dry.set_slot(0, warp::Mode::FM_LINEAR);
			for (warp::Osc<f32>* o : {&plain, &fused, &dry}) { o->set_table(&t); }
			const std::array<warp::SlotSettings, 2> zero{warp::SlotSettings{.depth = 0.f, .wet = 0.f},
			                                             warp::SlotSettings{}};
			std::vector<f32> a(64);
			std::vector<f32> b(64);
			std::vector<f32> c(64);
			std::vector<uint32_t> phase(64);
			std::vector<uint32_t> dry_phase(64);
			const std::vector<f32> signal = sine(0.0031, 64);
			warp::Inputs<f32> in;
			in.signal = {signal, signal};
			for (const f32 pos : {0.1f, 0.9f, 0.3f}) {
				for (warp::Osc<f32>* o : {&plain, &fused, &dry}) { o->configure(0, {.frequency = 0.01f, .position = pos}, zero); }
				if (pos == 0.1f) { plain.reset(); fused.reset(); dry.reset(); }
				plain.render(a, phase, in);
				fused.render(b, phase, in);
				dry.render(c, phase, in, dry_phase);
				for (std::size_t i = 0; i < 64; ++i) {
					expect(b[i]).to_equal(a[i]);
					expect(c[i]).to_equal(a[i]);
				}
			}
		});
		it("renders each lane as one voice", _ {
			constexpr std::array<f32, 4> kPos{0.f, 0.33f, 0.8f, 1.f};
			constexpr std::array<f32, 4> kF{0.002f, 0.01f, 0.05f, 0.2f};
			warp::Osc<Pack<f32, 4>> packed;
			packed.set_shape(warp::Shape::WAVETABLE);
			packed.set_table(&t);
			std::array<warp::Osc<f32>, 4> mono{};
			for (std::size_t l = 0; l < 4; ++l) {
				mono[l].set_shape(warp::Shape::WAVETABLE);
				mono[l].set_table(&t);
			}
			std::vector<Pack<f32, 4>> out(64);
			std::vector<U32Pack<4>> phase(64);
			std::vector<f32> m(64);
			std::vector<uint32_t> mphase(64);
			for (int block = 0; block < 2; ++block) {
				for (std::size_t l = 0; l < 4; ++l) {
					const f32 pos = block == 0 ? kPos[l] : kPos[3 - l];
					packed.configure(l, {.frequency = kF[l], .position = pos}, {});
					mono[l].configure(0, {.frequency = kF[l], .position = pos}, {});
				}
				if (block == 0) {
					packed.reset();
					for (auto& o : mono) { o.reset(); }
				}
				packed.render(out, phase, {});
				for (std::size_t l = 0; l < 4; ++l) {
					mono[l].render(m, mphase, {});
					for (std::size_t i = 0; i < 64; ++i) { expect(out[i].get(l)).to_equal(m[i]); }
				}
			}
		});
		it("admits SUPER beside a wavetable (T5)", _ {
			expect(warp::modes_allowed({.shape = warp::Shape::WAVETABLE, .slot = {warp::Mode::SUPER, warp::Mode::OFF}}))
			    .to_be_true();
			expect(warp::modes_allowed({.shape = warp::Shape::WAVETABLE, .slot = {warp::Mode::FM_PHASE, warp::Mode::OFF}}))
			    .to_be_true();
		});
	});
	context("wavetable 2d", _ {
		const wavetable::View& t = table64();
		const auto w2 = [&](f32 angle, f32 position, f32 frequency = 0.01f) {
			return Setup{.shape = warp::Shape::WAVETABLE_2D,
			             .osc = {.frequency = frequency, .position = position, .angle = angle},
			             .table = &t};
		};
		const auto block_of = [](const Setup& s) {
			const warp::OscModes m{.shape = s.shape, .rate = s.rate, .slot = s.modes, .table = s.table};
			return warp::osc_block(m, s.osc, s.slots);
		};
		/// The undelayed, uncorrected rotated read at phase p (§1.2, in the loop's order).
		const auto rotated = [](const wavetable::View& view, const warp::OscBlockT<f32>& b, uint32_t p, f32 position) {
			const auto* base = reinterpret_cast<const std::byte*>(view.samples);
			return wavetable::read_flat<f32>(base, b.band, b.band_bits, b.wt_row_bytes,
			                                 wavetable::stored_frames(view.frames),
			                                 wavetable::rotated_x<f32>(p, b.rot_cos_minus_1),
			                                 wavetable::rotated_y<f32>(p, position, b.rot_sin))
			       * b.wt_gain;
		};
		/// Whether output sample k (delayed one) is beside a wrap: its read wrapped, or the next one did.
		const auto near_wrap = [](uint32_t inc, std::size_t k) {
			const auto phase = [&](std::size_t i) { return static_cast<uint32_t>(i + 1) * inc; };
			const auto wrapped = [&](std::size_t i) { return wavetable::wrap_kind(i == 0 ? 0U : phase(i - 1), phase(i)) != 0; };
			return (k >= 1 && wrapped(k - 1)) || wrapped(k);
		};
		it("reads the flat wavetable at θ = 0, one sample late", _ {
			for (const bool packed : {false, true}) {
				std::vector<f32> flat(128);
				std::vector<f32> rot(128);
				for (const bool two_d : {false, true}) {
					std::vector<f32>& y = two_d ? rot : flat;
					const warp::Shape sh = two_d ? warp::Shape::WAVETABLE_2D : warp::Shape::WAVETABLE;
					if (!packed) {
						warp::Osc<f32> osc;
						osc.set_shape(sh);
						osc.set_table(&t);
						osc.configure(0, {.frequency = 0.01f, .position = 0.4f}, {});
						osc.reset();
						std::vector<uint32_t> phase(64);
						osc.render(std::span{y}.first(64), phase, {});
						osc.configure(0, {.frequency = 0.01f, .position = 0.7f}, {});
						osc.render(std::span{y}.subspan(64), phase, {});
					}
					else {
						warp::Osc<Pack<f32, 4>> osc;
						osc.set_shape(sh);
						osc.set_table(&t);
						for (std::size_t l = 0; l < 4; ++l) { osc.configure(l, {.frequency = 0.01f, .position = 0.4f}, {}); }
						osc.reset();
						std::vector<Pack<f32, 4>> out(64);
						std::vector<U32Pack<4>> phase(64);
						osc.render(out, phase, {});
						for (std::size_t i = 0; i < 64; ++i) { y[i] = out[i].get(2); }
						for (std::size_t l = 0; l < 4; ++l) { osc.configure(l, {.frequency = 0.01f, .position = 0.7f}, {}); }
						osc.render(out, phase, {});
						for (std::size_t i = 0; i < 64; ++i) { y[64 + i] = out[i].get(2); }
					}
				}
				expect(rot[0]).to_equal(0.f);
				for (std::size_t k = 1; k < 128; ++k) { expect(rot[k]).to_equal(flat[k - 1]); }
			}
		});
		it("reads the flat wavetable at θ = 0 under a dry blend and under feedback, one sample late", _ {
			const std::vector<f32> signal = sine(0.0031, 256);
			for (const bool feedback : {false, true}) {
				Setup flat{.shape = warp::Shape::WAVETABLE,
				           .modes = {feedback ? warp::Mode::FM_PHASE : warp::Mode::FM_LINEAR, warp::Mode::OFF},
				           .feedback = feedback,
				           .osc = {.frequency = 0.031f, .position = 0.4f},
				           .slots = {warp::SlotSettings{.depth = 0.6f, .wet = feedback ? 1.f : 0.5f},
				                     warp::SlotSettings{}},
				           .table = &t};
				Setup rot = flat;
				rot.shape = warp::Shape::WAVETABLE_2D;
				const std::vector<f32> a = render(flat, 256, signal);
				const std::vector<f32> b = render(rot, 256, signal);
				expect(b[0]).to_equal(0.f);
				for (std::size_t k = 1; k < 256; ++k) { expect(b[k]).to_equal(a[k - 1]); }
			}
		});
		it("reads the rotated line away from the wrap", _ {
			for (const f32 angle : {20.f, 45.f, 90.f, -45.f}) {
				for (const f32 position : {0.3f, 0.95f}) {
					const Setup s = w2(angle, position, 0.013f);
					const warp::OscBlockT<f32> b = block_of(s);
					const std::vector<f32> y = render(s, 256);
					for (std::size_t k = 1; k < y.size(); ++k) {
						if (near_wrap(b.inc, k)) { continue; }
						expect(y[k]).to_equal(rotated(t, b, static_cast<uint32_t>(k) * b.inc, position));
					}
				}
			}
		});
		it("corrects the wrap's step with a polyBLEP", _ {
			static const wavetable_tables::Table ramp = wavetable_tables::ramp_frames(64);
			Setup s = w2(90.f, 0.5f, 0.01f);
			s.table = &ramp.view;
			const warp::OscBlockT<f32> b = block_of(s);
			const std::vector<f32> y = render(s, 512);
			constexpr double kScale = 0.9 * 32767.0 / 32768.0;
			std::vector<double> ref(512);
			for (std::size_t i = 0; i < ref.size(); ++i) {
				ref[i] = kScale * static_cast<double>(to_unit(static_cast<uint32_t>(i + 1) * b.inc));
			}
			for (std::size_t i = 1; i < ref.size(); ++i) {
				const uint32_t prev = static_cast<uint32_t>(i) * b.inc;
				const uint32_t now = static_cast<uint32_t>(i + 1) * b.inc;
				if (wavetable::wrap_kind(prev, now) != 0) {
					const f32 tau = wavetable::wrap_tau(prev, now);
					ref[i] += -kScale * static_cast<double>(next_blep(tau));
					ref[i - 1] += -kScale * static_cast<double>(this_blep(tau));
				}
			}
			// 1e-4: the table's frames are int16 (rounding alone is about 1.4e-5 a frame, 0.9·32767/32768 the scale), and
			// the reference is the analytic saw, not the table's read.
			for (std::size_t k = 1; k < y.size(); ++k) {
				expect(static_cast<double>(y[k])).to_be_within(1e-4).of(ref[k - 1]);
			}
		});
		it("lands a wrap on a call's first sample", _ {
			const Setup s = w2(45.f, 0.3f, 0.031f);
			const std::vector<f32> whole = render(s, 256);
			for (const std::size_t chunk : {std::size_t{1}, std::size_t{7}, std::size_t{64}}) {
				warp::Osc<f32> osc;
				osc.set_shape(s.shape);
				osc.set_table(s.table);
				osc.configure(0, s.osc, s.slots);
				osc.reset();
				std::vector<f32> y(256);
				std::vector<uint32_t> phase(256);
				for (std::size_t at = 0; at < 256; at += chunk) {
					const std::size_t n = std::min(chunk, std::size_t{256} - at);
					osc.render(std::span{y}.subspan(at, n), std::span{phase}.first(n), {});
				}
				for (std::size_t k = 0; k < 256; ++k) { expect(y[k]).to_equal(whole[k]); }
			}
		});
		it("clamps the angle", _ {
			const std::vector<f32> a90 = render(w2(90.f, 0.4f), 128);
			const std::vector<f32> a120 = render(w2(120.f, 0.4f), 128);
			const std::vector<f32> a0 = render(w2(0.f, 0.4f), 128);
			const std::vector<f32> nan = render(w2(std::numeric_limits<f32>::quiet_NaN(), 0.4f), 128);
			for (std::size_t k = 0; k < 128; ++k) {
				expect(a120[k]).to_equal(a90[k]);
				expect(nan[k]).to_equal(a0[k]);
			}
		});
		it("widens the band by |cos θ| + |sin θ|", _ {
			const warp::OscBlockT<f32> b = block_of(w2(45.f, 0.5f, 0.05f));
			const f32 c = sine_unit(0.125f + 0.25f);
			const f32 sn = sine_unit(0.125f);
			expect(b.band_bits).to_equal(band_bits(saw_band_for(0.05f * (std::fabs(c) + std::fabs(sn)))));
		});
		it("renders each lane as one voice", _ {
			constexpr std::array<f32, 4> kAngle{0.f, 20.f, -45.f, 90.f};
			constexpr std::array<f32, 4> kPos{0.1f, 0.5f, 0.8f, 1.f};
			constexpr std::array<f32, 4> kF{0.002f, 0.013f, 0.05f, 0.2f};
			warp::Osc<Pack<f32, 4>> packed;
			packed.set_shape(warp::Shape::WAVETABLE_2D);
			packed.set_table(&t);
			std::array<warp::Osc<f32>, 4> mono{};
			for (auto& o : mono) { o.set_shape(warp::Shape::WAVETABLE_2D); o.set_table(&t); }
			std::vector<Pack<f32, 4>> out(64);
			std::vector<U32Pack<4>> phase(64);
			std::vector<f32> m(64);
			std::vector<uint32_t> mphase(64);
			for (int block = 0; block < 2; ++block) {
				for (std::size_t l = 0; l < 4; ++l) {
					const warp::OscSettings o{.frequency = kF[l], .position = block == 0 ? kPos[l] : kPos[3 - l],
					                          .angle = kAngle[l]};
					packed.configure(l, o, {});
					mono[l].configure(0, o, {});
				}
				if (block == 0) { packed.reset(); for (auto& o : mono) { o.reset(); } }
				packed.render(out, phase, {});
				for (std::size_t l = 0; l < 4; ++l) {
					mono[l].render(m, mphase, {});
					for (std::size_t i = 0; i < 64; ++i) { expect(out[i].get(l)).to_equal(m[i]); }
				}
			}
		});
		it("corrects the first 16 wraps of each 64-sample span and leaves the rest", _ {
			static const wavetable_tables::Table ramp = wavetable_tables::ramp_frames(64);
			Setup s = w2(90.f, 0.5f, 0.45f); // about 29 wraps a span
			s.table = &ramp.view;
			const warp::OscBlockT<f32> b = block_of(s);
			const std::vector<f32> y = render(s, 256);
			constexpr double kScale = 0.9 * 32767.0 / 32768.0;
			std::vector<double> ref(256);
			for (std::size_t i = 0; i < ref.size(); ++i) {
				ref[i] = kScale * static_cast<double>(to_unit(static_cast<uint32_t>(i + 1) * b.inc));
			}
			std::array<std::size_t, 4> kept{};
			for (std::size_t i = 1; i < ref.size(); ++i) {
				const uint32_t prev = static_cast<uint32_t>(i) * b.inc;
				const uint32_t now = static_cast<uint32_t>(i + 1) * b.inc;
				if (wavetable::wrap_kind(prev, now) != 0 && kept[i / 64]++ < 16) {
					const f32 tau = wavetable::wrap_tau(prev, now);
					ref[i] += -kScale * static_cast<double>(next_blep(tau));
					ref[i - 1] += -kScale * static_cast<double>(this_blep(tau));
				}
			}
			expect(kept[1]).to_be_greater_than(std::size_t{16});
			for (std::size_t k = 1; k < y.size(); ++k) {
				expect(static_cast<double>(y[k])).to_be_within(1e-4).of(ref[k - 1]);
			}
		});
		it("forgets a dry read's last phase not while it is unheard", _ {
			// FM linear at wet 0.5, then 1 for a block (no dry read), then 0.5: the third block equals that of an
			// oscillator at 0.5 throughout from its second sample, the third block's first read (its first sample is
			// the second block's last, which differs).
			const std::vector<f32> signal = sine(0.0031, 64);
			const auto run = [&](f32 middle_wet) {
				warp::Osc<f32> osc;
				osc.set_shape(warp::Shape::WAVETABLE_2D);
				osc.set_slot(0, warp::Mode::FM_LINEAR);
				osc.set_table(&t);
				std::vector<f32> y(64);
				std::vector<uint32_t> phase(64);
				std::vector<uint32_t> dry(64);
				warp::Inputs<f32> in;
				in.signal = {signal, signal};
				for (int block = 0; block < 3; ++block) {
					const f32 wet = block == 1 ? middle_wet : 0.5f;
					// Depth 0: the dry phasor is (i + 1)·inc, and at 0.078 the step from the first block's last dry
					// phase to the third block's first crosses the boundary, a wrap a stale phase would invent.
					osc.configure(0, {.frequency = 0.078f, .position = 0.4f, .angle = 45.f},
					              {warp::SlotSettings{.depth = 0.f, .wet = wet}, warp::SlotSettings{}});
					if (block == 0) { osc.reset(); }
					osc.render(y, phase, in, dry);
				}
				return y;
			};
			const std::vector<f32> a = run(0.5f);
			const std::vector<f32> b = run(1.f);
			for (std::size_t k = 1; k < 64; ++k) { expect(b[k]).to_equal(a[k]); }
		});
		it("starts a switched-in 2D read from the running phase", _ {
			// Flat for one block, then 2D, against 2D throughout; a wrap falls on the second block's first sample.
			const f32 f = 1.f / 64.5f;
			const auto run = [&](bool switched) {
				warp::Osc<f32> osc;
				osc.set_shape(switched ? warp::Shape::WAVETABLE : warp::Shape::WAVETABLE_2D);
				osc.set_table(&t);
				osc.configure(0, {.frequency = f, .position = 0.4f, .angle = 45.f}, {});
				osc.reset();
				std::vector<f32> y(64);
				std::vector<uint32_t> phase(64);
				osc.render(y, phase, {});
				osc.set_shape(warp::Shape::WAVETABLE_2D);
				osc.configure(0, {.frequency = f, .position = 0.4f, .angle = 45.f}, {});
				osc.render(y, phase, {});
				return y;
			};
			const std::vector<f32> a = run(false);
			const std::vector<f32> b = run(true);
			// From the second block's first read (its first sample is the held one, which differs).
			for (std::size_t k = 1; k < 64; ++k) { expect(b[k]).to_equal(a[k]); }
		});
		it("continues the phasor, and writes it, when a slot turns off", _ {
			// A block under PM (its read phase is not the phasor), then slotless: the phase written is the phasor
			// stepping on from where the first block left it, as the phasor pass would write it (a master's sync source).
			warp::Osc<f32> osc;
			osc.set_shape(warp::Shape::WAVETABLE_2D);
			osc.set_slot(0, warp::Mode::FM_PHASE);
			osc.set_table(&t);
			const std::array<warp::SlotSettings, 2> pm{warp::SlotSettings{.depth = 0.6f}, warp::SlotSettings{}};
			osc.configure(0, {.frequency = 0.013f, .position = 0.4f, .angle = 45.f}, pm);
			osc.reset();
			const std::vector<f32> signal = sine(0.0031, 64);
			warp::Inputs<f32> in;
			in.signal = {signal, signal};
			std::vector<f32> y(64);
			std::vector<uint32_t> phase(64, 0xDEADBEEFU);
			osc.render(y, phase, in);
			osc.set_slot(0, warp::Mode::OFF);
			osc.configure(0, {.frequency = 0.013f, .position = 0.4f, .angle = 45.f}, {});
			std::ranges::fill(phase, 0xDEADBEEFU);
			osc.render(y, phase, {});
			const uint32_t inc = block_of(w2(45.f, 0.4f, 0.013f)).inc;
			for (std::size_t i = 0; i < 64; ++i) { expect(phase[i]).to_equal(static_cast<uint32_t>(65 + i) * inc); }
		});
		it("mirrors a steep read at an edge", _ {
			// Position 0.95 at 60°: y passes 1 on part of each cycle. Away from the wraps each sample equals the read at
			// y reflected by a mirror written out here (2 − y above 1), so a clamp in its place would fail.
			const Setup s = w2(60.f, 0.95f, 0.013f);
			const warp::OscBlockT<f32> b = block_of(s);
			const std::vector<f32> y = render(s, 512);
			const auto* base = reinterpret_cast<const std::byte*>(t.samples);
			std::size_t reflected = 0;
			for (std::size_t k = 1; k < y.size(); ++k) {
				if (near_wrap(b.inc, k)) { continue; }
				const uint32_t p = static_cast<uint32_t>(k) * b.inc;
				const f32 raw = 0.95f + ((to_unit(p) - 0.5f) * b.rot_sin);
				const f32 mirrored = raw > 1.f ? 2.f - raw : raw;
				reflected += raw > 1.f ? 1 : 0;
				const f32 want = wavetable::read_flat<f32>(base, b.band, b.band_bits, b.wt_row_bytes,
				                                           wavetable::stored_frames(t.frames),
				                                           wavetable::rotated_x<f32>(p, b.rot_cos_minus_1), mirrored)
				                 * b.wt_gain;
				expect(y[k]).to_equal(want);
			}
			expect(reflected).to_be_greater_than(std::size_t{50});
		});
		it("renders silence for SUPER beside feedback on a 2D wavetable, which the oscillator refuses", _ {
			const warp::OscModes m{.shape = warp::Shape::WAVETABLE_2D,
			                       .slot = {warp::Mode::SUPER, warp::Mode::FM_PHASE},
			                       .feedback_slot = 1,
			                       .table = &t};
			const warp::OscBlockT<f32> b = warp::osc_block(m, {.frequency = 0.01f, .position = 0.5f}, {});
			warp::OscStateT<f32> st{};
			std::vector<f32> y(64, 1.f);
			std::vector<uint32_t> phase(64);
			std::vector<uint32_t> dry(64);
			warp::render_osc(m, b, st, std::span<f32>{y}, std::span<uint32_t>{phase}, {}, std::span<uint32_t>{dry});
			for (const f32 v : y) { expect(v).to_equal(0.f); }
		});
		it("renders silence without a table, and refuses SUPER", _ {
			Setup s = w2(45.f, 0.5f);
			s.table = nullptr;
			for (const f32 v : render(s, 64)) { expect(v).to_equal(0.f); }
			expect(warp::modes_allowed({.shape = warp::Shape::WAVETABLE_2D,
			                            .slot = {warp::Mode::SUPER, warp::Mode::FM_PHASE},
			                            .feedback_slot = 1}))
			    .to_be_false();
			expect(warp::modes_allowed({.shape = warp::Shape::WAVETABLE_2D, .slot = {warp::Mode::SUPER, warp::Mode::OFF}}))
			    .to_be_true();
		});
	});
	context("scan", _ {
		const wavetable::View& t = table64();
		const auto* base = reinterpret_cast<const std::byte*>(t.samples);
		const std::vector<f32> signal = sine(0.0031, 512);
		const auto with_scan = [&](warp::Shape shape, f32 position, f32 depth, f32 wet = 1.f, f32 angle = 0.f) {
			return Setup{.shape = shape,
			             .modes = {warp::Mode::SCAN, warp::Mode::OFF},
			             .osc = {.frequency = 0.013f, .position = position, .angle = angle},
			             .slots = {warp::SlotSettings{.depth = depth, .wet = wet}, warp::SlotSettings{}},
			             .table = &t};
		};
		const auto block_of = [](const Setup& s) {
			const warp::OscModes m{.shape = s.shape, .rate = s.rate, .slot = s.modes, .table = s.table};
			return warp::osc_block(m, s.osc, s.slots);
		};
		const auto near_wrap = [](uint32_t inc, std::size_t k) {
			const auto phase = [&](std::size_t i) { return static_cast<uint32_t>(i + 1) * inc; };
			const auto wrapped = [&](std::size_t i) { return wavetable::wrap_kind(i == 0 ? 0U : phase(i - 1), phase(i)) != 0; };
			return (k >= 1 && wrapped(k - 1)) || wrapped(k);
		};
		it("scans at depth 0 as no scan", _ {
			for (const warp::Shape sh : {warp::Shape::WAVETABLE, warp::Shape::WAVETABLE_2D}) {
				Setup a = with_scan(sh, 0.4f, 0.f, 1.f, 45.f);
				Setup b = a;
				b.modes = {warp::Mode::OFF, warp::Mode::OFF};
				const std::vector<f32> ya = render(a, 256, signal);
				const std::vector<f32> yb = render(b, 256, signal);
				for (std::size_t k = 0; k < 256; ++k) { expect(ya[k]).to_equal(yb[k]); }
				expect(block_of(a).band_bits).to_equal(block_of(b).band_bits);
			}
		});
		it("offsets the frame position by signal · depth · ½ · wet", _ {
			for (const f32 wet : {1.f, 0.5f}) {
				const Setup s = with_scan(warp::Shape::WAVETABLE, 0.5f, 0.6f, wet);
				const warp::OscBlockT<f32> b = block_of(s);
				const std::vector<f32> y = render(s, 256, signal);
				for (std::size_t i = 0; i < y.size(); ++i) {
					const f32 pos = std::clamp(0.5f + (signal[i] * (0.6f * 0.5f * wet)), 0.f, 1.f);
					const f32 want = wavetable::read_flat<f32>(base, b.band, b.band_bits, b.wt_row_bytes,
					                                           wavetable::stored_frames(t.frames),
					                                           static_cast<uint32_t>(i + 1) * b.inc, pos)
					                 * b.wt_gain;
					expect(y[i]).to_equal(want);
				}
			}
		});
		it("clamps a flat scan and mirrors a 2D one at the edge", _ {
			{
				const Setup s = with_scan(warp::Shape::WAVETABLE, 0.95f, 1.f);
				const warp::OscBlockT<f32> b = block_of(s);
				const std::vector<f32> y = render(s, 256, signal);
				for (std::size_t i = 0; i < y.size(); ++i) {
					const f32 pos = std::clamp(0.95f + (signal[i] * (1.f * 0.5f * 1.f)), 0.f, 1.f);
					const f32 want = wavetable::read_flat<f32>(base, b.band, b.band_bits, b.wt_row_bytes,
					                                           wavetable::stored_frames(t.frames),
					                                           static_cast<uint32_t>(i + 1) * b.inc, pos)
					                 * b.wt_gain;
					expect(y[i]).to_equal(want);
				}
			}
			const Setup s = with_scan(warp::Shape::WAVETABLE_2D, 0.95f, 1.f, 1.f, 30.f);
			const warp::OscBlockT<f32> b = block_of(s);
			const std::vector<f32> y = render(s, 256, signal);
			for (std::size_t k = 1; k < y.size(); ++k) {
				if (near_wrap(b.inc, k)) { continue; }
				const uint32_t p = static_cast<uint32_t>(k) * b.inc;
				const f32 offset = signal[k - 1] * (1.f * 0.5f * 1.f);
				const f32 raw = (0.95f + offset) + ((to_unit(p) - 0.5f) * b.rot_sin);
				const f32 a = std::fabs(raw);
				const f32 mirrored = a > 1.f ? 2.f - a : a;
				const f32 want = wavetable::read_flat<f32>(base, b.band, b.band_bits, b.wt_row_bytes,
				                                           wavetable::stored_frames(t.frames),
				                                           wavetable::rotated_x<f32>(p, b.rot_cos_minus_1), mirrored)
				                 * b.wt_gain;
				expect(y[k]).to_equal(want);
			}
		});
		it("keeps a 2D scan inside the table past the mirror's reach", _ {
			// Two SCAN slots at depth 1 under a constant +1 (an offset of 1, past the single slot's ½): the shifted
			// position is held to [−½, 1.5] before the rotation, so the mirror's input stays in [−1, 2] and the read in
			// the table. Away from the wraps each sample equals that reference.
			const std::vector<f32> one(256, 1.f);
			Setup s = with_scan(warp::Shape::WAVETABLE_2D, 1.f, 1.f, 1.f, 90.f);
			s.modes = {warp::Mode::SCAN, warp::Mode::SCAN};
			s.slots = {warp::SlotSettings{.depth = 1.f}, warp::SlotSettings{.depth = 1.f}};
			const warp::OscBlockT<f32> b = block_of(s);
			const std::vector<f32> y = render(s, 256, one);
			for (std::size_t k = 1; k < y.size(); ++k) {
				if (near_wrap(b.inc, k)) { continue; }
				const uint32_t p = static_cast<uint32_t>(k) * b.inc;
				const f32 shifted = std::clamp(1.f + ((1.f * 0.5f) + (1.f * 0.5f)), -0.5f, 1.5f);
				const f32 want = wavetable::read_flat<f32>(base, b.band, b.band_bits, b.wt_row_bytes,
				                                           wavetable::stored_frames(t.frames),
				                                           wavetable::rotated_x<f32>(p, b.rot_cos_minus_1),
				                                           wavetable::rotated_y<f32>(p, shifted, b.rot_sin))
				                 * b.wt_gain;
				expect(y[k]).to_equal(want);
			}
		});
		it("reads the flat scan at θ = 0, one sample late, beside each slot kind", _ {
			struct Beside {
				warp::Mode mode;
				bool feedback;
				f32 wet;
			};
			for (const Beside other : {Beside{warp::Mode::OFF, false, 1.f}, Beside{warp::Mode::FM_LINEAR, false, 0.5f},
			                           Beside{warp::Mode::FM_PHASE, true, 1.f}, Beside{warp::Mode::PW_SQUEEZE, false, 1.f}}) {
				Setup flat = with_scan(warp::Shape::WAVETABLE, 0.5f, 0.8f);
				flat.modes[1] = other.mode;
				flat.feedback1 = other.feedback;
				flat.slots[1] = warp::SlotSettings{.depth = 0.3f, .wet = other.wet};
				Setup rot = flat;
				rot.shape = warp::Shape::WAVETABLE_2D;
				const std::vector<f32> a = render(flat, 256, signal);
				const std::vector<f32> b = render(rot, 256, signal);
				expect(b[0]).to_equal(0.f);
				for (std::size_t k = 1; k < 256; ++k) { expect(b[k]).to_equal(a[k - 1]); }
			}
		});
		it("scans the same whatever its slot", _ {
			for (const warp::Shape sh : {warp::Shape::WAVETABLE, warp::Shape::WAVETABLE_2D}) {
				Setup a = with_scan(sh, 0.4f, 0.6f, 1.f, 45.f);
				a.modes = {warp::Mode::SCAN, warp::Mode::FM_PHASE};
				a.slots = {warp::SlotSettings{.depth = 0.6f}, warp::SlotSettings{.depth = 0.4f}};
				Setup b = a;
				b.modes = {warp::Mode::FM_PHASE, warp::Mode::SCAN};
				b.slots = {warp::SlotSettings{.depth = 0.4f}, warp::SlotSettings{.depth = 0.6f}};
				const std::vector<f32> ya = render(a, 256, signal);
				const std::vector<f32> yb = render(b, 256, signal);
				for (std::size_t k = 0; k < 256; ++k) { expect(ya[k]).to_equal(yb[k]); }
			}
		});
		it("leaves other shapes alone", _ {
			for (const warp::Shape sh : {warp::Shape::SAW, warp::Shape::PULSE}) {
				Setup a{.shape = sh, .modes = {warp::Mode::SCAN, warp::Mode::OFF}, .osc = {.frequency = 0.013f},
				        .slots = {warp::SlotSettings{.depth = 0.9f}, warp::SlotSettings{}}};
				Setup b = a;
				b.modes = {warp::Mode::OFF, warp::Mode::OFF};
				const std::vector<f32> ya = render(a, 256, signal);
				const std::vector<f32> yb = render(b, 256, signal);
				for (std::size_t k = 0; k < 256; ++k) { expect(ya[k]).to_equal(yb[k]); }
			}
		});
		it("widens the wavetable band by 1 + depth", _ {
			Setup s = with_scan(warp::Shape::WAVETABLE, 0.5f, 0.7f);
			s.osc.frequency = 0.05f;
			expect(block_of(s).band_bits).to_equal(band_bits(saw_band_for(0.05f * 1.7f)));
		});
		it("scans each lane as one voice", _ {
			constexpr std::array<f32, 4> kDepth{0.f, 0.3f, 0.6f, 1.f};
			constexpr std::array<f32, 4> kWet{1.f, 0.5f, 1.f, 0.25f};
			constexpr std::array<f32, 4> kPos{0.1f, 0.5f, 0.8f, 1.f};
			constexpr std::array<f32, 4> kAngle{0.f, 20.f, -45.f, 90.f};
			const std::vector<f32> sig = sine(0.0031, 64);
			for (const warp::Shape sh : {warp::Shape::WAVETABLE, warp::Shape::WAVETABLE_2D}) {
				warp::Osc<Pack<f32, 4>> packed;
				packed.set_shape(sh);
				packed.set_slot(0, warp::Mode::SCAN);
				packed.set_table(&t);
				std::array<warp::Osc<f32>, 4> mono{};
				for (auto& o : mono) { o.set_shape(sh); o.set_slot(0, warp::Mode::SCAN); o.set_table(&t); }
				std::vector<Pack<f32, 4>> sigp(64);
				for (std::size_t i = 0; i < 64; ++i) { sigp[i] = Pack<f32, 4>{sig[i]}; }
				std::vector<Pack<f32, 4>> out(64);
				std::vector<U32Pack<4>> phase(64);
				std::vector<f32> m(64);
				std::vector<uint32_t> mphase(64);
				warp::Inputs<Pack<f32, 4>> inp;
				inp.signal = {std::span<const Pack<f32, 4>>{sigp}, std::span<const Pack<f32, 4>>{sigp}};
				warp::Inputs<f32> inm;
				inm.signal = {std::span<const f32>{sig}, std::span<const f32>{sig}};
				for (int block = 0; block < 2; ++block) {
					for (std::size_t l = 0; l < 4; ++l) {
						const warp::OscSettings o{.frequency = 0.013f * static_cast<f32>(l + 1),
						                          .position = block == 0 ? kPos[l] : kPos[3 - l], .angle = kAngle[l]};
						const std::array<warp::SlotSettings, 2> sl{warp::SlotSettings{.depth = kDepth[l], .wet = kWet[l]},
						                                            warp::SlotSettings{}};
						packed.configure(l, o, sl);
						mono[l].configure(0, o, sl);
					}
					if (block == 0) { packed.reset(); for (auto& o : mono) { o.reset(); } }
					packed.render(out, phase, inp);
					for (std::size_t l = 0; l < 4; ++l) {
						mono[l].render(m, mphase, inm);
						for (std::size_t i = 0; i < 64; ++i) { expect(out[i].get(l)).to_equal(m[i]); }
					}
				}
			}
		});
	});
	context("ramp window", _ {
		const wavetable::View& t = table64();
		/// One render of @p n render-rate samples, whole or in calls of @p chunk with the ramp window, from 0.2 to 0.7.
		const auto run = [&]<class V>(warp::Shape shape, warp::Rate rate, std::size_t chunk, std::size_t n) {
			const warp::OscModes m{.shape = shape, .rate = rate, .table = &t};
			warp::OscStateT<V> st{};
			std::vector<V> y(2 * n);
			std::vector<U32Of<V>> phase(n);
			const auto block = [&](f32 position) {
				warp::OscBlockT<V> b{};
				const warp::OscBlockT<f32> one =
				    warp::osc_block(m, {.frequency = 0.013f, .position = position, .angle = 45.f}, {});
				if constexpr (std::same_as<V, f32>) { b = one; }
				else { for (std::size_t l = 0; l < 4; ++l) { deluge::dsp::set_lane(b, l, one); } }
				return b;
			};
			const warp::OscBlockT<V> first = block(0.2f);
			const warp::OscBlockT<V> second = block(0.7f);
			warp::render_osc(m, first, st, std::span<V>{y}.first(n), std::span<U32Of<V>>{phase}, {});
			for (std::size_t at = 0; at < n; at += chunk) {
				const std::size_t len = std::min(chunk, n - at);
				warp::render_osc(m, second, st, std::span<V>{y}.subspan(n + at, len),
				                 std::span<U32Of<V>>{phase}.first(len), {}, {},
				                 warp::RampWindow{.offset = at, .length = n});
			}
			return std::pair{y, st.position};
		};
		it("ramps the position across a block rendered in pieces as across one call", _ {
			{
				const auto [whole, pw] = run.template operator()<f32>(warp::Shape::WAVETABLE, warp::Rate::X1, 128, 128);
				const auto [parts, pp] = run.template operator()<f32>(warp::Shape::WAVETABLE, warp::Rate::X1, 32, 128);
				for (std::size_t k = 0; k < whole.size(); ++k) { expect(parts[k]).to_equal(whole[k]); }
				expect(pp).to_equal(0.7f);
			}
			{
				const auto [whole, pw] = run.template operator()<Pack<f32, 4>>(warp::Shape::WAVETABLE, warp::Rate::X1, 128, 128);
				const auto [parts, pp] = run.template operator()<Pack<f32, 4>>(warp::Shape::WAVETABLE, warp::Rate::X1, 32, 128);
				for (std::size_t k = 0; k < whole.size(); ++k) {
					for (std::size_t l = 0; l < 4; ++l) { expect(parts[k].get(l)).to_equal(whole[k].get(l)); }
				}
			}
			{
				const auto [whole, pw] = run.template operator()<f32>(warp::Shape::WAVETABLE_2D, warp::Rate::X2, 256, 256);
				const auto [parts, pp] = run.template operator()<f32>(warp::Shape::WAVETABLE_2D, warp::Rate::X2, 64, 256);
				for (std::size_t k = 0; k < whole.size(); ++k) { expect(parts[k]).to_equal(whole[k]); }
				expect(pp).to_equal(0.7f);
			}
		});
	});
	context("super wavetable", _ {
		const wavetable::View& t = table64();
		const std::vector<f32> signal = sine(0.0031, 256);
		const std::vector<uint32_t> master = master_phasor(256);
		const auto sup = [&](warp::Mode beside, f32 beside_wet = 1.f) {
			return Setup{.shape = warp::Shape::WAVETABLE,
			             .modes = {warp::Mode::SUPER, beside},
			             .osc = {.frequency = 0.013f, .position = 0.35f},
			             .slots = {warp::SlotSettings{.depth = 0.6f}, warp::SlotSettings{.depth = 0.5f, .wet = beside_wet}},
			             .table = &t};
		};
		it("renders SUPER on a wavetable at one copy or wet 0 as the plain wavetable", _ {
			Setup one = sup(warp::Mode::OFF);
			one.super_count = 1;
			Setup dry = sup(warp::Mode::OFF);
			dry.slots[0].wet = 0.f;
			const std::vector<f32> plain = render(plain_of(one), 256, signal, master);
			for (const Setup& s : {one, dry}) {
				const std::vector<f32> y = render(s, 256, signal, master);
				for (std::size_t k = 0; k < 256; ++k) { expect(y[k]).to_equal(plain[k]); }
			}
		});
		it("renders SUPER on a wavetable as its copies rendered alone and summed", _ {
			for (const Setup& s : {sup(warp::Mode::OFF), sup(warp::Mode::SCAN), sup(warp::Mode::FM_LINEAR, 0.5f)}) {
				const std::vector<f32> y = render(s, 256, signal, master);
				const std::vector<f32> ref = super_reference(s, 256, signal, master);
				for (std::size_t k = 0; k < 256; ++k) { expect(y[k]).to_equal(ref[k]); }
			}
		});
		it("refuses SUPER beside feedback on a wavetable", _ {
			expect(warp::modes_allowed({.shape = warp::Shape::WAVETABLE,
			                            .slot = {warp::Mode::SUPER, warp::Mode::FM_PHASE},
			                            .feedback_slot = 1}))
			    .to_be_false();
			expect(warp::modes_allowed({.shape = warp::Shape::WAVETABLE, .slot = {warp::Mode::SUPER, warp::Mode::FM_PHASE}}))
			    .to_be_true();
		});
	});
	context("super wavetable 2d", _ {
		const wavetable::View& t = table64();
		const std::vector<f32> signal = sine(0.0031, 256);
		const std::vector<uint32_t> master = master_phasor(256);
		const auto sup = [&](warp::Mode beside, f32 beside_wet = 1.f, std::size_t count = warp::kSuperCopies) {
			return Setup{.shape = warp::Shape::WAVETABLE_2D,
			             .modes = {warp::Mode::SUPER, beside},
			             .super_count = count,
			             .osc = {.frequency = 0.013f, .position = 0.35f, .angle = 45.f},
			             .slots = {warp::SlotSettings{.depth = 0.6f}, warp::SlotSettings{.depth = 0.5f, .wet = beside_wet}},
			             .table = &t};
		};
		it("renders SUPER on a 2D wavetable at one copy as the plain 2D shape", _ {
			const Setup one = sup(warp::Mode::OFF, 1.f, 1);
			const std::vector<f32> plain = render(plain_of(one), 256, signal, master);
			const std::vector<f32> y = render(one, 256, signal, master);
			for (std::size_t k = 0; k < 256; ++k) { expect(y[k]).to_equal(plain[k]); }
		});
		it("renders SUPER on a 2D wavetable as its copies alone, summed", _ {
			for (const Setup& s : {sup(warp::Mode::OFF), sup(warp::Mode::SCAN), sup(warp::Mode::FM_LINEAR, 0.5f)}) {
				const std::vector<f32> ref = super_reference(s, 256, signal, master);
				for (const std::size_t chunk : {std::size_t{256}, std::size_t{1}, std::size_t{7}}) {
					warp::Osc<f32> osc;
					osc.set_shape(s.shape);
					osc.set_slot(0, s.modes[0]);
					osc.set_slot(1, s.modes[1]);
					osc.set_table(s.table);
					osc.configure(0, s.osc, s.slots);
					osc.reset();
					std::vector<f32> y(256);
					std::vector<uint32_t> phase(256);
					std::vector<uint32_t> dry(256);
					for (std::size_t at = 0; at < 256; at += chunk) {
						const std::size_t n = std::min(chunk, std::size_t{256} - at);
						warp::Inputs<f32> in;
						in.signal = {std::span<const f32>{signal}.subspan(at, n), std::span<const f32>{signal}.subspan(at, n)};
						in.master = {std::span<const uint32_t>{master}.subspan(at, n),
						             std::span<const uint32_t>{master}.subspan(at, n)};
						osc.render(std::span{y}.subspan(at, n), std::span{phase}.first(n), in, std::span{dry}.first(n));
					}
					for (std::size_t k = 0; k < 256; ++k) {
						expect(static_cast<double>(y[k])).to_be_within(1e-6).of(static_cast<double>(ref[k]));
					}
				}
			}
		});
		it("weights each copy's wrap by its gain", _ {
			static const wavetable_tables::Table ramp = wavetable_tables::ramp_frames(64);
			Setup s = sup(warp::Mode::OFF, 1.f, 3);
			s.table = &ramp.view;
			s.osc = {.frequency = 0.013f, .position = 0.5f, .angle = 90.f};
			const warp::OscModes m{.shape = s.shape, .slot = s.modes, .super_count = 3, .table = s.table};
			const warp::OscBlockT<f32> b = warp::osc_block(m, s.osc, s.slots);
			const std::vector<f32> y = render(s, 512, signal, master);
			constexpr double kScale = 0.9 * 32767.0 / 32768.0;
			std::vector<double> ref(512, 0.0);
			for (std::size_t k = 0; k < 3; ++k) {
				const uint32_t inc = warp::super_increment(b, k);
				const uint32_t start = k == 0 ? 0U : supersaw::side_phase(0, k - 1);
				const double g = warp::super_gain(b, k);
				std::vector<double> saw(512);
				for (std::size_t i = 0; i < 512; ++i) {
					saw[i] = kScale * static_cast<double>(to_unit(start + (static_cast<uint32_t>(i + 1) * inc)));
				}
				for (std::size_t i = 0; i < 512; ++i) {
					const uint32_t prev = start + (static_cast<uint32_t>(i) * inc);
					const uint32_t now = start + (static_cast<uint32_t>(i + 1) * inc);
					if (wavetable::wrap_kind(prev, now) != 0) {
						const f32 tau = wavetable::wrap_tau(prev, now);
						saw[i] += -kScale * static_cast<double>(next_blep(tau));
						if (i > 0) { saw[i - 1] += -kScale * static_cast<double>(this_blep(tau)); }
					}
				}
				for (std::size_t i = 0; i < 512; ++i) { ref[i] += g * saw[i]; }
			}
			expect(y[0]).to_equal(0.f); // the delay's first sample
			for (std::size_t q = 1; q < y.size(); ++q) {
				expect(static_cast<double>(y[q])).to_be_within(1e-4).of(ref[q - 1]);
			}
		});
		it("keeps each copy's unheard dry wraps current, so a blend that begins takes no stale step", _ {
			const Setup full = sup(warp::Mode::FM_LINEAR, 1.f);
			const Setup half = sup(warp::Mode::FM_LINEAR, 0.5f);
			const std::vector<f32> ref = super_reference(full, 256, signal, master, &half);
			warp::Osc<f32> osc;
			osc.set_shape(full.shape);
			osc.set_slot(0, full.modes[0]);
			osc.set_slot(1, full.modes[1]);
			osc.set_table(full.table);
			osc.reset();
			std::vector<f32> y(256);
			std::vector<uint32_t> phase(128);
			std::vector<uint32_t> dry(128);
			for (std::size_t at = 0; at < 256; at += 128) {
				osc.configure(0, full.osc, at == 0 ? full.slots : half.slots);
				warp::Inputs<f32> in;
				in.signal = {std::span<const f32>{signal}.subspan(at, 128), std::span<const f32>{signal}.subspan(at, 128)};
				in.master = {std::span<const uint32_t>{master}.subspan(at, 128),
				             std::span<const uint32_t>{master}.subspan(at, 128)};
				osc.render(std::span{y}.subspan(at, 128), std::span{phase}, in, std::span{dry});
			}
			for (std::size_t k = 0; k < 256; ++k) {
				expect(static_cast<double>(y[k])).to_be_within(1e-6).of(static_cast<double>(ref[k]));
			}
		});
		it("starts a SUPER note on a 2D wavetable silent, no copy's rest taken for a wrap", _ {
			for (const std::size_t count : {std::size_t{3}, warp::kSuperCopies}) {
				expect(render(sup(warp::Mode::OFF, 1.f, count), 4, signal, master)[0]).to_equal(0.f);
			}
		});
	});
});
// clang-format on
DELUGE_SPEC(warp_osc_spec, warp_osc_spec_body)
