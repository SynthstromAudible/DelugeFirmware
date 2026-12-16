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

// The warp kernels against references in double, and each lane of a pack against the scalar kernel, bit for bit.

#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/output_warps.h"
#include "dsp/float/warp/phase_warps.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

// The spec's own float arithmetic rounds as written, as the kernels' does, so its twin built with unsafe-math float
// flags (warp_kernels_unsafe_math_spec) holds the kernels to the same results.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr std::array<uint32_t, 4> kPhase{uint32_t{0}, uint32_t{0x30000000}, uint32_t{0x80000000}, uint32_t{0xe0000000}};
constexpr std::array<f32, 4> kSignal{-1.f, -0.3f, 0.5f, 1.f};

/// The cycles @p phase stands for, in double.
[[nodiscard]] double cycles(uint32_t phase) {
	return static_cast<double>(phase) / 4294967296.0;
}

/// |a − b| in cycles, around the circle.
[[nodiscard]] double circle_distance(uint32_t a, uint32_t b) {
	const uint32_t d = a - b;
	return std::min(cycles(d), 1.0 - cycles(d));
}

template <std::size_t N>
[[nodiscard]] U32Pack<N> phases() {
	U32Pack<N> p;
	for (std::size_t i = 0; i < N; ++i) {
		p.set(i, kPhase[i]);
	}
	return p;
}
template <std::size_t N>
[[nodiscard]] Pack<f32, N> signals() {
	Pack<f32, N> s;
	for (std::size_t i = 0; i < N; ++i) {
		s.set(i, kSignal[i]);
	}
	return s;
}

} // namespace

// clang-format off
describe warp_kernels_spec_body("warp kernels", ${
	context("phase domain", _ {
		it("scales the increment by 1 + signal · depth, through zero", _ {
			const uint32_t inc = increment_of(0.01f);
			for (f32 s : kSignal) {
				const double expected = cycles(inc) * (1.0 + static_cast<double>(s) * 2.0);
				const uint32_t got = warp::fm_linear(inc, s, 2.f);
				const double got_signed = static_cast<double>(static_cast<int32_t>(got)) / 4294967296.0;
				expect(got_signed).to_be_within(1e-7).of(expected);
			}
		});
		it("adds signal · depth cycles to the phase", _ {
			for (std::size_t i = 0; i < 4; ++i) {
				const uint32_t got = warp::pm(kPhase[i], kSignal[i], 1.5f);
				expect(circle_distance(got, kPhase[i] + phase_of(kSignal[i] * 1.5f))).to_equal(0.0);
				const double target = cycles(kPhase[i]) + static_cast<double>(kSignal[i]) * 1.5;
				const auto target_phase = static_cast<uint32_t>(std::fmod(target + 8.0, 1.0) * 4294967296.0);
				expect(circle_distance(got, target_phase)).to_be_less_than(1e-7);
			}
		});
		it("sees a wrap and a rising crossing", _ {
			expect(warp::wrapped(uint32_t{0xfff00000}, uint32_t{0x00010000})).to_be_true();
			expect(warp::wrapped(uint32_t{0x00010000}, uint32_t{0x00020000})).to_be_false();
			expect(warp::rising(-0.1f, 0.2f)).to_be_true();
			expect(warp::rising(0.f, 0.2f)).to_be_true();
			expect(warp::rising(0.1f, 0.2f)).to_be_false();
			expect(warp::rising(0.1f, -0.2f)).to_be_false();
			expect(warp::sync_reset(uint32_t{1234}, true)).to_equal(uint32_t{0});
			expect(warp::sync_reset(uint32_t{1234}, false)).to_equal(uint32_t{1234});
		});
		it("squeezes the cycle into its first width and holds at 0 after", _ {
			expect(warp::pw_squeeze(uint32_t{0x20000000}, 0.5f, 2.f)).to_equal(uint32_t{0x40000000});
			expect(warp::pw_squeeze(uint32_t{0x90000000}, 0.5f, 2.f)).to_equal(uint32_t{0});
		});
		it("bends the cycle around a midpoint, continuous at both ends", _ {
			const f32 mid = 0.25f;
			const f32 rise = 0.5f / mid;
			const f32 fall = 0.5f / (1.f - mid);
			expect(warp::pw_asym(uint32_t{0x20000000}, mid, rise, fall)).to_equal(uint32_t{0x40000000});
			expect(warp::pw_asym(uint32_t{0x40000000}, mid, rise, fall)).to_equal(uint32_t{0x80000000});
			// The top of the cycle may round onto 1.0 and wrap to 0: the same point of a periodic wave.
			expect(circle_distance(warp::pw_asym(uint32_t{0xffffff00}, mid, rise, fall), uint32_t{0}))
			    .to_be_less_than(1e-6);
		});
		it("multiplies the phase by a whole and a fractional ratio, wrapped", _ {
			expect(warp::pw_harmonic(uint32_t{0x30000000}, uint32_t{3}, 0.f)).to_equal(uint32_t{0x90000000});
			const uint32_t got = warp::pw_harmonic(uint32_t{0x40000000}, uint32_t{1}, 0.5f);
			expect(circle_distance(got, uint32_t{0x60000000})).to_be_less_than(1e-7);
		});
		it("runs every lane as the scalar kernel, bit for bit", _ {
			const U32Pack<4> p = phases<4>();
			const Pack<f32, 4> s = signals<4>();
			const U32Pack<4> fm = warp::fm_linear(U32Pack<4>{increment_of(0.02f)}, s, Pack<f32, 4>{3.f});
			const U32Pack<4> pm = warp::pm(p, s, Pack<f32, 4>{0.7f});
			const U32Pack<4> sq = warp::pw_squeeze(p, Pack<f32, 4>{0.6f}, Pack<f32, 4>{1.f / 0.6f});
			const U32Pack<4> as =
			    warp::pw_asym(p, Pack<f32, 4>{0.3f}, Pack<f32, 4>{0.5f / 0.3f}, Pack<f32, 4>{0.5f / 0.7f});
			const U32Pack<4> ha = warp::pw_harmonic(p, U32Pack<4>{uint32_t{2}}, Pack<f32, 4>{0.25f});
			const U32Pack<4> sy = warp::sync_reset(p, warp::rising(Pack<f32, 4>{-0.5f}, s));
			for (std::size_t i = 0; i < 4; ++i) {
				expect(fm.get(i)).to_equal(warp::fm_linear(increment_of(0.02f), kSignal[i], 3.f));
				expect(pm.get(i)).to_equal(warp::pm(kPhase[i], kSignal[i], 0.7f));
				expect(sq.get(i)).to_equal(warp::pw_squeeze(kPhase[i], 0.6f, 1.f / 0.6f));
				expect(as.get(i)).to_equal(warp::pw_asym(kPhase[i], 0.3f, 0.5f / 0.3f, 0.5f / 0.7f));
				expect(ha.get(i)).to_equal(warp::pw_harmonic(kPhase[i], uint32_t{2}, 0.25f));
				expect(sy.get(i)).to_equal(warp::sync_reset(kPhase[i], warp::rising(-0.5f, kSignal[i])));
			}
		});
	});
	context("output domain", _ {
		it("multiplies for ring and AM", _ {
			expect(warp::ring(0.5f, -0.5f)).to_equal(-0.25f);
			expect(warp::am(0.5f, 0.5f, 1.f)).to_equal(0.75f);
			expect(warp::am(0.5f, -1.f, 1.f)).to_equal(0.f);
		});
		it("folds: identity inside ±1, a triangle outside", _ {
			for (f32 x : {-1.f, -0.5f, 0.f, 0.25f, 1.f}) {
				expect(warp::fold(x, 1.f)).to_be_within(1e-5f).of(x);
			}
			expect(warp::fold(0.75f, 2.f)).to_be_within(1e-5f).of(0.5f);
			expect(warp::fold(1.f, 3.f)).to_be_within(1e-5f).of(-1.f);
			expect(warp::fold(-0.75f, 2.f)).to_be_within(1e-5f).of(-0.5f);
		});
		it("drives into a soft clip that reaches ±1 at 1.5 and stays there", _ {
			expect(warp::drive(1.f, 1.5f)).to_be_within(1e-6f).of(1.f);
			expect(warp::drive(-1.f, 4.f)).to_be_within(1e-6f).of(-1.f);
			expect(warp::drive(0.1f, 1.f)).to_be_within(1e-6f).of(0.1f - ((4.f / 27.f) * 0.001f));
		});
		it("mixes dry into wet", _ {
			expect(warp::mix(1.f, 0.f, 0.25f)).to_equal(0.75f);
		});
		it("runs every lane as the scalar kernel, bit for bit", _ {
			const Pack<f32, 4> x = signals<4>();
			const Pack<f32, 4> m{0.3f};
			const Pack<f32, 4> g{5.5f};
			const Pack<f32, 4> r = warp::ring(x, m);
			const Pack<f32, 4> a = warp::am(x, m, Pack<f32, 4>{0.8f});
			const Pack<f32, 4> f = warp::fold(x, g);
			const Pack<f32, 4> d = warp::drive(x, g);
			const Pack<f32, 4> w = warp::mix(x, m, Pack<f32, 4>{0.4f});
			for (std::size_t i = 0; i < 4; ++i) {
				expect(r.get(i)).to_equal(warp::ring(kSignal[i], 0.3f));
				expect(a.get(i)).to_equal(warp::am(kSignal[i], 0.3f, 0.8f));
				expect(f.get(i)).to_equal(warp::fold(kSignal[i], 5.5f));
				expect(d.get(i)).to_equal(warp::drive(kSignal[i], 5.5f));
				expect(w.get(i)).to_equal(warp::mix(kSignal[i], 0.3f, 0.4f));
			}
		});
	});
	it("measures a phase difference as signed cycles, and moves toward a phase by a share of it", _ {
		expect(to_signed_unit(uint32_t{0x40000000U})).to_equal(0.25f);
		expect(to_signed_unit(uint32_t{0xC0000000U})).to_equal(-0.25f);
		expect(warp::toward(uint32_t{0x10000000U}, uint32_t{0x30000000U}, 0.5f)).to_equal(uint32_t{0x20000000U});
		expect(warp::toward(uint32_t{0xF0000000U}, uint32_t{0x10000000U}, 0.5f)).to_equal(uint32_t{0x00000000U}); // across the wrap
		expect(warp::toward(uint32_t{0x12345600U}, uint32_t{0x9abcde00U}, 0.f)).to_equal(uint32_t{0x12345600U});
	});
});
// clang-format on
DELUGE_SPEC(warp_kernels_spec, warp_kernels_spec_body)
