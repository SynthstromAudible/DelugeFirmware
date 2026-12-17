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

// The analog drums' small stages: fixed::Clip, fixed::Multiply and fixed::LeakyIntegrator, and fixed::DryWetBlend as
// MI's Mix.

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/fixed/filter/leaky_integrator.h"
#include "dsp/fixed/mix/dry_wet.h"
#include "dsp/fixed/shaping/clip.h"
#include "dsp/fixed/vca/multiply.h"

#include "analog_drum_kernel_records.h"
#include "analog_drum_spec_helpers.h"
#include "dsp/core/mono.h"
#include "reference_mi_drums.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <type_traits>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;
using namespace deluge::dsp::test::analog_drum;
namespace ref = deluge::dsp::test::mi_drums_ref;

namespace {

static_assert(processor_kernel<Clip<27>>);
static_assert(processor_kernel<Clip<31>>);
static_assert(mixer_kernel<fixed::Multiply<27>>);
static_assert(mixer_kernel<fixed::Multiply<31>>);
static_assert(processor_kernel<LeakyIntegrator>);
static_assert(!std::is_polymorphic_v<LeakyIntegrator>);

constexpr f32 kRate = 48000.F;

template <class K>
std::vector<typename K::value_type> process(Mono<K>& m, const std::vector<typename K::value_type>& in) {
	std::vector<typename K::value_type> out(in.size());
	for (std::size_t i = 0; i < in.size(); i += 128) {
		const std::size_t n = std::min<std::size_t>(128, in.size() - i);
		m.render_block(std::span{in}.subspan(i, n), std::span{out}.subspan(i, n));
	}
	return out;
}

template <class K>
std::vector<typename K::value_type> mix(Mono<K>& m, const std::vector<typename K::value_type>& a,
                                        const std::vector<typename K::value_type>& b) {
	std::vector<typename K::value_type> out(a.size());
	for (std::size_t i = 0; i < a.size(); i += 128) {
		const std::size_t n = std::min<std::size_t>(128, a.size() - i);
		m.render_block(std::span{a}.subspan(i, n), std::span{b}.subspan(i, n), std::span{out}.subspan(i, n));
	}
	return out;
}

/// @brief MI's tone coefficient (lp_coefficient_, /32768) as the cutoff the forward-Euler mapping gives it.
f32 tone_hz(int32_t coefficient) {
	return static_cast<f32>(coefficient / 32768.0 * 48000.0 / (2.0 * std::numbers::pi));
}

/// @brief A drum-like drive in MI units: stmlib noise under a decaying half-scale pulse, quiet enough that MI's
/// own int32 product (x − y) × c stays in range at its brightest tone.
std::vector<int32_t> drive(std::size_t n) {
	ref::StmlibRandom r;
	std::vector<int32_t> x(n);
	double pulse = 16384.0;
	for (int32_t& v : x) {
		v = static_cast<int32_t>(pulse) + r.next() / 4;
		pulse *= 0.999;
	}
	return x;
}

constexpr std::array<int32_t, 4> kTone{512, 6656, 25088, 49661};

/// @brief Words at the edges of a Q<n> and of int32: ±2^n and their neighbours, held to int32 (so at n = 31 the
/// +2^n entry is INT32_MAX).
std::vector<int32_t> edge_words(int n) {
	const int64_t p = int64_t{1} << n;
	const auto word = [](int64_t v) { return static_cast<int32_t>(std::clamp<int64_t>(v, INT32_MIN, INT32_MAX)); };
	std::vector<int32_t> w{INT32_MIN, INT32_MIN + 1, word(-p), word(-p + 1),  -2,        -1,         0,          1,
	                       2,         word(p - 1),   word(p),  INT32_MAX - 1, INT32_MAX, 0x12345678, -0x0ABCDEF1};
	return w;
}

} // namespace

// clang-format off
describe fixed_drum_stages_spec_body("the drums' small stages", ${
	it("Clip bounds both ways", _ {
		const Q<27> ceiling = q<27>(32767.0 / 32768.0);
		std::vector<Q<27>> in;
		for (const int32_t w : edge_words(27)) {
			in.push_back(Q<27>::from_raw(w));
		}
		Mono<Clip<27>> uni{{.ceiling = ceiling, .mode = ClipMode::UNIPOLAR}};
		Mono<Clip<27>> bi{{.ceiling = ceiling, .mode = ClipMode::BIPOLAR}};
		const std::vector<Q<27>> u = process(uni, in);
		const std::vector<Q<27>> b = process(bi, in);
		for (std::size_t i = 0; i < in.size(); ++i) {
			expect(u[i]).to_equal(std::clamp(in[i], Q<27>{}, ceiling));
			expect(b[i]).to_equal(std::clamp(in[i], neg_sat(ceiling), ceiling));
		}
	});

	it("Multiply is a rounded product", _ {
		auto check = [&]<int N>() {
			const std::vector<int32_t> words = edge_words(N);
			std::vector<Q<N>> a;
			std::vector<Q<N>> g;
			for (const int32_t x : words) {
				for (const int32_t y : words) {
					a.push_back(Q<N>::from_raw(x));
					g.push_back(Q<N>::from_raw(y));
				}
			}
			Mono<fixed::Multiply<N>> m;
			const std::vector<Q<N>> out = mix(m, a, g);
			for (std::size_t i = 0; i < out.size(); ++i) {
				// The product rounds half up at Q(2N − 31), then saturates into Q<N>.
				const auto p = static_cast<long double>(a[i].raw()) * g[i].raw();
				const auto at = std::floor(p / std::ldexp(1.0L, 31) + 0.5L);
				const long double want = std::clamp(at * std::ldexp(1.0L, 31 - N), -2147483648.0L, 2147483647.0L);
				expect(static_cast<long double>(out[i].raw())).to_equal(want);
			}
		};
		check.template operator()<27>();
		check.template operator()<31>();
	});

	it("LeakyIntegrator matches an exact model of MI's tone filter within 2 LSB", _ {
		const std::vector<int32_t> x = drive(24000);
		std::vector<Q<27>> in(x.size());
		std::ranges::transform(x, in.begin(), from_mi);
		for (const int32_t c : kTone) {
			Mono<LeakyIntegrator> m{{.cutoff_hz = tone_hz(c), .sample_rate = kRate}};
			const std::vector<Q<27>> out = process(m, in);
			double y = 0.0;
			double worst = 0.0;
			for (std::size_t i = 0; i < x.size(); ++i) {
				y += (x[i] - y) * (c / 32768.0);
				worst = std::max(worst, std::fabs(mi_units(out[i]) - y));
			}
			to_be_at_most(expect(worst), 2.0);
		}
	});

	it("LeakyIntegrator truncated to MI's word matches MI's tone filter within 2 LSB", _ {
		const std::vector<int32_t> x = drive(24000);
		std::vector<Q<27>> in(x.size());
		std::ranges::transform(x, in.begin(), from_mi);
		for (const int32_t c : kTone) {
			Mono<LeakyIntegrator> m{{.cutoff_hz = tone_hz(c), .sample_rate = kRate, .truncate_bits = 12}};
			const std::vector<Q<27>> out = process(m, in);
			int32_t y = 0;
			double worst = 0.0;
			for (std::size_t i = 0; i < x.size(); ++i) {
				y += (x[i] - y) * c >> 15;
				worst = std::max(worst, std::fabs(mi_units(out[i]) - y));
			}
			to_be_at_most(expect(worst), 2.0);
		}
	});

	// stmlib's Mix weights the dry side by (65535 − balance)/65536 and floors, 1 to 1.5 LSB under the exact blend:
	// MI's truncation, judged on the assembled FM drum. Per sample, the blend is held to the exact form.
	it("the crossfade (DryWetBlend) matches Mix's exact form within 1 LSB", _ {
		const std::array<int16_t, 7> samples{-32768, -32767, -12345, 0, 1, 23456, 32767};
		for (const uint16_t balance : {uint16_t{0}, uint16_t{1}, uint16_t{16384}, uint16_t{40000}, uint16_t{65535}}) {
			Mono<DryWetBlend> blend{{.level = Q<31>::from_raw(static_cast<int32_t>(uint32_t{balance} << 15U))}};
			for (const int16_t a : samples) {
				for (const int16_t b : samples) {
					const std::vector<Q<31>> out = mix(blend, {Q<31>::from_raw(a * kLsbQ31)}, {Q<31>::from_raw(b * kLsbQ31)});
					const double t = balance / 65536.0;
					const double want = a * (1.0 - t) + b * t;
					to_be_at_most(expect(std::fabs(mi_units(out[0]) - want)), 1.0);
				}
			}
		}
	});

	it("records", _ {
		const std::vector<int32_t> x = drive(4800);
		std::vector<Q<27>> in(x.size());
		std::ranges::transform(x, in.begin(), from_mi);
		Mono<Clip<27>> clip{{.ceiling = q<27>(0.75), .mode = ClipMode::BIPOLAR}};
		expect(digest(raws<27>(process(clip, in)))).to_equal(records::kClip27);
		Mono<fixed::Multiply<27>> mul;
		std::vector<Q<27>> g(in.rbegin(), in.rend());
		expect(digest(raws<27>(mix(mul, in, g)))).to_equal(records::kMultiply27);
		Mono<LeakyIntegrator> lp{{.cutoff_hz = 900.F, .sample_rate = 44100.F}};
		expect(digest(raws<27>(process(lp, in)))).to_equal(records::kLeakyIntegrator);
	});
});
// clang-format on

DELUGE_SPEC(fixed_drum_stages_spec, fixed_drum_stages_spec_body)
