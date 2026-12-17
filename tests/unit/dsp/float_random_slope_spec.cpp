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

// fp::RandomSlope: the layered drum's random modulator. Its target changes exactly where its phase crosses 0, mid-ramp,
// so the output jumps there and where the phase wraps, and ramps between; rate 0 holds; trigger(offset) restarts it at
// mid-ramp; its output stays within its input's range; NaN settings clamp; every Poly lane equals its Mono bit for
// bit; its output is pinned by digest.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/mod/random_slope.h"

#include "float_kernel_records.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "layered_drum_spec_helpers.h"
#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::test::layered_drum;
namespace macro = deluge::dsp::test::macro;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using Slope = fp::RandomSlope;
static_assert(processor_kernel<Slope> && poly_kernel<Slope>);

struct Trace {
	std::vector<f32> out;
	std::vector<f32> phase_before; ///< The phase each sample read.
	std::vector<f32> next_after;   ///< The target after each sample.
};

/// @p x through a Mono slope at @p rate, one sample at a time, with the phase and target it shows.
[[nodiscard]] Trace trace(f32 rate, const std::vector<f32>& x) {
	Mono<Slope> mono{Slope::Settings{.rate = rate}};
	Trace t;
	for (const f32 v : x) {
		t.phase_before.push_back(mono.state().phase);
		t.out.push_back(process(mono, std::vector<f32>{v}, 1)[0]);
		t.next_after.push_back(mono.state().next);
	}
	return t;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_random_slope_spec_body("fp::RandomSlope", ${
	fp::FlushToZero ftz;
	it("the target changes exactly where the phase crosses 0", _ {
		const auto x = noise(2000, 1);
		const Trace t = trace(0.0123f, x);
		int crossings = 0;
		for (std::size_t i = 1; i < x.size(); ++i) {
			const f32 now = t.phase_before[i];
			const f32 after = i + 1 < x.size() ? t.phase_before[i + 1] : now;
			const bool crossed = now < 0.f && after >= 0.f && after < 0.5f;
			if (i + 1 < x.size()) {
				expect(t.next_after[i] != t.next_after[i - 1]).to_equal(crossed);
				if (crossed) {
					expect(t.next_after[i]).to_equal(x[i]); // the input of the crossing sample
					++crossings;
				}
			}
		}
		expect(crossings).to_be_greater_than(20);
	});
	it("the output jumps where the phase crosses 0 and where it wraps, and ramps between", _ {
		// Across a cycle the ramp runs from prev toward next, the targets move on at
		// the crossing (a jump from (prev + next)/2 to (next + new)/2), and at the wrap the ramp, at the new target,
		// restarts from prev, the target before it.
		constexpr f32 kRate = 0.01f;
		const auto x = noise(4000, 2);
		const Trace t = trace(kRate, x);
		int jumps = 0;
		for (std::size_t i = 1; i + 1 < x.size(); ++i) {
			const f32 step = std::fabs(t.out[i + 1] - t.out[i]);
			const bool crossed = t.phase_before[i] < 0.f && t.phase_before[i + 1] >= 0.f;
			const bool wrapped = t.phase_before[i + 1] < t.phase_before[i];
			if (crossed || wrapped) {
				jumps += step > (2.f * kRate) ? 1 : 0;
			}
			else {
				to_be_at_most(expect(step), (2.f * kRate) + 1e-6f); // the ramp moves at most |next − prev|·rate
			}
		}
		expect(jumps).to_be_greater_than(40);
	});
	it("rate 0 holds", _ {
		const auto y = trace(0.f, noise(1000, 3)).out;
		expect(std::ranges::all_of(y, [&](f32 v) { return v == y[0]; })).to_be_true();
	});
	it("trigger(offset) restarts at mid-ramp", _ {
		for (const uint32_t k : {0U, 13U, 127U, 200U}) {
			Mono<Slope> mono{Slope::Settings{.rate = 0.0037f}};
			static_cast<void>(process(mono, noise(333, 4)));
			mono.on<&Slope::trigger>(k);
			const auto x = noise(256, 5);
			std::vector<f32> y = process(mono, std::vector<f32>(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(std::min<uint32_t>(k, 256))));
			if (k >= 256) {
				continue;
			}
			const f32 prev = mono.state().prev;
			const f32 next = mono.state().next;
			const f32 at = process(mono, std::vector<f32>{x[k]}, 1)[0];
			expect(at).to_equal(((next - prev) * 0.5f) + prev); // the phase at 0: half way
			expect(mono.state().phase).to_equal(2.f * 0.0037f);
		}
	});
	it("output stays within the input's range", _ {
		std::vector<f32> x = noise(100000, 6);
		for (f32& v : x) {
			v = 0.25f + (0.5f * v); // [−0.25, 0.75)
		}
		for (const f32 rate : {0.0001f, 0.01f, 0.3f, 0.49f}) {
			const auto y = trace(rate, x).out;
			expect(std::ranges::all_of(y, [](f32 v) { return v >= -0.25f && v <= 0.75f; })).to_be_true();
		}
	});
	it("a NaN noise sample is taken as 0, not passed on", _ {
		auto x = noise(4000, 22);
		for (std::size_t i = 0; i < x.size(); i += 37) {
			x[i] = std::numeric_limits<f32>::quiet_NaN();
		}
		expect(macro::bounded(trace(0.02f, x).out, 1.f)).to_be_true();
	});
	it("NaN settings clamp", _ {
		const auto y = trace(std::numeric_limits<f32>::quiet_NaN(), noise(1000, 7)).out;
		expect(macro::bounded(y, 1.f)).to_be_true();
		const auto z = trace(1e9f, noise(1000, 7)).out;
		expect(macro::bounded(z, 1.f)).to_be_true();
	});
	it("steps each Poly lane exactly as Mono, each lane with its own noise", _ {
		macro::expect_processor_lanes_equal_mono<Slope, 4>(
		    self,
		    [](std::size_t l, std::size_t b) {
			    return Slope::Settings{.rate = 0.002f + (0.03f * static_cast<f32>(l)) + (0.004f * static_cast<f32>(b))};
		    },
		    [](std::size_t l, std::size_t i) {
			    return std::sin(static_cast<f32>((i * 7919U) + (l * 104729U)) * 0.001f);
		    }, 64, 6);
	});
	it("matches its records", _ {
		Mono<Slope> mono{Slope::Settings{.rate = 0.0071f}};
		std::vector<f32> y = process(mono, noise(1024, 8));
		mono.on<&Slope::trigger>(40U);
		mono.configure({.rate = 0.02f});
		const auto z = process(mono, noise(512, 9));
		y.insert(y.end(), z.begin(), z.end());
		expect(digest(y)).to_equal(records::kRandomSlope);
	});
});
// clang-format on

DELUGE_SPEC(float_random_slope_spec, float_random_slope_spec_body)
