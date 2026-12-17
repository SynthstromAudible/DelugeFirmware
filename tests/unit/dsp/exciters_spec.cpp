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

// The exciters spike: the LCG's four-a-step stream is its one-a-step stream; each exciter's four-a-step form is its
// per-sample form (to rounding, or exactly where only integers move); each does what it says.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/physical/exciters.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ex = deluge::dsp::fp::exciter;

namespace {

/// @p n samples of the exciter whose state is @p state, a view made afresh for each @p block, as the pool's stage
/// makes it.
template <class E>
[[nodiscard]] std::vector<f32> render(typename E::State& state, std::size_t n, std::size_t block = 128) {
	std::vector<f32> out(n);
	for (std::size_t at = 0; at < n; at += block) {
		E{state}.render(out.data() + at, std::min(block, n - at));
	}
	return out;
}

[[nodiscard]] double worst(const std::vector<f32>& a, const std::vector<f32>& b) {
	double w = 0.0;
	for (std::size_t i = 0; i < a.size(); ++i) {
		w = std::max(w, std::fabs(static_cast<double>(a[i]) - b[i]));
	}
	return w;
}

[[nodiscard]] double rms(const std::vector<f32>& y, std::size_t from, std::size_t to) {
	double e = 0.0;
	for (std::size_t i = from; i < to; ++i) {
		e += static_cast<double>(y[i]) * y[i];
	}
	return std::sqrt(e / static_cast<double>(to - from));
}

} // namespace

// clang-format off
describe exciters_spec_body("the exciters", ${
	fp::FlushToZero ftz;

	it("draws four values a step as the LCG draws them one at a time, exactly", _ {
		ex::Lcg one{.x = 99U};
		ex::Lcg four{.x = 99U};
		for (int g = 0; g < 1000; ++g) {
			const Pack<f32, 4> v = four.next4();
			for (std::size_t l = 0; l < 4; ++l) {
				expect(std::bit_cast<uint32_t>(v.get(l))).to_equal(std::bit_cast<uint32_t>(one.next()));
			}
		}
		expect(four.x).to_equal(one.x);
	});

	it("bursts noise that falls 60 dB in its decay, four a step as one a step", _ {
		ex::NoiseBurstState neon{};
		ex::NoiseBurstState scalar{};
		ex::NoiseBurst<true>{neon}.trigger(0.8f, 8000.f);
		ex::NoiseBurst<false>{scalar}.trigger(0.8f, 8000.f);
		const std::vector<f32> a = render<ex::NoiseBurst<true>>(neon, 16384);
		const std::vector<f32> b = render<ex::NoiseBurst<false>>(scalar, 16384);
		to_be_at_most(expect(worst(a, b)), 1e-5);
		const double db = 20.0 * std::log10(rms(a, 8000, 9000) / rms(a, 0, 1000));
		to_be_at_most(expect(std::fabs(db + 60.0)), 1.5);
	});

	it("strikes a quartic bump W samples long, area 8W/15, four a step as one a step", _ {
		ex::MalletState neon{};
		ex::MalletState scalar{};
		ex::Mallet<true>{neon}.trigger(1.f, 40.f);
		ex::Mallet<false>{scalar}.trigger(1.f, 40.f);
		const std::vector<f32> a = render<ex::Mallet<true>>(neon, 256);
		const std::vector<f32> b = render<ex::Mallet<false>>(scalar, 256);
		to_be_at_most(expect(worst(a, b)), 1e-5);
		double area = 0.0;
		for (const f32 v : a) {
			area += v;
		}
		to_be_at_most(expect(std::fabs((area / (40.0 * 8.0 / 15.0)) - 1.0)), 0.02);
		for (std::size_t i = 41; i < a.size(); ++i) {
			expect(a[i]).to_equal(0.f);
		}
		to_be_at_least(expect(a[20]), 0.99f);
	});

	it("scatters impulses at its density, four a step exactly as one a step", _ {
		ex::ParticlesState neon{};
		ex::ParticlesState scalar{};
		ex::Particles<true>{neon}.configure(0.01f, 1.f);
		ex::Particles<false>{scalar}.configure(0.01f, 1.f);
		const std::vector<f32> a = render<ex::Particles<true>>(neon, 65536);
		const std::vector<f32> b = render<ex::Particles<false>>(scalar, 65536);
		for (std::size_t i = 0; i < a.size(); ++i) {
			expect(std::bit_cast<uint32_t>(a[i])).to_equal(std::bit_cast<uint32_t>(b[i]));
		}
		std::size_t count = 0;
		for (const f32 v : a) {
			count += v != 0.f ? 1U : 0U;
		}
		to_be_at_most(expect(std::fabs((static_cast<double>(count) / 655.36) - 1.0)), 0.1);
	});

	it("bows open-loop: sticking for 1 − β of each period, slipping back, zero mean", _ {
		ex::SynthBowState bow{};
		ex::SynthBow<true>{bow}.configure(1.f / 200.f, 0.15f, 0.1f, 0.f);
		const std::vector<f32> y = render<ex::SynthBow<true>>(bow, 64000);
		std::size_t sticking = 0;
		double sum = 0.0;
		for (const f32 v : y) {
			sticking += v > 0.f ? 1U : 0U;
			sum += v;
		}
		to_be_at_most(expect(std::fabs((static_cast<double>(sticking) / static_cast<double>(y.size())) - 0.85)), 0.01);
		to_be_at_most(expect(std::fabs(sum / static_cast<double>(y.size()))), 1e-3);
		std::size_t starts = 0;
		for (std::size_t i = 1; i < y.size(); ++i) {
			starts += (y[i - 1] < 0.f && y[i] > 0.f) ? 1U : 0U;
		}
		to_be_at_most(expect(std::fabs(static_cast<double>(starts) - 320.0)), 1.0);
	});

	it("stops a burst once it falls under -140 dB: silent, its noise no longer drawn", _ {
		for (const bool neon : {true, false}) {
			ex::NoiseBurstState st{};
			if (neon) {
				ex::NoiseBurst<true>{st}.trigger(1.f, 100.f); // 60 dB a hundred samples: under -140 dB by sample 234
			}
			else {
				ex::NoiseBurst<false>{st}.trigger(1.f, 100.f);
			}
			const std::vector<f32> y = neon ? render<ex::NoiseBurst<true>>(st, 512) : render<ex::NoiseBurst<false>>(st, 512);
			for (std::size_t i = 256; i < y.size(); ++i) {
				expect(y[i]).to_equal(0.f);
			}
			const uint32_t drawn = st.noise;
			std::ignore = neon ? render<ex::NoiseBurst<true>>(st, 128) : render<ex::NoiseBurst<false>>(st, 128);
			expect(st.noise).to_equal(drawn);
		}
	});

	it("renders through a view rebuilt every block as through one view, to the level's rounding", _ {
		ex::NoiseBurstState per_block{};
		ex::NoiseBurstState whole{};
		ex::NoiseBurst<true>{per_block}.trigger(0.8f, 3000.f);
		ex::NoiseBurst<true>{whole}.trigger(0.8f, 3000.f);
		// A rebuilt view starts its lanes' levels afresh from lane 0's, so the products round differently.
		to_be_at_most(expect(worst(render<ex::NoiseBurst<true>>(per_block, 4096, 128),
		                           render<ex::NoiseBurst<true>>(whole, 4096, 4096))), 1e-6);
	});

	it("renders a length that is not a multiple of 4, four a step as one a step", _ {
		ex::MalletState neon_mallet{};
		ex::MalletState scalar_mallet{};
		ex::Mallet<true>{neon_mallet}.trigger(1.f, 300.f);
		ex::Mallet<false>{scalar_mallet}.trigger(1.f, 300.f);
		to_be_at_most(expect(worst(render<ex::Mallet<true>>(neon_mallet, 127 * 4, 127),
		                           render<ex::Mallet<false>>(scalar_mallet, 127 * 4, 127))), 1e-5);
		ex::ParticlesState neon_dust{};
		ex::ParticlesState scalar_dust{};
		ex::Particles<true>{neon_dust}.configure(0.05f, 1.f);
		ex::Particles<false>{scalar_dust}.configure(0.05f, 1.f);
		const std::vector<f32> a = render<ex::Particles<true>>(neon_dust, 127 * 8, 127);
		const std::vector<f32> b = render<ex::Particles<false>>(scalar_dust, 127 * 8, 127);
		for (std::size_t i = 0; i < a.size(); ++i) {
			expect(std::bit_cast<uint32_t>(a[i])).to_equal(std::bit_cast<uint32_t>(b[i]));
		}
	});
});
// clang-format on

DELUGE_SPEC(exciters_spec, exciters_spec_body)
