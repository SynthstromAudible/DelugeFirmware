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

// fp::ModalBank<M>: M band-pass SVF modes per copy with per-mode left and right gains. A mode rings at its frequency
// with the decay its Q implies; the gains split it between the channels and ramp across a block; and the three
// placements (Mono, Poly with lanes as voices, Bank with lanes as modes) agree with Mono bit for bit.

#include "dsp/core/bank.h"
#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/linked.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/physical/modal_bank.h"

#include "float_kernel_records.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written; its unsafe-math twin compares against IEEE order.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

static_assert(processor_kernel<fp::ModalBank<4>> && stereo_output_kernel<fp::ModalBank<4>>);
static_assert(poly_kernel<fp::ModalBank<64>>);
// A 64-mode bank's packed coefficients, state and Block are 13 KB at four lanes: Poly and Bank step them where they are
// kept rather than copying them to the stack (14.6 KB of frame on the A9 before), while a small kernel stays on copies.
static_assert(Poly<fp::ModalBank<64>, 4>::kStepsInPlace && Bank<fp::ModalBank<16>, 4, mix::Sum>::kStepsInPlace);
static_assert(!Poly<fp::ModalBank<4>, 4>::kStepsInPlace);
/// Whether Linked<K, 2> names a class.
template <class K>
concept linkable = requires { typename Linked<K, 2>; };
static_assert(!linkable<fp::ModalBank<4>>, "Linked takes no kernel whose Block is over V");

[[nodiscard]] uint32_t bits(f32 x) {
	return std::bit_cast<uint32_t>(x);
}

[[nodiscard]] uint32_t digest(std::span<const f32> out) {
	uint32_t h = 2166136261U;
	for (f32 x : out) {
		h = (h ^ std::bit_cast<uint32_t>(x)) * 16777619U;
	}
	return h;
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

/// One mode at @p f, Q @p q and gains (@p gl, @p gr), the others silent and inactive.
template <std::size_t M>
[[nodiscard]] typename fp::ModalBank<M>::Settings one_mode(f32 f, f32 q, f32 gl, f32 gr) {
	typename fp::ModalBank<M>::Settings s{};
	s.modes[0] = {.frequency = f, .q = q, .gain_left = gl, .gain_right = gr};
	s.active = 1;
	return s;
}

/// Seeded per-mode settings: frequencies across (0.001, 0.45), Q in [2, 300], gains in ±1, @p active modes.
template <std::size_t M>
[[nodiscard]] typename fp::ModalBank<M>::Settings seeded(uint32_t seed, std::size_t active) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> f{0.001f, 0.45f};
	std::uniform_real_distribution<f32> q{2.f, 300.f};
	std::uniform_real_distribution<f32> g{-1.f, 1.f};
	typename fp::ModalBank<M>::Settings s{};
	for (auto& m : s.modes) {
		m = {.frequency = f(rng), .q = q(rng), .gain_left = g(rng), .gain_right = g(rng)};
	}
	s.active = active;
	return s;
}

struct Stereo {
	std::vector<f32> left;
	std::vector<f32> right;
};

/// @p blocks blocks of @p block samples of @p in through @p mono.
template <class K>
Stereo render(Mono<K>& mono, const std::vector<f32>& in, std::size_t block) {
	Stereo out{std::vector<f32>(in.size()), std::vector<f32>(in.size())};
	for (std::size_t i = 0; i < in.size(); i += block) {
		const std::size_t n = std::min(block, in.size() - i);
		mono.render_block(fp::Signal{in}.subspan(i, n), fp::Buffer{out.left}.subspan(i, n),
		                  fp::Buffer{out.right}.subspan(i, n));
	}
	return out;
}

/// The peak of |@p x| over [@p from, @p to).
[[nodiscard]] f32 peak(const std::vector<f32>& x, std::size_t from, std::size_t to) {
	f32 p = 0.f;
	for (std::size_t i = from; i < to; ++i) {
		p = std::max(p, std::fabs(x[i]));
	}
	return p;
}

/// Poly<ModalBank<M>, N> against N Monos, three blocks of @p block, lanes at different settings and active counts.
template <std::size_t M, std::size_t N>
void expect_poly_lanes_equal_mono(auto& self, std::size_t block, uint32_t seed) {
	fp::FlushToZero ftz;
	using K = fp::ModalBank<M>;
	Poly<K, N> poly;
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> in{}, left{}, right{}, ref_left{}, ref_right{};
	for (std::size_t l = 0; l < N; ++l) {
		const auto settings = seeded<M>(seed + static_cast<uint32_t>(l), M - (l * (M / 5)));
		poly.configure(l, settings);
		mono[l].configure(settings);
		in[l] = noise(block * 3, seed + 10 + static_cast<uint32_t>(l));
		left[l].resize(in[l].size());
		right[l].resize(in[l].size());
		ref_left[l].resize(in[l].size());
		ref_right[l].resize(in[l].size());
	}
	for (std::size_t b = 0; b < 3; ++b) {
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> ls{}, rs{};
		for (std::size_t l = 0; l < N; ++l) {
			is[l] = fp::Signal{in[l]}.subspan(b * block, block);
			ls[l] = fp::Buffer{left[l]}.subspan(b * block, block);
			rs[l] = fp::Buffer{right[l]}.subspan(b * block, block);
			mono[l].render_block(is[l], fp::Buffer{ref_left[l]}.subspan(b * block, block),
			                     fp::Buffer{ref_right[l]}.subspan(b * block, block));
		}
		poly.render_block(is, ls, rs);
	}
	for (std::size_t l = 0; l < N; ++l) {
		for (std::size_t i = 0; i < left[l].size(); ++i) {
			expect(bits(left[l][i])).to_equal(bits(ref_left[l][i]));
			expect(bits(right[l][i])).to_equal(bits(ref_right[l][i]));
		}
	}
}

/// Bank<ModalBank<16>, 4, Sum> against four Monos, their outputs summed in lane order.
void expect_bank_equals_monos_summed(auto& self, std::size_t block) {
	fp::FlushToZero ftz;
	using K = fp::ModalBank<16>;
	Bank<K, 4, mix::Sum> bank;
	std::array<Mono<K>, 4> mono{};
	for (std::size_t l = 0; l < 4; ++l) {
		const auto settings = seeded<16>(70 + static_cast<uint32_t>(l), 16 - (l * 3));
		bank.configure(l, settings);
		mono[l].configure(settings);
	}
	const auto in = noise(block * 3, 77);
	std::vector<f32> left(in.size()), right(in.size());
	std::array<Stereo, 4> ref{};
	for (std::size_t b = 0; b < 3; ++b) {
		bank.render_block(fp::Signal{in}.subspan(b * block, block), fp::Buffer{left}.subspan(b * block, block),
		                  fp::Buffer{right}.subspan(b * block, block));
	}
	for (std::size_t l = 0; l < 4; ++l) {
		ref[l] = block == 0 ? Stereo{} : render(mono[l], in, block);
	}
	for (std::size_t i = 0; i < in.size(); ++i) {
		f32 wl = ref[0].left[i];
		f32 wr = ref[0].right[i];
		for (std::size_t l = 1; l < 4; ++l) {
			wl = wl + ref[l].left[i];
			wr = wr + ref[l].right[i];
		}
		expect(bits(left[i])).to_equal(bits(wl));
		expect(bits(right[i])).to_equal(bits(wr));
	}
}

} // namespace

// clang-format off
describe float_modal_bank_spec_body("fp::ModalBank", ${
	it("rings one mode at its frequency", _ {
		fp::FlushToZero ftz;
		Mono<fp::ModalBank<4>> bank{one_mode<4>(0.01f, 100.f, 1.f, 1.f)};
		std::vector<f32> in(8192, 0.f);
		in[0] = 1.f;
		const Stereo out = render(bank, in, 128);
		// Rising zero crossings between samples 1000 and 8000.
		std::size_t first = 0;
		std::size_t last = 0;
		std::size_t count = 0;
		for (std::size_t i = 1000; i < 8000; ++i) {
			if (out.left[i - 1] < 0.f && out.left[i] >= 0.f) {
				first = count == 0 ? i : first;
				last = i;
				++count;
			}
		}
		const double period = static_cast<double>(last - first) / static_cast<double>(count - 1);
		expect(std::fabs(period - 100.0) / 100.0).to_be_less_than(0.005);
	});
	it("decays by e over Q/(π·f) samples", _ {
		fp::FlushToZero ftz;
		constexpr f32 kF = 0.01f;
		constexpr f32 kQ = 100.f;
		Mono<fp::ModalBank<4>> bank{one_mode<4>(kF, kQ, 1.f, 1.f)};
		std::vector<f32> in(16384, 0.f);
		in[0] = 1.f;
		const Stereo out = render(bank, in, 128);
		const auto tau = static_cast<std::size_t>(kQ / (std::numbers::pi_v<f32> * kF));
		const f32 ratio = peak(out.left, 1000, 1200) / peak(out.left, 1000 + tau, 1200 + tau);
		expect(std::fabs(ratio - std::numbers::e_v<f32>) / std::numbers::e_v<f32>).to_be_less_than(0.05f);
	});
	it("splits a mode between left and right by its gains", _ {
		fp::FlushToZero ftz;
		const auto in = noise(1024, 3);
		Mono<fp::ModalBank<4>> left_only{one_mode<4>(0.02f, 20.f, 1.f, 0.f)};
		const Stereo a = render(left_only, in, 128);
		// By value: under the device's no-signed-zeros flag a silent channel may be −0.
		for (const f32 x : a.right) {
			expect(x).to_equal(0.f);
		}
		expect(peak(a.left, 512, 1024)).to_be_greater_than(0.1f);
		// Two modes, alternate sides: left carries mode 0 alone and right mode 1 alone.
		fp::ModalBank<4>::Settings spread{};
		spread.modes[0] = {.frequency = 0.02f, .q = 20.f, .gain_left = 1.f, .gain_right = 0.f};
		spread.modes[1] = {.frequency = 0.05f, .q = 30.f, .gain_left = 0.f, .gain_right = 1.f};
		spread.active = 2;
		fp::ModalBank<4>::Settings mode1 = spread;
		mode1.modes[0].gain_left = 0.f;
		Mono<fp::ModalBank<4>> both{spread};
		Mono<fp::ModalBank<4>> second{mode1};
		const Stereo s = render(both, in, 128);
		const Stereo m1 = render(second, in, 128);
		for (std::size_t i = 0; i < in.size(); ++i) {
			expect(s.left[i]).to_equal(a.left[i]);
			expect(s.right[i]).to_equal(m1.right[i]);
		}
	});
	it("ramps a gain change across the block", _ {
		fp::FlushToZero ftz;
		constexpr std::size_t kBlock = 128;
		std::vector<f32> in(kBlock * 2);
		for (std::size_t i = 0; i < in.size(); ++i) {
			in[i] = std::sin(2.f * std::numbers::pi_v<f32> * 0.02f * static_cast<f32>(i));
		}
		// Gain 0 for a block, then 1: the second block ramps up from 0, sample by sample.
		Mono<fp::ModalBank<4>> ramped{one_mode<4>(0.02f, 5.f, 0.f, 0.f)};
		std::vector<f32> l(kBlock), r(kBlock);
		ramped.render_block(fp::Signal{in}.first(kBlock), fp::Buffer{l}, fp::Buffer{r});
		for (const f32 x : l) {
			expect(x).to_equal(0.f);
		}
		ramped.configure(one_mode<4>(0.02f, 5.f, 1.f, 1.f));
		ramped.render_block(fp::Signal{in}.subspan(kBlock, kBlock), fp::Buffer{l}, fp::Buffer{r});
		std::vector<f32> bp(kBlock), unused(kBlock);
		// One block at gain 1 already ramped in, so this block's gain is 1 at every sample.
		{
			Mono<fp::ModalBank<4>> warm{one_mode<4>(0.02f, 5.f, 1.f, 1.f)};
			std::vector<f32> wl(kBlock), wr(kBlock);
			warm.render_block(fp::Signal{in}.first(kBlock), fp::Buffer{wl}, fp::Buffer{wr});
			warm.render_block(fp::Signal{in}.subspan(kBlock, kBlock), fp::Buffer{bp}, fp::Buffer{unused});
		}
		f32 gain = 0.f;
		const f32 step = (1.f - 0.f) * (1.f / static_cast<f32>(kBlock));
		for (std::size_t i = 0; i < kBlock; ++i) {
			gain = gain + step;
			expect(l[i]).to_equal(0.f + (gain * bp[i])); // by value, for the sign of a zero (above)
		}
		expect(std::fabs(l[0])).to_be_less_than(0.02f * peak(bp, 0, kBlock));
	});
	it("steps each Poly lane exactly as Mono, lanes with different active counts", _ {
		for (const std::size_t block : {128UZ, 7UZ, 0UZ}) {
			expect_poly_lanes_equal_mono<64, 4>(self, block, 5);
			expect_poly_lanes_equal_mono<64, 2>(self, block, 6);
			expect_poly_lanes_equal_mono<16, 4>(self, block, 7);
		}
	});
	it("sums a Bank of four as the four Monos summed, n = 0 and n = 7 blocks among them", _ {
		for (const std::size_t block : {128UZ, 7UZ, 0UZ}) {
			expect_bank_equals_monos_summed(self, block);
		}
	});
	it("starts a regrown mode at rest", _ {
		fp::FlushToZero ftz;
		Mono<fp::ModalBank<64>> bank{seeded<64>(9, 64)};
		const auto in = noise(128, 10);
		std::vector<f32> l(128), r(128);
		bank.render_block(fp::Signal{in}, fp::Buffer{l}, fp::Buffer{r});
		bank.configure(seeded<64>(9, 8));
		bank.render_block(fp::Signal{in}, fp::Buffer{l}, fp::Buffer{r});
		for (std::size_t i = 8; i < 64; ++i) {
			expect(bits(bank.state().ic1[i])).to_equal(0U);
			expect(bits(bank.state().ic2[i])).to_equal(0U);
			expect(bits(bank.state().gain_left[i])).to_equal(0U);
			expect(bits(bank.state().gain_right[i])).to_equal(0U);
		}
		// Regrown, modes 8–63 start from rest and ramp their gains in, as a fresh bank's do.
		bank.configure(seeded<64>(9, 64));
		Mono<fp::ModalBank<64>> fresh{seeded<64>(9, 64)};
		const std::vector<f32> silence(128, 0.f);
		std::vector<f32> fl(128), fr(128);
		bank.render_block(fp::Signal{silence}, fp::Buffer{l}, fp::Buffer{r});
		fresh.render_block(fp::Signal{silence}, fp::Buffer{fl}, fp::Buffer{fr});
		for (std::size_t i = 8; i < 64; ++i) {
			expect(bits(bank.state().ic1[i])).to_equal(0U);
			expect(bits(bank.state().gain_left[i])).to_equal(bits(fresh.state().gain_left[i]));
		}
	});
	it("gives a mode at rest its full gain from the first sample, so an impulse into a fresh bank is heard whole", _ {
		fp::FlushToZero ftz;
		Mono<fp::ModalBank<4>> bank{one_mode<4>(0.02f, 5.f, 1.f, 0.5f)};
		std::vector<f32> in(128, 0.f);
		in[0] = 1.f;
		std::vector<f32> l(128), r(128);
		bank.render_block(fp::Signal{in}, fp::Buffer{l}, fp::Buffer{r});
		// From rest the band-pass's first sample is a2·x, a2 = g/(1 + g(g + 1/q)): heard at gain 1, not 1/128.
		const f32 g = fp::detail::fast_tan_pi(0.02f);
		const f32 a2 = g / (1.f + (g * (g + 0.2f)));
		to_be_at_most(expect(std::fabs(l[0] - a2)), 1e-5f * a2);
		to_be_at_most(expect(std::fabs(r[0] - (0.5f * a2))), 1e-5f * a2);
	});
	it("takes Q up to the millions MI's resonator voicing reaches", _ {
		auto settings = one_mode<4>(0.02f, 2e6f, 1.f, 1.f);
		expect(fp::ModalBank<4>::coefficients(settings).q[0]).to_equal(2e6f);
	});
	it("keeps every Poly and Bank lane equal to Mono while lanes' active counts shrink and regrow mid-stream", _ {
		fp::FlushToZero ftz;
		using K = fp::ModalBank<8>;
		// Per block, each lane's active count: lane 1 shrinks to 2 while lane 0 keeps 8, then regrows.
		constexpr std::array<std::array<std::size_t, 2>, 4> kActive{{{8, 8}, {8, 2}, {8, 8}, {3, 8}}};
		Poly<K, 2> poly;
		Bank<K, 2, mix::Sum> bank;
		std::array<Mono<K>, 2> mono{};
		std::array<Mono<K>, 2> bank_mono{};
		const auto in = noise(64 * kActive.size(), 51);
		const auto in2 = noise(64 * kActive.size(), 52);
		for (std::size_t b = 0; b < kActive.size(); ++b) {
			std::array<std::vector<f32>, 2> pl{}, pr{}, ml{}, mr{}, bml{}, bmr{};
			std::vector<f32> bl(64), br(64);
			std::array<fp::Signal, 2> is{fp::Signal{in}.subspan(b * 64, 64), fp::Signal{in2}.subspan(b * 64, 64)};
			std::array<fp::Buffer, 2> ls{}, rs{};
			for (std::size_t l = 0; l < 2; ++l) {
				const auto settings = seeded<8>(60 + static_cast<uint32_t>(l), kActive[b][l]);
				poly.configure(l, settings);
				bank.configure(l, settings);
				mono[l].configure(settings);
				bank_mono[l].configure(settings);
				for (auto* v : {&pl[l], &pr[l], &ml[l], &mr[l], &bml[l], &bmr[l]}) {
					v->resize(64);
				}
				ls[l] = fp::Buffer{pl[l]};
				rs[l] = fp::Buffer{pr[l]};
				mono[l].render_block(is[l], fp::Buffer{ml[l]}, fp::Buffer{mr[l]});
				bank_mono[l].render_block(is[0], fp::Buffer{bml[l]}, fp::Buffer{bmr[l]});
			}
			poly.render_block(is, ls, rs);
			bank.render_block(is[0], fp::Buffer{bl}, fp::Buffer{br});
			for (std::size_t i = 0; i < 64; ++i) {
				for (std::size_t l = 0; l < 2; ++l) {
					expect(bits(pl[l][i])).to_equal(bits(ml[l][i]));
					expect(bits(pr[l][i])).to_equal(bits(mr[l][i]));
				}
				expect(bits(bl[i])).to_equal(bits(bml[0][i] + bml[1][i]));
				expect(bits(br[i])).to_equal(bits(bmr[0][i] + bmr[1][i]));
			}
		}
	});
	it("holds a mode above 0.49 at 0.49", _ {
		const auto c = fp::ModalBank<4>::coefficients(one_mode<4>(0.7f, 10.f, 1.f, 1.f));
		expect(c.frequency[0]).to_equal(0.49f);
		const auto lowest = fp::ModalBank<4>::coefficients(one_mode<4>(-1.f, 10.f, 1.f, 1.f));
		expect(lowest.frequency[0]).to_equal(1.f / 48000.f);
	});
	it("clamps NaN settings to finite output", _ {
		fp::FlushToZero ftz;
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		fp::ModalBank<4>::Settings s{};
		for (auto& m : s.modes) {
			m = {.frequency = nan, .q = nan, .gain_left = nan, .gain_right = nan};
		}
		Mono<fp::ModalBank<4>> bank{s};
		const auto in = noise(1024, 11);
		const Stereo out = render(bank, in, 128);
		for (std::size_t i = 0; i < in.size(); ++i) {
			expect(std::isfinite(out.left[i])).to_be_true();
			expect(std::isfinite(out.right[i])).to_be_true();
		}
		const auto c = fp::ModalBank<4>::coefficients(s);
		expect(c.frequency[0]).to_equal(1.f / 48000.f);
		expect(c.q[0]).to_equal(0.5f);
		expect(bits(c.target_left[0])).to_equal(0U);
	});
	it("keeps a parked lane out of the block's mode loop", _ {
		Poly<fp::ModalBank<64>, 4> poly;
		for (std::size_t l = 0; l < 4; ++l) {
			poly.configure(l, seeded<64>(40 + static_cast<uint32_t>(l), 8 + l));
		}
		poly.park(3);
		constexpr auto kActive = [](const fp::ModalBank<64>::Coefficients& c, fp::ModalBank<64>::State& /*s*/) {
			return c.active;
		};
		expect(poly.on<+kActive>(2)).to_equal(10.f);
		expect(poly.on<+kActive>(3)).to_equal(0.f);
	});
	it("starts a reset lane silent", _ {
		fp::FlushToZero ftz;
		Poly<fp::ModalBank<16>, 4> poly;
		for (std::size_t l = 0; l < 4; ++l) {
			poly.configure(l, seeded<16>(20 + static_cast<uint32_t>(l), 16));
		}
		const auto in = noise(128, 21);
		std::array<std::vector<f32>, 4> l{}, r{};
		std::array<fp::Signal, 4> is{};
		std::array<fp::Buffer, 4> ls{}, rs{};
		const std::vector<f32> silence(128, 0.f);
		for (std::size_t k = 0; k < 4; ++k) {
			l[k].resize(128);
			r[k].resize(128);
			is[k] = fp::Signal{in};
			ls[k] = fp::Buffer{l[k]};
			rs[k] = fp::Buffer{r[k]};
		}
		poly.render_block(is, ls, rs);
		poly.park(2);
		poly.configure(2, seeded<16>(99, 16));
		is[2] = fp::Signal{silence};
		poly.render_block(is, ls, rs);
		for (std::size_t i = 0; i < 128; ++i) {
			expect(bits(l[2][i])).to_equal(0U);
			expect(bits(r[2][i])).to_equal(0U);
		}
	});
	it("matches its records, Mono and Poly", _ {
		fp::FlushToZero ftz;
		const auto settings = seeded<64>(31, 64);
		Mono<fp::ModalBank<64>> mono{settings};
		const auto in = noise(128 * 4, 32);
		const Stereo out = render(mono, in, 128);
		expect(digest(out.left)).to_equal(records::kModalBankLeft);
		expect(digest(out.right)).to_equal(records::kModalBankRight);
		Poly<fp::ModalBank<64>, 4> poly;
		std::array<std::vector<f32>, 4> pl{}, pr{};
		for (std::size_t k = 0; k < 4; ++k) {
			poly.configure(k, settings);
			pl[k].resize(in.size());
			pr[k].resize(in.size());
		}
		for (std::size_t b = 0; b < 4; ++b) {
			std::array<fp::Signal, 4> is{};
			std::array<fp::Buffer, 4> ls{}, rs{};
			for (std::size_t k = 0; k < 4; ++k) {
				is[k] = fp::Signal{in}.subspan(b * 128, 128);
				ls[k] = fp::Buffer{pl[k]}.subspan(b * 128, 128);
				rs[k] = fp::Buffer{pr[k]}.subspan(b * 128, 128);
			}
			poly.render_block(is, ls, rs);
		}
		for (std::size_t k = 0; k < 4; ++k) {
			expect(digest(pl[k])).to_equal(records::kModalBankLeft);
			expect(digest(pr[k])).to_equal(records::kModalBankRight);
		}
	});
});
// clang-format on

DELUGE_SPEC(float_modal_bank_spec, float_modal_bank_spec_body)
