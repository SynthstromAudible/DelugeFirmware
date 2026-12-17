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

// fp::SvfLowHigh: low- and high-pass from one SVF state, its coefficients ramped across the block. LP, HP and the
// band-pass sum to the input; with no ramp active it is fp::Svf bit for bit; it stays stable while its settings jump
// between the clamp corners; Q reaches 48.5; every Poly lane equals its Mono; NaN settings clamp; digests pin it.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/filter/svf_low_high.h"

#include "float_kernel_records.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace macro = deluge::dsp::test::macro;
using LowHigh = fp::SvfLowHigh;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

[[nodiscard]] std::vector<f32> noise(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

/// @p in through fp::Svf in @p mode at @p cutoff and @p q.
[[nodiscard]] std::vector<f32> svf(fp::Svf::Mode mode, f32 cutoff, f32 q, const std::vector<f32>& in) {
	Mono<fp::Svf> filter{{.cutoff = cutoff, .q = q, .mode = mode}};
	return macro::process(filter, in);
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_svf_low_high_spec_body("fp::SvfLowHigh", ${
	it("is a Poly-ready stereo-output processor", _ {
		expect(processor_kernel<LowHigh>).to_be_true();
		expect(stereo_output_kernel<LowHigh>).to_be_true();
		expect(poly_kernel<LowHigh>).to_be_true();
	});

	it("responses match fp::Svf at fixed settings", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> in = noise(2048, 1);
		for (const auto [cutoff, q] : {std::pair{0.01f, 0.7f}, std::pair{0.2f, 10.f}, std::pair{0.45f, 30.f}}) {
			Mono<LowHigh> filter{{.cutoff = cutoff, .q = q}};
			const macro::StereoOut out = macro::process_stereo(filter, in);
			expect(macro::digest(out.left)).to_equal(macro::digest(svf(fp::Svf::Mode::LOW_PASS, cutoff, q, in)));
			expect(macro::digest(out.right)).to_equal(macro::digest(svf(fp::Svf::Mode::HIGH_PASS, cutoff, q, in)));
		}
	});

	it("LP and HP sum with BP to the input", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> in = noise(2048, 2);
		for (const auto [cutoff, q] : {std::pair{0.01f, 0.7f}, std::pair{0.2f, 10.f}}) {
			Mono<LowHigh> filter{{.cutoff = cutoff, .q = q}};
			const macro::StereoOut out = macro::process_stereo(filter, in);
			const std::vector<f32> bp = svf(fp::Svf::Mode::BAND_PASS, cutoff, q, in);
			const f32 k = fp::Svf::coefficients({.cutoff = cutoff, .q = q}).k;
			f32 worst = 0.f;
			for (std::size_t i = 0; i < in.size(); ++i) {
				worst = std::max(worst, std::fabs(((out.left[i] + out.right[i]) + (k * bp[i])) - in[i]));
			}
			to_be_at_most(expect(worst), 1e-6f);
		}
	});

	it("stable across every ramp", _ {
		fp::FlushToZero ftz;
		const std::array<std::pair<f32, f32>, 4> corners{std::pair{1.f / 48000.f, 0.5f}, std::pair{1.f / 48000.f, 50.f},
		                                                 std::pair{0.49f, 0.5f}, std::pair{0.49f, 50.f}};
		std::mt19937 rng{3};
		Mono<LowHigh> filter{};
		const std::vector<f32> in = noise(128, 4);
		bool bounded = true;
		for (std::size_t b = 0; b < 480000 / 128; ++b) {
			const auto [cutoff, q] = corners[rng() % 4];
			filter.configure({.cutoff = cutoff, .q = q});
			const macro::StereoOut out = macro::process_stereo(filter, in);
			bounded = bounded && macro::bounded(out.left, 4.f * 50.f) && macro::bounded(out.right, 4.f * 50.f);
		}
		expect(bounded).to_be_true();
	});

	it("q reaches 48.5", _ {
		// k is dsp::reciprocal's, within 2 ulps of the quotient
		expect(LowHigh::coefficients({.cutoff = 0.1f, .q = 48.5f}).k).to_be_within(2.5e-7f / 48.5f).of(1.f / 48.5f);
		expect(LowHigh::coefficients({.cutoff = 0.1f, .q = 500.f}).k).to_be_within(2.5e-7f / 50.f).of(1.f / 50.f);
	});

	it("a Poly lane equals Mono", _ {
		const auto settings_for = [](std::size_t l, std::size_t b) {
			return LowHigh::Settings{.cutoff = 0.003f + (0.1f * static_cast<f32>(l)) + (0.02f * static_cast<f32>(b)),
			                         .q = 0.6f + (10.f * static_cast<f32>(l)) + (3.f * static_cast<f32>(b))};
		};
		const auto input_for = [](std::size_t l, std::size_t i) { return std::sin(0.07f * static_cast<f32>(i * (l + 1))); };
		for (const std::size_t block : {128uz, 7uz}) {
			macro::expect_stereo_processor_lanes_equal_mono<LowHigh, 2>(self, settings_for, input_for, block);
			macro::expect_stereo_processor_lanes_equal_mono<LowHigh, 4>(self, settings_for, input_for, block);
		}
	});

	it("NaN settings clamp", _ {
		fp::FlushToZero ftz;
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		const std::vector<f32> in = noise(1024, 5);
		Mono<LowHigh> nan{{.cutoff = kNaN, .q = kNaN}};
		Mono<LowHigh> low{{.cutoff = 1.f / 48000.f, .q = 0.5f}};
		const macro::StereoOut a = macro::process_stereo(nan, in);
		const macro::StereoOut b = macro::process_stereo(low, in);
		expect(macro::digest(a.left)).to_equal(macro::digest(b.left));
		expect(macro::digest(a.right)).to_equal(macro::digest(b.right));
	});

	it("matches its digest records", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> in = noise(1024, 6);
		Mono<LowHigh> filter{{.cutoff = 0.03f, .q = 2.f}};
		macro::StereoOut out = macro::process_stereo(filter, std::vector<f32>(in.begin(), in.begin() + 512));
		filter.configure({.cutoff = 0.3f, .q = 40.f});
		const macro::StereoOut more = macro::process_stereo(filter, std::vector<f32>(in.begin() + 512, in.end()), 100);
		out.left.insert(out.left.end(), more.left.begin(), more.left.end());
		out.right.insert(out.right.end(), more.right.begin(), more.right.end());
		expect(macro::digest(out.left)).to_equal(records::kSvfLowHighLp);
		expect(macro::digest(out.right)).to_equal(records::kSvfLowHighHp);
	});
});
// clang-format on

DELUGE_SPEC(float_svf_low_high_spec, float_svf_low_high_spec_body)
