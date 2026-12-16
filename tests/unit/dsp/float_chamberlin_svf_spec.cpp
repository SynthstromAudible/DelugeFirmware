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

// fp::ChamberlinSvf: the layered drum's noise filter, a Chamberlin state-variable filter swept per sample by a cutoff
// input. LOW passes DC and HIGH blocks it; BAND peaks at the cutoff's frequency; the cutoff takes effect on its sample;
// it is stable over the whole cutoff range; NaN settings clamp; every Poly lane equals its Mono bit for bit; its output
// is pinned by digest.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/filter/chamberlin_svf.h"

#include "float_kernel_records.h"
#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>

#include "layered_drum_spec_helpers.h"
#include "macro_spec_helpers.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::test::layered_drum;
namespace macro = deluge::dsp::test::macro;
namespace spectrum = deluge::dsp::test::spectrum;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using Svf = fp::ChamberlinSvf;
using Mode = Svf::Mode;
static_assert(mixer_kernel<Svf> && poly_kernel<Svf>);

/// @p x through a Mono filter in mode @p mode, its cutoff input @p cutoff, in blocks of 128.
[[nodiscard]] std::vector<f32> run(Mode mode, const std::vector<f32>& x, const std::vector<f32>& cutoff,
                                   Svf::Settings s = {}) {
	s.mode = mode;
	Mono<Svf> mono{s};
	std::vector<f32> out(x.size());
	for (std::size_t i = 0; i < x.size(); i += 128) {
		const std::size_t n = std::min<std::size_t>(128, x.size() - i);
		mono.render_block(fp::Signal{x}.subspan(i, n), fp::Signal{cutoff}.subspan(i, n), fp::Buffer{out}.subspan(i, n));
	}
	return out;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_chamberlin_svf_spec_body("fp::ChamberlinSvf", ${
	fp::FlushToZero ftz;
	it("LOW passes DC and HIGH blocks it", _ {
		const std::vector<f32> dc(20000, 1.f);
		const std::vector<f32> cutoff(dc.size(), 0.5f);
		// The input gain at cutoff 0.5: 0.487 + (0.414 − 0.487)·0.25.
		const f32 gain = 0.487f + ((0.414f - 0.487f) * 0.25f);
		expect(std::fabs(run(Mode::LOW, dc, cutoff).back() - gain)).to_be_less_than(1e-4f);
		expect(std::fabs(run(Mode::HIGH, dc, cutoff).back())).to_be_less_than(1e-4f);
		expect(std::fabs(run(Mode::BAND, dc, cutoff).back())).to_be_less_than(1e-4f);
	});
#ifndef DSP_SPEC_ON_QEMU
	it("BAND peaks at the cutoff's frequency", _ {
		// f = 1.17033·0.25 + 0.005236 at cutoff 0.5; the Chamberlin's centre is asin(f/2)/π cycles per sample, about
		// f/(2π).
		constexpr double kF = (1.17033 * 0.25) + 0.005236;
		const auto y = run(Mode::BAND, impulse(8192), std::vector<f32>(8192, 0.5f));
		const double hz = spectrum::peak_hz_between(spectrum::magnitude_spectrum(y), 1.0, 0.01, 0.2);
		expect(std::fabs((hz / (kF / (2.0 * std::numbers::pi))) - 1.0)).to_be_less_than(0.05);
	});
#endif
	it("the cutoff sweeps per sample", _ {
		const auto x = noise(512, 1);
		std::vector<f32> a(512, 0.2f);
		std::vector<f32> b = a;
		std::fill(b.begin() + 300, b.end(), 0.9f);
		for (const Mode mode : {Mode::LOW, Mode::BAND, Mode::HIGH}) {
			const auto ya = run(mode, x, a);
			const auto yb = run(mode, x, b);
			expect(std::ranges::equal(std::span{ya}.first(300), std::span{yb}.first(300))).to_be_true();
			expect(ya[300]).not_().to_equal(yb[300]);
		}
	});
	it("stable over the whole cutoff range", _ {
		const auto x = noise(1000000, 2);
		for (const Mode mode : {Mode::LOW, Mode::BAND, Mode::HIGH}) {
			expect(macro::bounded(run(mode, x, std::vector<f32>(x.size(), 1.f)), 20.f)).to_be_true();
			// The damping at its most and least, and the coefficient at its bound.
			for (const f32 damping : {0.f, 2.f, 1e9f}) {
				const Svf::Settings s{.damping = damping, .coefficient_scale = 10.f};
				expect(macro::bounded(run(mode, std::vector<f32>(x.begin(), x.begin() + 100000),
				                          std::vector<f32>(100000, 1.f), s), 1e3f)).to_be_true();
			}
		}
	});
	it("NaN settings clamp", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		const Svf::Settings s{.damping = nan, .coefficient_scale = nan, .coefficient_floor = nan, .gain_at_0 = nan,
		                      .gain_at_1 = nan};
		const auto x = noise(4096, 3);
		for (const Mode mode : {Mode::LOW, Mode::BAND, Mode::HIGH}) {
			expect(macro::bounded(run(mode, x, std::vector<f32>(x.size(), 0.7f), s), 1e3f)).to_be_true();
			expect(macro::bounded(run(mode, x, std::vector<f32>(x.size(), nan)), 20.f)).to_be_true();
		}
	});
	it("steps each Poly lane exactly as Mono", _ {
		for (const Mode mode : {Mode::LOW, Mode::BAND, Mode::HIGH}) {
			macro::expect_mixer_lanes_equal_mono<Svf, 4>(
			    self,
			    [mode](std::size_t l, std::size_t b) {
				    return Svf::Settings{.damping = 0.3f + (0.2f * static_cast<f32>(l)),
				                         .gain_at_0 = 0.4f + (0.05f * static_cast<f32>(b)),
				                         .mode = mode};
			    },
			    [](std::size_t l, std::size_t i) { return std::sin(static_cast<f32>((i * 7919U) + (l * 104729U)) * 0.001f); },
			    [](std::size_t l, std::size_t i) { return 0.5f + (0.5f * std::sin(0.01f * static_cast<f32>((l + 1) * i))); },
			    64, 6);
		}
	});
	it("matches its records", _ {
		const auto x = noise(1024, 4);
		std::vector<f32> cutoff(x.size());
		for (std::size_t i = 0; i < cutoff.size(); ++i) {
			cutoff[i] = 0.5f + (0.45f * std::sin(0.013f * static_cast<f32>(i)));
		}
		expect(digest(run(Mode::LOW, x, cutoff))).to_equal(records::kChamberlinLow);
		expect(digest(run(Mode::BAND, x, cutoff))).to_equal(records::kChamberlinBand);
		expect(digest(run(Mode::HIGH, x, cutoff))).to_equal(records::kChamberlinHigh);
	});
});
// clang-format on

DELUGE_SPEC(float_chamberlin_svf_spec, float_chamberlin_svf_spec_body)
