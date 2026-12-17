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

// fixed::ExpoDecay: idle, triggered, on time, done; and against the FM drum's envelopes as MI computes them.

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/fixed/envelope/expo_decay.h"

#include "analog_drum_kernel_records.h"
#include "analog_drum_spec_helpers.h"
#include "dsp/core/mono.h"
#include "dsp/fixed/tables/decay_small.h"
#include "reference_mi_drums.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

#include "reference_mi_drums_tables.h"

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;
using namespace deluge::dsp::test::analog_drum;
namespace ref = deluge::dsp::test::mi_drums_ref;

namespace {

static_assert(generator_kernel<ExpoDecay>);
static_assert(!std::is_polymorphic_v<ExpoDecay>);

constexpr f32 kRate = 48000.F;

std::vector<Q<31>> render(Mono<ExpoDecay>& m, std::size_t n) {
	std::vector<Q<31>> out(n);
	for (std::size_t i = 0; i < n; i += 128) {
		m.render_block(std::span{out}.subspan(i, std::min<std::size_t>(128, n - i)));
	}
	return out;
}

/// @brief The curve's level at x of the decay, as MI's table was generated: 1 − (1 − e^(−4x))/(1 − e^(−4·255/256)),
/// flat at 0 over its last 256th.
double level_at(double x) {
	const double top = 1.0 - std::exp(-4.0 * 255.0 / 256.0);
	return std::max(0.0, 1.0 - (1.0 - std::exp(-4.0 * std::min(x, 255.0 / 256.0))) / top);
}

/// @brief MI's envelope increment as a decay time at 48 kHz.
f32 time_of(uint32_t increment) {
	return static_cast<f32>(4294967296.0 / (static_cast<double>(increment) * 48000.0));
}

} // namespace

// clang-format off
describe fixed_expo_decay_spec_body("fixed::ExpoDecay, MI's FM drum envelope", ${
	it("idle is silent and a trigger starts at 1", _ {
		Mono<ExpoDecay> m{{.time_s = 0.5F, .sample_rate = kRate}};
		for (const Q<31> y : render(m, 256)) {
			expect(y).to_equal(Q<31>{});
		}
		m.on<&ExpoDecay::trigger_at>(uint32_t{7});
		const std::vector<Q<31>> out = render(m, 16);
		expect(out[6]).to_equal(Q<31>{});
		expect(mi_units(out[7])).to_be_greater_than(0.999 * 32768.0);
	});

	it("two triggers in one block both land", _ {
		Mono<ExpoDecay> m{{.time_s = 0.001F, .sample_rate = kRate}};
		m.on<&ExpoDecay::trigger_at>(uint32_t{100});
		m.on<&ExpoDecay::trigger_at>(uint32_t{5});
		const std::vector<Q<31>> out = render(m, 128);
		expect(out[4]).to_equal(Q<31>{});
		expect(mi_units(out[5])).to_be_greater_than(0.9 * 32768.0);
		expect(mi_units(out[99])).to_be_less_than(0.5 * 32768.0);
		expect(mi_units(out[100])).to_be_greater_than(0.9 * 32768.0);
	});

	it("it reaches −20 dB on time", _ {
		for (const f32 t : {0.01F, 0.2F, 1.5F}) {
			Mono<ExpoDecay> m{{.time_s = t, .sample_rate = kRate}};
			m.on<&ExpoDecay::trigger_at>(uint32_t{0});
			const std::vector<Q<31>> out = render(m, static_cast<std::size_t>(t * kRate) + 16);
			std::size_t k = 0;
			while (k < out.size() && mi_units(out[k]) > 0.1 * 32768.0) {
				++k;
			}
			double x = 0.0;
			while (level_at(x) > 0.1) {
				x += 1e-6;
			}
			const double want = x * static_cast<double>(t) * kRate;
			to_be_at_most(expect(std::fabs(static_cast<double>(k) - want)), std::max(0.01 * want, 1.0));
		}
	});

	it("it holds at 0 once done", _ {
		Mono<ExpoDecay> m{{.time_s = 0.01F, .sample_rate = kRate}};
		m.on<&ExpoDecay::trigger_at>(uint32_t{0});
		const std::vector<Q<31>> out = render(m, 4800);
		for (std::size_t i = 480; i < out.size(); ++i) {
			expect(out[i]).to_equal(Q<31>{});
		}
	});

	it("is not the library's gentler decay curve", _ {
		// Recorded so the choice of a table of its own stays deliberate: kDecaySmall4 is e^(−4x) unnormalised.
		bool same = true;
		for (std::size_t i = 0; i < 257; ++i) {
			same = same && std::abs(int{tables::kDecaySmall4[i]} - (65535 - int{ref::lut_env_expo[i]})) <= 1;
		}
		expect(same).to_be_false();
	});

	it("matches MI's FM envelopes within 2 LSB", _ {
		std::vector<uint32_t> increments{4473924};
		for (const uint16_t decay : {uint16_t{0}, uint16_t{32768}, uint16_t{65535}}) {
			increments.push_back(ref::FmDrum::ComputeEnvelopeIncrement(16384 + (decay >> 1)));
			increments.push_back(ref::FmDrum::ComputeEnvelopeIncrement(8192 + (decay >> 2)));
		}
		for (const uint32_t inc : increments) {
			Mono<ExpoDecay> m{{.time_s = time_of(inc), .sample_rate = kRate}};
			m.on<&ExpoDecay::trigger_at>(uint32_t{0});
			const std::vector<Q<31>> out = render(m, 48000);
			uint32_t phase = 0;
			double worst = 0.0;
			for (const Q<31> y : out) {
				phase += inc;
				if (phase < inc) {
					phase = 0xFFFFFFFF;
				}
				const double want = (65535 - ref::Interpolate824(ref::lut_env_expo, phase)) / 2.0;
				worst = std::max(worst, std::fabs(mi_units(y) - want));
			}
			to_be_at_most(expect(worst), 2.0);
		}
	});

	it("records", _ {
		Mono<ExpoDecay> m{{.time_s = 0.05F, .sample_rate = 44100.F}};
		m.on<&ExpoDecay::trigger_at>(uint32_t{3});
		const std::vector<Q<31>> out = render(m, 4800);
		expect(digest(raws<31>(out))).to_equal(records::kExpoDecay);
	});
});
// clang-format on

DELUGE_SPEC(fixed_expo_decay_spec, fixed_expo_decay_spec_body)
