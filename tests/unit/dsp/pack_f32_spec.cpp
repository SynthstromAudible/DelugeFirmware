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

// Pack<f32, N>: every operation equals its scalar counterpart lane by lane, bit for bit, at N = 2 and 4, under
// flush-to-zero; mul_add fuses exactly when kFusedMulAdd says so; the transpose is its own inverse.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/recip_estimate.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>

#include "dsp/core/sample.h"

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written, as the pack's does, so its twin built with unsafe-math float
// flags (pack_f32_unsafe_math_spec) compares each lane against IEEE order. The headers above pin themselves.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

[[nodiscard]] uint32_t bits(f32 x) {
	return std::bit_cast<uint32_t>(x);
}

/// The corner values, which the operands and the corner-pair trials draw from.
constexpr std::array<f32, 8> kCorners{0.f, -0.f, 1e-40f, -1e-40f, 1.f, -1.f, 3.0e38f, -3.0e38f};

/// Operands: signed zeros, denormals (which flush), ±1, near-overflow and seeded noise over ±4.
template <std::size_t N>
[[nodiscard]] std::array<Pack<f32, N>, 3> operands(uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-4.f, 4.f};
	std::array<Pack<f32, N>, 3> r{};
	for (std::size_t k = 0; k < 3; ++k) {
		for (std::size_t i = 0; i < N; ++i) {
			r[k].set(i, (seed % 2 == 0) ? kCorners[(seed + k * 3 + i) % kCorners.size()] : d(rng));
		}
	}
	return r;
}

template <std::size_t N, class Op, class Scalar>
void expect_lanewise(auto& self, Op op, Scalar scalar) {
	for (uint32_t seed = 0; seed < 64; ++seed) {
		const auto [a, b, c] = operands<N>(seed);
		const Pack<f32, N> r = op(a, b, c);
		for (std::size_t i = 0; i < N; ++i) {
			expect(bits(r.get(i))).to_equal(bits(scalar(a.get(i), b.get(i), c.get(i))));
		}
	}
	// Every ordered triple of corners in every lane, so the ties (+0, -0), (-0, +0), a denormal against the other
	// sign's and against zero meet whatever the operands' stride.
	for (const f32 x : kCorners) {
		for (const f32 y : kCorners) {
			for (const f32 z : kCorners) {
				const Pack<f32, N> r = op(Pack<f32, N>{x}, Pack<f32, N>{y}, Pack<f32, N>{z});
				for (std::size_t i = 0; i < N; ++i) {
					expect(bits(r.get(i))).to_equal(bits(scalar(x, y, z)));
				}
			}
		}
	}
}

template <std::size_t N>
void pack_specs(auto& self) {
	// clang-format off
	it("adds, subtracts and multiplies lane by lane", _ {
		expect_lanewise<N>(self, [](auto a, auto b, auto) { return a + b; }, [](f32 a, f32 b, f32) { return a + b; });
		expect_lanewise<N>(self, [](auto a, auto b, auto) { return a - b; }, [](f32 a, f32 b, f32) { return a - b; });
		expect_lanewise<N>(self, [](auto a, auto b, auto) { return a * b; }, [](f32 a, f32 b, f32) { return a * b; });
	});
	it("multiply-adds as the scalar mul_add does", _ {
		expect_lanewise<N>(self, [](auto a, auto b, auto c) { return mul_add(a, b, c); },
		                   [](f32 a, f32 b, f32 c) { return mul_add(a, b, c); });
	});
	it("takes min, max, abs and selects lane by lane", _ {
		expect_lanewise<N>(self, [](auto a, auto b, auto) { return min(a, b); }, [](f32 a, f32 b, f32) { return min(a, b); });
		expect_lanewise<N>(self, [](auto a, auto b, auto) { return max(a, b); }, [](f32 a, f32 b, f32) { return max(a, b); });
		expect_lanewise<N>(self, [](auto a, auto, auto) { return abs(a); }, [](f32 a, f32, f32) { return deluge::dsp::abs(a); });
		expect_lanewise<N>(self, [](auto a, auto b, auto c) { return select(a < b, c, a); },
		                   [](f32 a, f32 b, f32 c) { return select(a < b, c, a); });
	});
	it("truncates non-negative values lane by lane as the scalar form does, and to the floor", _ {
		std::mt19937 rng{3};
		std::uniform_real_distribution<f32> d{0.f, 2100.f};
		for (int round = 0; round < 64; ++round) {
			Pack<f32, N> x{};
			for (std::size_t i = 0; i < N; ++i) {
				x.set(i, round < 2 ? (round == 0 ? 0.f : 8388607.f) : (round % 3 == 0 ? std::floor(d(rng)) : d(rng)));
			}
			const Pack<f32, N> got = trunc_nonnegative(x);
			for (std::size_t i = 0; i < N; ++i) {
				expect(bits(got.get(i))).to_equal(bits(trunc_nonnegative(x.get(i))));
				expect(bits(got.get(i))).to_equal(bits(std::floor(x.get(i))));
			}
		}
	});
	it("sums its lanes in lane order", _ {
		const auto [a, b, c] = operands<N>(7);
		f32 expected = a.get(0);
		for (std::size_t i = 1; i < N; ++i) {
			expected = expected + a.get(i);
		}
		expect(bits(sum(a))).to_equal(bits(expected));
	});
	it("gathers one table entry per lane", _ {
		std::array<f32, 16> table{};
		for (std::size_t i = 0; i < table.size(); ++i) {
			table[i] = 0.5f * static_cast<f32>(i) - 3.f;
		}
		Pack<f32, N> index{};
		for (std::size_t i = 0; i < N; ++i) {
			index.set(i, static_cast<f32>((i * 5) % table.size()));
		}
		const Pack<f32, N> got = gather(table.data(), index);
		for (std::size_t i = 0; i < N; ++i) {
			expect(bits(got.get(i))).to_equal(bits(gather(table.data(), index.get(i))));
		}
	});
	it("scatter stores each lane at its index", _ {
		std::array<f32, 8> a{};
		constexpr std::array<f32, 4> kIndex{3.f, 0.f, 2.f, 1.f};
		Pack<f32, N> index{};
		Pack<f32, N> value{};
		for (std::size_t i = 0; i < N; ++i) {
			index.set(i, kIndex[i]);
			value.set(i, 10.f + static_cast<f32>(i));
		}
		scatter(a.data(), index, value);
		for (std::size_t slot = 0; slot < a.size(); ++slot) {
			f32 want = 0.f;
			for (std::size_t i = 0; i < N; ++i) {
				if (static_cast<std::size_t>(kIndex[i]) == slot) {
					want = 10.f + static_cast<f32>(i);
				}
			}
			expect(bits(a[slot])).to_equal(bits(want));
		}
	});
	it("scatter then gather round-trips", _ {
		std::array<f32, 16> a{};
		const auto [value, unused_b, unused_c] = operands<N>(5);
		Pack<f32, N> index{};
		for (std::size_t i = 0; i < N; ++i) {
			index.set(i, static_cast<f32>((i * 7 + 2) % a.size()));
		}
		scatter(a.data(), index, value);
		const Pack<f32, N> back = gather(a.data(), index);
		for (std::size_t i = 0; i < N; ++i) {
			expect(bits(back.get(i))).to_equal(bits(value.get(i)));
		}
	});
	it("takes each lane's reciprocal exactly as the scalar reciprocal does", _ {
		std::mt19937 rng{17};
		std::uniform_real_distribution<f32> mantissa{1.f, 2.f};
		std::uniform_int_distribution<int> exponent{-60, 60};
		for (int round = 0; round < 4096; ++round) {
			Pack<f32, N> x{};
			for (std::size_t i = 0; i < N; ++i) {
				const f32 m = (round + static_cast<int>(i)) % 2 == 0 ? mantissa(rng) : -mantissa(rng);
				x.set(i, std::ldexp(m, exponent(rng)));
			}
			const Pack<f32, N> r = reciprocal(x);
			for (std::size_t i = 0; i < N; ++i) {
				expect(bits(r.get(i))).to_equal(bits(reciprocal(x.get(i))));
			}
		}
		for (const f32 corner : {0.f, -0.f, 1e-40f, std::numeric_limits<f32>::infinity(), 3.0e38f, 1.f}) {
			const Pack<f32, N> r = reciprocal(Pack<f32, N>{corner});
			for (std::size_t i = 0; i < N; ++i) {
				expect(bits(r.get(i))).to_equal(bits(reciprocal(corner)));
			}
		}
	});
	it("takes each lane's rsqrt exactly as the scalar rsqrt does", _ {
		std::mt19937 rng{19};
		std::uniform_real_distribution<f32> mantissa{1.f, 2.f};
		std::uniform_int_distribution<int> exponent{-60, 60};
		for (int round = 0; round < 4096; ++round) {
			Pack<f32, N> x{};
			for (std::size_t i = 0; i < N; ++i) {
				x.set(i, std::ldexp(mantissa(rng), exponent(rng)));
			}
			const Pack<f32, N> r = rsqrt(x);
			for (std::size_t i = 0; i < N; ++i) {
				expect(bits(r.get(i))).to_equal(bits(rsqrt(x.get(i))));
			}
		}
		for (const f32 corner : {0.f, -0.f, 1e-40f, -1.f, std::numeric_limits<f32>::infinity(), 3.0e38f, 1.f}) {
			const Pack<f32, N> r = rsqrt(Pack<f32, N>{corner});
			for (std::size_t i = 0; i < N; ++i) {
				expect(bits(r.get(i))).to_equal(bits(rsqrt(corner)));
			}
		}
	});
	it("lane_index counts lanes", _ {
		const Pack<f32, N> l = lane_index<Pack<f32, N>>();
		for (std::size_t i = 0; i < N; ++i) {
			expect(l.get(i)).to_equal(static_cast<f32>(i));
		}
	});
	it("max_lane picks the largest", _ {
		constexpr std::array<f32, 4> kValues{1.f, 7.f, -3.f, 2.f};
		Pack<f32, N> x{};
		f32 want = kValues[0];
		for (std::size_t i = 0; i < N; ++i) {
			x.set(i, kValues[i]);
			want = kValues[i] > want ? kValues[i] : want;
		}
		expect(max_lane(x)).to_equal(want);
	});
	it("reports whether any lane of a mask is set", _ {
		Pack<f32, N> a{0.f};
		expect(any(a > Pack<f32, N>{0.f})).to_be_false();
		a.set(N - 1, 1.f);
		const Mask<N> m = a > Pack<f32, N>{0.f};
		expect(any(m)).to_be_true();
		for (std::size_t i = 0; i < N; ++i) {
			expect(m.get(i)).to_equal(i == N - 1);
		}
	});
	it("reports any for every single-lane pattern and for none", _ {
		const Pack<f32, N> zero{0.f};
		expect(any(Pack<f32, N>{0.f} > zero)).to_be_false();
		for (std::size_t set = 0; set < N; ++set) {
			Pack<f32, N> a{0.f};
			a.set(set, 1.f);
			expect(any(a > zero)).to_be_true();
		}
	});
	it("ands two masks lane by lane", _ {
		Pack<f32, N> a{0.f}, b{0.f};
		for (std::size_t i = 0; i < N; ++i) {
			a.set(i, static_cast<f32>(i % 2));
			b.set(i, static_cast<f32>((i / 2) % 2));
		}
		const Mask<N> both = (a > Pack<f32, N>{0.5f}) & (b > Pack<f32, N>{0.5f});
		for (std::size_t i = 0; i < N; ++i) {
			expect(both.get(i)).to_equal((i % 2 == 1) && ((i / 2) % 2 == 1));
		}
	});
	it("moves lanes up and down with zeros in, and broadcasts a lane", _ {
		Pack<f32, N> a{};
		for (std::size_t l = 0; l < N; ++l) {
			a.set(l, static_cast<f32>(l + 1));
		}
		const auto up = shift_up<1>(a);
		const auto down = shift_down<1>(a);
		const auto last = broadcast<N - 1>(a);
		for (std::size_t l = 0; l < N; ++l) {
			expect(up.get(l)).to_equal(l == 0 ? 0.f : static_cast<f32>(l));
			expect(down.get(l)).to_equal(l == N - 1 ? 0.f : static_cast<f32>(l + 2));
			expect(last.get(l)).to_equal(static_cast<f32>(N));
			expect(shift_up<0>(a).get(l)).to_equal(a.get(l));
			expect(shift_down<0>(a).get(l)).to_equal(a.get(l));
		}
		if constexpr (N == 4) {
			const auto up3 = shift_up<3>(a);
			const auto down2 = shift_down<2>(a);
			const auto first = broadcast<0>(a);
			expect(std::array{up3.get(0), up3.get(1), up3.get(2), up3.get(3)}).to_equal(std::array{0.f, 0.f, 0.f, 1.f});
			expect(std::array{down2.get(0), down2.get(1), down2.get(2), down2.get(3)})
			    .to_equal(std::array{3.f, 4.f, 0.f, 0.f});
			expect(first.get(3)).to_equal(1.f);
		}
	});

	it("transposes and transposes back", _ {
		std::array<Pack<f32, N>, N> m{};
		for (std::size_t r = 0; r < N; ++r) {
			for (std::size_t c = 0; c < N; ++c) {
				m[r].set(c, static_cast<f32>((r * 10) + c));
			}
		}
		auto t = m;
		transpose(t);
		for (std::size_t r = 0; r < N; ++r) {
			for (std::size_t c = 0; c < N; ++c) {
				expect(t[r].get(c)).to_equal(m[c].get(r));
			}
		}
		transpose(t);
		for (std::size_t r = 0; r < N; ++r) {
			for (std::size_t c = 0; c < N; ++c) {
				expect(t[r].get(c)).to_equal(m[r].get(c));
			}
		}
	});
	// clang-format on
}

} // namespace

// clang-format off
describe pack_f32_spec_body("Pack<f32, N>", ${
	fp::FlushToZero ftz;
	it("flushes a denormal to zero in the scalar reference", _ {
		volatile f32 tiny = 1e-30f;
		expect(bits(tiny * 1e-10f)).to_equal(bits(0.f));
	});
	it("keeps a denormal's bits through min and max, as the device's compare and select do", _ {
		volatile f32 stored = -1e-40f;
		const f32 tiny = stored;
		const f32 zero = 0.f;
		expect(bits(max(tiny, zero))).to_equal(bits(tiny));
		expect(bits(min(tiny, zero))).to_equal(bits(tiny));
		for (std::size_t i = 0; i < 4; ++i) {
			expect(bits(max(Pack<f32, 4>{tiny}, Pack<f32, 4>{zero}).get(i))).to_equal(bits(tiny));
			expect(bits(min(Pack<f32, 4>{tiny}, Pack<f32, 4>{zero}).get(i))).to_equal(bits(tiny));
		}
		for (std::size_t i = 0; i < 2; ++i) {
			expect(bits(max(Pack<f32, 2>{tiny}, Pack<f32, 2>{zero}).get(i))).to_equal(bits(tiny));
			expect(bits(min(Pack<f32, 2>{tiny}, Pack<f32, 2>{zero}).get(i))).to_equal(bits(tiny));
		}
	});
	it("fuses mul_add exactly when kFusedMulAdd", _ {
		const f32 b = 1.0f + 0x1p-23f;
		const f32 a = -(1.0f + 0x1p-22f);
		expect(bits(mul_add(a, b, b))).to_equal(bits(kFusedMulAdd ? std::fma(b, b, a) : a + (b * b)));
	});
	it("fuses a pack's mul_add exactly when kFusedMulAdd, in every lane", _ {
		const f32 b = 1.0f + 0x1p-23f;
		const f32 a = -(1.0f + 0x1p-22f);
		volatile f32 product = b * b;
		const f32 want = kFusedMulAdd ? std::fma(b, b, a) : a + product;
		const Pack<f32, 2> r2 = mul_add(Pack<f32, 2>{a}, Pack<f32, 2>{b}, Pack<f32, 2>{b});
		const Pack<f32, 4> r4 = mul_add(Pack<f32, 4>{a}, Pack<f32, 4>{b}, Pack<f32, 4>{b});
		for (std::size_t i = 0; i < 2; ++i) {
			expect(bits(r2.get(i))).to_equal(bits(want));
		}
		for (std::size_t i = 0; i < 4; ++i) {
			expect(bits(r4.get(i))).to_equal(bits(want));
		}
	});
	it("scatters, counts and takes the largest lane of a scalar as a one-lane pack", _ {
		std::array<f32, 4> a{};
		scatter(a.data(), 2.f, 5.f);
		expect(a[2]).to_equal(5.f);
		expect(bits(lane_index<f32>())).to_equal(bits(0.f));
		expect(max_lane(-3.f)).to_equal(-3.f);
	});
	it("estimates a reciprocal as ARM's vrecpe does", _ {
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		// 1/(q + 0.5) on the top eight mantissa bits, rounded to eight bits: vrecpe(1) = 511/512, vrecpe(1.5) = 0.666…
		expect(recip_estimate(1.f)).to_equal(0.998046875f);
		expect(recip_estimate(2.f)).to_equal(0.4990234375f);
		expect(recip_estimate(-4.f)).to_equal(-0.24951171875f);
		expect(recip_estimate(1.5f)).to_equal(0.666015625f);
		expect(bits(recip_estimate(0.f))).to_equal(bits(kInf));
		expect(bits(recip_estimate(-0.f))).to_equal(bits(-kInf));
		expect(bits(recip_estimate(1e-40f))).to_equal(bits(kInf)); // a denormal flushes, then 1/0
		expect(bits(recip_estimate(kInf))).to_equal(bits(0.f));
		expect(bits(recip_estimate(-kInf))).to_equal(bits(-0.f));
		expect(bits(recip_estimate(0x1p126f))).to_equal(bits(0.f)); // |x| ≥ 2^126 gives zero
		expect(bits(recip_estimate(std::numeric_limits<f32>::quiet_NaN()))).to_equal(0x7fc00000U);
	});
	it("steps as ARM's vrecps does, 2 − a·b", _ {
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		expect(recip_step(1.f, 1.f)).to_equal(1.f);
		expect(recip_step(3.f, 0.25f)).to_equal(1.25f);
		expect(recip_step(0.f, kInf)).to_equal(2.f);
		expect(recip_step(-kInf, 0.f)).to_equal(2.f);
		expect(bits(recip_step(kInf, 2.f))).to_equal(bits(-kInf));
		expect(bits(recip_step(-kInf, 2.f))).to_equal(bits(kInf));
		expect(recip_step(1e-40f, 1e30f)).to_equal(2.f); // the denormal flushes to zero
		expect(recip_step(0x1p-70f, 0x1p-60f)).to_equal(2.f); // a product below 2^-126 flushes to zero
		expect(bits(recip_step(std::numeric_limits<f32>::quiet_NaN(), 1.f))).to_equal(0x7fc00000U);
	});
	it("takes a reciprocal within 2 ulp across 2^±60, both signs", _ {
		fp::FlushToZero ftz;
		std::mt19937 rng{29};
		std::uniform_real_distribution<f32> mantissa{1.f, 2.f};
		uint32_t worst = 0;
		for (int e = -60; e <= 60; ++e) {
			for (int k = 0; k < 256; ++k) {
				const f32 x = std::ldexp(k % 2 == 0 ? mantissa(rng) : -mantissa(rng), e);
				const auto want = static_cast<f32>(1.0 / static_cast<double>(x));
				const auto got_bits = static_cast<int64_t>(bits(reciprocal(x)));
				const auto want_bits = static_cast<int64_t>(bits(want));
				const auto distance = static_cast<uint32_t>(got_bits > want_bits ? got_bits - want_bits : want_bits - got_bits);
				worst = distance > worst ? distance : worst;
			}
		}
		to_be_at_most(expect(worst), 2U);
	});
	it("estimates a reciprocal square root as ARM's vrsqrte does", _ {
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		// 1/sqrt on the top mantissa bits (eight for an even exponent, seven for an odd one), rounded to eight bits.
		expect(rsqrt_estimate(1.f)).to_equal(0.998046875f);
		expect(rsqrt_estimate(4.f)).to_equal(0.4990234375f);
		expect(rsqrt_estimate(2.f)).to_equal(0.705078125f);
		expect(bits(rsqrt_estimate(0.f))).to_equal(bits(kInf));
		expect(bits(rsqrt_estimate(-0.f))).to_equal(bits(-kInf));
		expect(bits(rsqrt_estimate(1e-40f))).to_equal(bits(kInf)); // a denormal flushes, then 1/sqrt(0)
		expect(bits(rsqrt_estimate(kInf))).to_equal(bits(0.f));
		expect(bits(rsqrt_estimate(-1.f))).to_equal(0x7fc00000U);
		expect(bits(rsqrt_estimate(std::numeric_limits<f32>::quiet_NaN()))).to_equal(0x7fc00000U);
	});
	it("steps as ARM's vrsqrts does, (3 − a·b)/2", _ {
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		expect(rsqrt_step(1.f, 1.f)).to_equal(1.f);
		expect(rsqrt_step(2.f, 0.25f)).to_equal(1.25f);
		expect(rsqrt_step(0.f, kInf)).to_equal(1.5f);
		expect(rsqrt_step(-kInf, 0.f)).to_equal(1.5f);
		expect(bits(rsqrt_step(kInf, 2.f))).to_equal(bits(-kInf));
		expect(rsqrt_step(1e-40f, 1e30f)).to_equal(1.5f); // the denormal flushes to zero
		expect(bits(rsqrt_step(std::numeric_limits<f32>::quiet_NaN(), 1.f))).to_equal(0x7fc00000U);
	});
	it("takes a reciprocal square root within 3 ulp across 2^±60", _ {
		fp::FlushToZero ftz;
		std::mt19937 rng{31};
		std::uniform_real_distribution<f32> mantissa{1.f, 2.f};
		uint32_t worst = 0;
		for (int e = -60; e <= 60; ++e) {
			for (int k = 0; k < 256; ++k) {
				const f32 x = std::ldexp(mantissa(rng), e);
				const auto want = static_cast<f32>(1.0 / std::sqrt(static_cast<double>(x)));
				const auto got_bits = static_cast<int64_t>(bits(rsqrt(x)));
				const auto want_bits = static_cast<int64_t>(bits(want));
				const auto distance = static_cast<uint32_t>(got_bits > want_bits ? got_bits - want_bits : want_bits - got_bits);
				worst = distance > worst ? distance : worst;
			}
		}
		to_be_at_most(expect(worst), 3U);
	});
	context("at N = 2", _ { pack_specs<2>(self); });
	context("at N = 4", _ { pack_specs<4>(self); });
});
// clang-format on

DELUGE_SPEC(pack_f32_spec, pack_f32_spec_body)
