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

// Stereo-output kernels: a step returning StereoOf<V> renders to a left and a right buffer under Mono, Poly and Bank;
// every Poly lane equals its Mono bit for bit in each channel, a Bank sums each channel in lane order, and one-output
// kernels are untouched.

#include "dsp/core/bank.h"
#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/linked.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/stereo_of.h"
#include "dsp/core/types.h"
#include "dsp/float/filter/svf.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <random>
#include <tuple>
#include <type_traits>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written, as the kernels' does, so its unsafe-math twin compares against
// IEEE order. The headers above pin themselves.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

template <class V>
struct PanCoefficients {
	V l{};
	V r{};
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
	static constexpr auto fields = std::tuple{&PanCoefficients::l, &PanCoefficients::r};
};
template <class V>
struct PanState {
	V y{};
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
	static constexpr auto fields = std::tuple{&PanState::y};
};
struct PanSettings {
	f32 l = 1.f;
	f32 r = 1.f;
};

/// A processor panning its input with a memory: {x·l + y, x·r − y}, then y = 0.25·x.
struct TestPan {
	using value_type = f32;
	using step_type = f32;
	using Settings = PanSettings;
	template <class V>
	using CoefficientsT = PanCoefficients<V>;
	using Coefficients = CoefficientsT<f32>;
	template <class V>
	using StateT = PanState<V>;
	using State = StateT<f32>;

	[[nodiscard]] static Coefficients coefficients(const Settings& s) { return {.l = s.l, .r = s.r}; }
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static StereoOf<V> step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/,
	                                                             StateT<V>& s, std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const StereoOf<V> out{.left = (x * c.l) + s.y, .right = (x * c.r) - s.y};
		s.y = V{0.25f} * x;
		return out;
	}
};

/// The mixer form: {a·l + y, b·r − y}, then y = 0.25·(a − b).
struct TestPanMix : TestPan {
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static StereoOf<V> step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/,
	                                                             StateT<V>& s, std::type_identity_t<V> a,
	                                                             std::type_identity_t<V> b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const StereoOf<V> out{.left = (a * c.l) + s.y, .right = (b * c.r) - s.y};
		s.y = V{0.25f} * (a - b);
		return out;
	}
};

/// The generator form: a ramp y += 0.125 panned {y·l, −y·r}.
struct TestPanGen : TestPan {
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static StereoOf<V> step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/,
	                                                             StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		s.y = s.y + V{0.125f};
		return {.left = s.y * c.l, .right = V{0.f} - (s.y * c.r)};
	}
};

static_assert(processor_kernel<TestPan> && stereo_output_kernel<TestPan> && poly_kernel<TestPan>);
static_assert(mixer_kernel<TestPanMix> && stereo_output_kernel<TestPanMix> && poly_kernel<TestPanMix>);
static_assert(generator_kernel<TestPanGen> && stereo_output_kernel<TestPanGen> && poly_kernel<TestPanGen>);
static_assert(!stereo_output_kernel<fp::Svf>);

/// Whether Linked<K, 2> names a class: Linked takes neither a stereo-output kernel nor one with Memory, which it has no
/// loop or setter for.
template <class K>
concept linkable = requires { typename Linked<K, 2>; };
static_assert(linkable<fp::Svf>);
static_assert(!linkable<TestPan>);

[[nodiscard]] uint32_t bits(f32 x) {
	return std::bit_cast<uint32_t>(x);
}

[[nodiscard]] PanSettings settings_for(std::size_t l) {
	return {.l = 0.5f + (0.25f * static_cast<f32>(l)), .r = 1.f - (0.125f * static_cast<f32>(l))};
}

[[nodiscard]] std::vector<f32> noise(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

/// How many inputs K's step takes.
template <class K>
constexpr std::size_t kInputsOf = generator_kernel<K> ? 0 : (processor_kernel<K> ? 1 : 2);

/// Three blocks of @p block frames through Poly<K, N> and N Monos; every lane's left and right, and its state, equal
/// its Mono's bit for bit.
template <class K, std::size_t N>
void expect_stereo_lanes_equal_mono(auto& self, std::size_t block, uint32_t seed) {
	constexpr std::size_t kBlocks = 3;
	constexpr std::size_t kIn = kInputsOf<K>;
	fp::FlushToZero ftz;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::array<std::vector<f32>, 2>, N> in{};
	std::array<std::vector<f32>, N> left{}, right{}, ref_left{}, ref_right{};
	for (std::size_t l = 0; l < N; ++l) {
		poly.configure(l, settings_for(l));
		mono[l].configure(settings_for(l));
		for (std::size_t k = 0; k < 2; ++k) {
			in[l][k] = noise(block * kBlocks, seed + static_cast<uint32_t>((l * 2) + k));
		}
		left[l].resize(block * kBlocks);
		right[l].resize(block * kBlocks);
		ref_left[l].resize(block * kBlocks);
		ref_right[l].resize(block * kBlocks);
	}
	for (std::size_t b = 0; b < kBlocks; ++b) {
		std::array<fp::Signal, N> a{}, c{};
		std::array<fp::Buffer, N> ls{}, rs{};
		for (std::size_t l = 0; l < N; ++l) {
			a[l] = fp::Signal{in[l][0]}.subspan(b * block, block);
			c[l] = fp::Signal{in[l][1]}.subspan(b * block, block);
			ls[l] = fp::Buffer{left[l]}.subspan(b * block, block);
			rs[l] = fp::Buffer{right[l]}.subspan(b * block, block);
			const fp::Buffer ml = fp::Buffer{ref_left[l]}.subspan(b * block, block);
			const fp::Buffer mr = fp::Buffer{ref_right[l]}.subspan(b * block, block);
			if constexpr (kIn == 0) {
				mono[l].render_block(ml, mr);
			}
			else if constexpr (kIn == 1) {
				mono[l].render_block(a[l], ml, mr);
			}
			else {
				mono[l].render_block(a[l], c[l], ml, mr);
			}
		}
		if constexpr (kIn == 0) {
			poly.render_block(ls, rs);
		}
		else if constexpr (kIn == 1) {
			poly.render_block(a, ls, rs);
		}
		else {
			poly.render_block(a, c, ls, rs);
		}
	}
	for (std::size_t l = 0; l < N; ++l) {
		for (std::size_t i = 0; i < left[l].size(); ++i) {
			expect(bits(left[l][i])).to_equal(bits(ref_left[l][i]));
			expect(bits(right[l][i])).to_equal(bits(ref_right[l][i]));
		}
		expect(bits(poly.state(l).y)).to_equal(bits(mono[l].state().y));
	}
}

template <std::size_t N>
void stereo_specs(auto& self) {
	// clang-format off
	it("steps a stereo processor lane exactly as Mono in both channels", _ {
		for (const std::size_t block : {128UZ, 7UZ, 0UZ}) {
			expect_stereo_lanes_equal_mono<TestPan, N>(self, block, 3);
		}
	});
	it("steps a stereo mixer lane exactly as Mono in both channels", _ {
		for (const std::size_t block : {128UZ, 7UZ, 0UZ}) {
			expect_stereo_lanes_equal_mono<TestPanMix, N>(self, block, 5);
		}
	});
	it("steps a stereo generator lane exactly as Mono in both channels", _ {
		for (const std::size_t block : {128UZ, 7UZ, 0UZ}) {
			expect_stereo_lanes_equal_mono<TestPanGen, N>(self, block, 7);
		}
	});
	it("sums a Bank's stereo lanes in lane order, each channel", _ {
		fp::FlushToZero ftz;
		for (const std::size_t block : {128UZ, 7UZ, 0UZ}) {
			Bank<TestPan, N, mix::Sum> bank;
			std::array<Mono<TestPan>, N> mono{};
			for (std::size_t l = 0; l < N; ++l) {
				bank.configure(l, settings_for(l));
				mono[l].configure(settings_for(l));
			}
			const std::vector<f32> in = noise(block * 3, 11);
			std::vector<f32> left(in.size()), right(in.size());
			std::array<std::vector<f32>, N> ml{}, mr{};
			for (std::size_t l = 0; l < N; ++l) {
				ml[l].resize(in.size());
				mr[l].resize(in.size());
			}
			for (std::size_t b = 0; b < 3; ++b) {
				const fp::Signal s = fp::Signal{in}.subspan(b * block, block);
				bank.render_block(s, fp::Buffer{left}.subspan(b * block, block),
				                  fp::Buffer{right}.subspan(b * block, block));
				for (std::size_t l = 0; l < N; ++l) {
					mono[l].render_block(s, fp::Buffer{ml[l]}.subspan(b * block, block),
					                     fp::Buffer{mr[l]}.subspan(b * block, block));
				}
			}
			for (std::size_t i = 0; i < in.size(); ++i) {
				f32 wl = ml[0][i];
				f32 wr = mr[0][i];
				for (std::size_t l = 1; l < N; ++l) {
					wl = wl + ml[l][i];
					wr = wr + mr[l][i];
				}
				expect(bits(left[i])).to_equal(bits(wl));
				expect(bits(right[i])).to_equal(bits(wr));
			}
		}
	});
	// clang-format on
}

} // namespace

// clang-format off
describe stereo_output_spec_body("stereo-output kernels", ${
	it("writes known values to left and right under Mono", _ {
		fp::FlushToZero ftz;
		Mono<TestPan> mono{{.l = 2.f, .r = 0.5f}};
		const std::array<f32, 3> in{1.f, 2.f, -4.f};
		std::array<f32, 3> left{}, right{};
		mono.render_block(fp::Signal{in}, fp::Buffer{left}, fp::Buffer{right});
		// y: 0, 0.25, 0.5
		expect(left).to_equal(std::array<f32, 3>{2.f, 4.25f, -7.5f});
		expect(right).to_equal(std::array<f32, 3>{0.5f, 0.75f, -2.5f});
	});
	context("at N = 2", _ { stereo_specs<2>(self); });
	context("at N = 4", _ { stereo_specs<4>(self); });
});
// clang-format on

DELUGE_SPEC(stereo_output_spec, stereo_output_spec_body)
