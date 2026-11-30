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
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/warp_osc.h"

#include "warp_alias_records.h"

#include <array>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <utility>
#include <vector>

#include "warp_spec_support.h"

#include "support/spec_main.h"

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
});
// clang-format on
DELUGE_SPEC(warp_alias_spec, warp_alias_spec_body)
