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

// The warp alias gate: each mode's alias share on the 2x path stays below its recorded ceiling, and below the 1x
// path's. f0 = 185/4096 of the output rate (185 and 4096 are coprime, so a harmonic folded at Nyquist never lands on a
// harmonic bin); every modulator is periodic in f0, so every legitimate component sits on a multiple of bin 185 and
// everything else is alias. WARP_ALIAS_PRINT=1 prints the measurements for re-recording.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/warp_osc.h"

#include "dsp/float/wavetable/table.h"
#include "float_wavetable_tables.h"
#include "warp_alias_records.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

#include "warp_spec_support.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr std::size_t kBins = 4096;
constexpr std::size_t kFundamentalBin = 185;
constexpr std::size_t kWarmup = 512;
constexpr f32 kF0 = static_cast<f32>(kFundamentalBin) / static_cast<f32>(kBins);

struct Case {
	warp::Mode mode;
	bool feedback = false;
	warp::Shape shape = warp::Shape::SAW;
	f32 depth = 0.7f;
	warp::Mode beside = warp::Mode::OFF; ///< Slot 1's mode; slot 0 is `mode`.
};
// Feedback is measured on a sine at a moderate depth: a saw's jump fed back into its own phase turns aperiodic, where
// no harmonic measure applies. SUPER is measured at depth 0: seven copies at one pitch from golden-ratio phases,
// periodic in f0, so the harmonic measure applies; detuned copies are inharmonic, and warp_osc_spec's reference example
// ties them to single-copy renders this gate holds.
constexpr std::array<Case, 15> kModes{
    {{.mode = warp::Mode::FM_LINEAR},
     {.mode = warp::Mode::FM_PHASE},
     {.mode = warp::Mode::SYNC_HARD},
     {.mode = warp::Mode::SYNC_RATIO},
     {.mode = warp::Mode::RING},
     {.mode = warp::Mode::AM},
     {.mode = warp::Mode::PW_SQUEEZE},
     {.mode = warp::Mode::PW_ASYM},
     {.mode = warp::Mode::PW_HARMONIC},
     {.mode = warp::Mode::FOLD},
     {.mode = warp::Mode::DRIVE},
     {.mode = warp::Mode::FM_PHASE, .feedback = true, .shape = warp::Shape::SINE, .depth = 0.2f},
     {.mode = warp::Mode::SUPER, .depth = 0.f, .beside = warp::Mode::FM_PHASE},
     {.mode = warp::Mode::SUPER, .depth = 0.f, .beside = warp::Mode::SYNC_HARD},
     {.mode = warp::Mode::SUPER, .depth = 0.f, .beside = warp::Mode::FOLD}}};

/// The output-rate render of @p c at @p rate: kWarmup + kBins samples, the warm-up dropped.
[[nodiscard]] std::vector<f32> render(Case c, warp::Rate rate) {
	const std::size_t factor = std::to_underlying(rate);
	const std::size_t n = (kWarmup + kBins) * factor;
	const double render_f0 = static_cast<double>(kF0) / static_cast<double>(factor);
	std::vector<f32> signal(n);
	std::vector<uint32_t> master(n);
	const uint32_t master_inc = increment_of(static_cast<f32>(render_f0));
	for (std::size_t i = 0; i < n; ++i) {
		signal[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * 2.0 * render_f0 * static_cast<double>(i)));
		master[i] = static_cast<uint32_t>(i + 1) * master_inc;
	}
	warp::Osc<f32> osc;
	osc.set_shape(c.shape);
	osc.set_rate(rate);
	osc.set_slot(0, c.mode, c.feedback);
	osc.set_slot(1, c.beside);
	const bool sync = c.mode == warp::Mode::SYNC_HARD || c.beside == warp::Mode::SYNC_HARD;
	// A hard-synced slave runs off the master's pitch so the reset is audible; the master sets the period.
	osc.configure(0, {.frequency = sync ? kF0 * 1.7f : kF0},
	              {{{.depth = c.depth, .ratio = 2.5f}, {.depth = 0.7f, .ratio = 2.5f}}});
	osc.reset();
	std::vector<f32> y(n);
	std::vector<uint32_t> phase(n);
	warp::Inputs<f32> in;
	in.signal = {std::span<const f32>{signal}, std::span<const f32>{signal}};
	if (sync) {
		in.master = {std::span<const uint32_t>{master}, std::span<const uint32_t>{master}};
	}
	osc.render(y, phase, in);
	std::vector<f32> out(n / factor);
	if (rate == warp::Rate::X2) {
		warp::Decimator<f32> d;
		d.decimate(y, out);
	}
	else {
		out = y;
	}
	return {out.begin() + static_cast<std::ptrdiff_t>(kWarmup), out.end()};
}

/// The smooth table: 64 frames from a sine to a naive saw, linearly (the pins' morph, as the T1 bench's source).
double smooth(uint32_t j, uint32_t frames, std::size_t n, uint32_t /*seed*/, std::size_t /*top*/) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const double t = static_cast<double>(j) / static_cast<double>(frames - 1);
	const double phase = static_cast<double>(n) / 2048.0;
	return ((1.0 - t) * std::sin(2.0 * std::numbers::pi * phase)) + (t * ((2.0 * phase) - 1.0));
}

/// The harsh table: 8 groups of 8 identical frames, each group its own seeded noise (abrupt jumps between groups).
double harsh(uint32_t j, uint32_t frames, std::size_t n, uint32_t seed, std::size_t top) {
	return wavetable_tables::seeded_series(j / 8, frames, n, seed, top);
}

/// One wavetable case: its table, frame position, fundamental bin, and FM phase at 2x (else slotless at 1x).
struct WavetableCase {
	bool harsh;
	f32 position;
	std::size_t bin;
	bool pm;
};

/// Each table at two positions, at f0 and about an octave above (bin 371: odd, so coprime with 4096 as 185 is),
/// slotless at 1x, then FM phase (depth 0.7) at 2x.
constexpr std::array<WavetableCase, 16> kWavetableCases = [] {
	std::array<WavetableCase, 16> a{};
	std::size_t i = 0;
	for (const bool h : {false, true}) {
		for (const f32 p : {0.35f, 1.f}) {
			for (const std::size_t b : {std::size_t{185}, std::size_t{371}}) {
				for (const bool pm : {false, true}) {
					a[i++] = {.harsh = h, .position = p, .bin = b, .pm = pm};
				}
			}
		}
	}
	return a;
}();

/// The output-rate render of @p c over @p table at @p rate: kWarmup + kBins samples, the warm-up dropped.
[[nodiscard]] std::vector<f32> render_wavetable(const WavetableCase& c, const wavetable::View& table, warp::Rate rate) {
	const std::size_t factor = std::to_underlying(rate);
	const std::size_t n = (kWarmup + kBins) * factor;
	const f32 f0 = static_cast<f32>(c.bin) / static_cast<f32>(kBins);
	std::vector<f32> signal(n);
	for (std::size_t i = 0; i < n; ++i) {
		signal[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * 2.0 * static_cast<double>(f0)
		                                      / static_cast<double>(factor) * static_cast<double>(i)));
	}
	warp::Osc<f32> osc;
	osc.set_shape(warp::Shape::WAVETABLE);
	osc.set_rate(rate);
	osc.set_slot(0, c.pm ? warp::Mode::FM_PHASE : warp::Mode::OFF);
	osc.set_table(&table);
	osc.configure(0, {.frequency = f0, .position = c.position}, {{{.depth = 0.7f}, {}}});
	osc.reset();
	std::vector<f32> y(n);
	std::vector<uint32_t> phase(n);
	warp::Inputs<f32> in;
	in.signal = {std::span<const f32>{signal}, std::span<const f32>{signal}};
	osc.render(y, phase, in);
	std::vector<f32> out(n / factor);
	if (rate == warp::Rate::X2) {
		warp::Decimator<f32> d;
		d.decimate(y, out);
	}
	else {
		out = y;
	}
	return {out.begin() + static_cast<std::ptrdiff_t>(kWarmup), out.end()};
}

/// The 2D gate's angles.
constexpr std::array<f32, 5> kAngles{0.f, 20.f, 45.f, 70.f, 90.f};

/// The output-rate render of WAVETABLE_2D over @p table at @p angle and fundamental bin @p bin, position 0.5, slotless
/// at 1x: kWarmup + kBins samples, the warm-up dropped.
[[nodiscard]] std::vector<f32> render_2d(const wavetable::View& table, f32 angle, std::size_t bin) {
	const std::size_t n = kWarmup + kBins;
	warp::Osc<f32> osc;
	osc.set_shape(warp::Shape::WAVETABLE_2D);
	osc.set_rate(warp::Rate::X1);
	osc.set_table(&table);
	osc.configure(0, {.frequency = static_cast<f32>(bin) / static_cast<f32>(kBins), .position = 0.5f, .angle = angle},
	              {});
	osc.reset();
	std::vector<f32> y(n);
	std::vector<uint32_t> phase(n);
	osc.render(y, phase, {});
	return {y.begin() + static_cast<std::ptrdiff_t>(kWarmup), y.end()};
}

/// The output-rate render of @p shape with SCAN (depth 0.7) over @p table at @p rate: position 0.5, 45° for the 2D
/// shape, the modulator a sine at 2·f0 (periodic in f0), bin 185; kWarmup + kBins samples, the warm-up dropped.
[[nodiscard]] std::vector<f32> render_scan(const wavetable::View& table, warp::Shape shape, warp::Rate rate) {
	const std::size_t factor = std::to_underlying(rate);
	const std::size_t n = (kWarmup + kBins) * factor;
	const double render_f0 = static_cast<double>(kF0) / static_cast<double>(factor);
	std::vector<f32> signal(n);
	for (std::size_t i = 0; i < n; ++i) {
		signal[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * 2.0 * render_f0 * static_cast<double>(i)));
	}
	warp::Osc<f32> osc;
	osc.set_shape(shape);
	osc.set_rate(rate);
	osc.set_slot(0, warp::Mode::SCAN);
	osc.set_table(&table);
	osc.configure(0, {.frequency = kF0, .position = 0.5f, .angle = 45.f}, {{{.depth = 0.7f}, {}}});
	osc.reset();
	std::vector<f32> y(n);
	std::vector<uint32_t> phase(n);
	warp::Inputs<f32> in;
	in.signal = {std::span<const f32>{signal}, std::span<const f32>{signal}};
	osc.render(y, phase, in);
	std::vector<f32> out(n / factor);
	if (rate == warp::Rate::X2) {
		warp::Decimator<f32> d;
		d.decimate(y, out);
	}
	else {
		out = y;
	}
	return {out.begin() + static_cast<std::ptrdiff_t>(kWarmup), out.end()};
}

} // namespace

// clang-format off
describe warp_alias_spec_body("warp alias gate", ${
	fp::FlushToZero ftz;
	build_saw_bands();
	build_tri_bands();
	const bool print = std::getenv("WARP_ALIAS_PRINT") != nullptr;
	it("keeps every mode's 2x alias share under its ceiling and below its 1x share", _ {
		for (std::size_t m = 0; m < kModes.size(); ++m) {
			const double x1 = warp_spec::alias_db(render(kModes[m], warp::Rate::X1), kFundamentalBin);
			const double x2 = warp_spec::alias_db(render(kModes[m], warp::Rate::X2), kFundamentalBin);
			if (print) { std::printf("WARP-ALIAS mode=%zu x1=%.2f x2=%.2f\n", m, x1, x2); }
			expect(x2).to_be_less_than(records::kWarpAliasCeilingDb[m]);
			expect(x2).to_be_less_than(x1);
		}
	});
	it("keeps a wavetable's alias share under its ceiling", _ {
		static_assert(records::kWavetableAliasCeilingDb.size() == kWavetableCases.size());
		const wavetable_tables::Table smooth_table = wavetable_tables::build(64, 0U, wavetable::Kind::PLAIN, 0, smooth);
		const wavetable_tables::Table harsh_table = wavetable_tables::build(64, 3U, wavetable::Kind::PLAIN, 0, harsh);
		for (std::size_t k = 0; k < kWavetableCases.size(); ++k) {
			const WavetableCase& c = kWavetableCases[k];
			const wavetable::View& t = c.harsh ? harsh_table.view : smooth_table.view;
			const warp::Rate rate = c.pm ? warp::Rate::X2 : warp::Rate::X1;
			const double share = warp_spec::alias_db(render_wavetable(c, t, rate), c.bin);
			if (print) { std::printf("WARP-ALIAS wavetable=%zu %s=%.2f\n", k, c.pm ? "x2" : "x1", share); }
			expect(share).to_be_less_than(records::kWavetableAliasCeilingDb[k]);
			if (c.pm) {
				const double x1 = warp_spec::alias_db(render_wavetable(c, t, warp::Rate::X1), c.bin);
				if (print) { std::printf("WARP-ALIAS wavetable=%zu x1=%.2f\n", k, x1); }
				expect(share).to_be_less_than(x1);
			}
		}
	});
	it("keeps SCAN's alias share under its ceiling, and 2x below 1x", _ {
		static_assert(records::kScanAliasCeilingDb.size() == 4);
		std::size_t k = 0;
		for (const bool rotating : {false, true}) {
			const wavetable::Kind kind = rotating ? wavetable::Kind::ROTATING : wavetable::Kind::PLAIN;
			const warp::Shape shape = rotating ? warp::Shape::WAVETABLE_2D : warp::Shape::WAVETABLE;
			const wavetable_tables::Table smooth_table = wavetable_tables::build(64, 0U, kind, 0, smooth);
			const wavetable_tables::Table harsh_table = wavetable_tables::build(64, 3U, kind, 0, harsh);
			for (const wavetable::View* t : {&smooth_table.view, &harsh_table.view}) {
				const double x2 = warp_spec::alias_db(render_scan(*t, shape, warp::Rate::X2), kFundamentalBin);
				const double x1 = warp_spec::alias_db(render_scan(*t, shape, warp::Rate::X1), kFundamentalBin);
				if (print) { std::printf("WARP-ALIAS scan=%zu x1=%.2f x2=%.2f\n", k, x1, x2); }
				expect(x2).to_be_less_than(records::kScanAliasCeilingDb[k]);
				expect(x2).to_be_less_than(x1);
				++k;
			}
		}
	});
	it("keeps a 2D wavetable's alias share under its ceiling", _ {
		static_assert(records::kWavetable2dAliasCeilingDb.size() == 2 * 2 * kAngles.size());
		const wavetable_tables::Table smooth_table = wavetable_tables::build(64, 0U, wavetable::Kind::ROTATING, 0, smooth);
		const wavetable_tables::Table harsh_table = wavetable_tables::build(64, 3U, wavetable::Kind::ROTATING, 0, harsh);
		std::size_t k = 0;
		for (const wavetable::View* t : {&smooth_table.view, &harsh_table.view}) {
			for (const std::size_t bin : {std::size_t{185}, std::size_t{371}}) {
				for (const f32 angle : kAngles) {
					const double share = warp_spec::alias_db(render_2d(*t, angle, bin), bin);
					if (print) { std::printf("WARP-ALIAS wavetable2d=%zu angle=%.0f x1=%.2f\n", k, static_cast<double>(angle), share); }
					expect(share).to_be_less_than(records::kWavetable2dAliasCeilingDb[k]);
					++k;
				}
			}
		}
	});
});
// clang-format on
DELUGE_SPEC(warp_alias_spec, warp_alias_spec_body)
