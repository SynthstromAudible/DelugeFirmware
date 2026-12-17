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

// The float delay-line helpers (float/delay/delay_line.h): reads, writes, Hermite and the allpass over V in both line
// layouts, against stmlib's DelayLine reimplemented here, and every pack lane equal to the scalar line bit for bit.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/delay/delay_line.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using fp::delay::Layout;

// The spec's own float arithmetic rounds as written; its unsafe-math twin compares against IEEE order.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr uint32_t kLength = 64;

[[nodiscard]] uint32_t bits(f32 x) {
	return std::bit_cast<uint32_t>(x);
}

/// stmlib's DelayLine<float, L> (stmlib/dsp/delay_line.h): Write, Read(size_t), Read(float), ReadHermite, Allpass.
struct StmlibLine {
	std::array<f32, kLength> line{};
	uint32_t write_ptr = 0;
	void write(f32 x) {
		line[write_ptr] = x;
		write_ptr = (write_ptr - 1 + kLength) % kLength;
	}
	[[nodiscard]] f32 read(uint32_t d) const { return line[(write_ptr + d) % kLength]; }
	[[nodiscard]] f32 read_linear(f32 delay) const {
		const auto di = static_cast<uint32_t>(delay);
		const f32 f = delay - static_cast<f32>(di);
		const f32 a = line[(write_ptr + di) % kLength];
		const f32 b = line[(write_ptr + di + 1) % kLength];
		return a + ((b - a) * f);
	}
	[[nodiscard]] f32 read_hermite(f32 delay) const {
		const auto di = static_cast<uint32_t>(delay);
		const f32 f = delay - static_cast<f32>(di);
		const uint32_t t = write_ptr + di + kLength;
		const f32 xm1 = line[(t - 1) % kLength];
		const f32 x0 = line[t % kLength];
		const f32 x1 = line[(t + 1) % kLength];
		const f32 x2 = line[(t + 2) % kLength];
		const f32 c = (x1 - xm1) * 0.5f;
		const f32 v = x0 - x1;
		const f32 w = c + v;
		const f32 a = w + v + ((x2 - x0) * 0.5f);
		const f32 b_neg = w + a;
		return ((((a * f) - b_neg) * f + c) * f) + x0;
	}
	f32 allpass(f32 x, uint32_t d, f32 g) {
		const f32 r = line[(write_ptr + d) % kLength];
		const f32 w = x + (g * r);
		write(w);
		return (-w * g) + r;
	}
};

/// One scalar line of a layout, with its storage and write index.
template <Layout L>
struct ScalarLine {
	std::vector<f32> storage = std::vector<f32>(fp::delay::storage_size<L, f32>(kLength), 0.f);
	f32 w = 0.f;
	[[nodiscard]] fp::delay::Line line() { return {.data = storage.data(), .length = kLength}; }
	void write(f32 x) {
		fp::delay::write<L>(line(), w, x);
		w = fp::delay::step_back(line(), w);
	}
};

/// Writes @p n seeded samples to a stmlib line and to @p ours.
template <Layout L>
void fill(StmlibLine& ref, ScalarLine<L>& ours, std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	for (std::size_t i = 0; i < n; ++i) {
		const f32 x = d(rng);
		ref.write(x);
		ours.write(x);
	}
}

template <Layout L>
void layout_specs(auto& self) {
	// clang-format off
	it("reads what was written d samples ago, as stmlib's Read", _ {
		StmlibLine ref;
		ScalarLine<L> ours;
		for (std::size_t n = 0; n < 3 * kLength; ++n) {
			fill(ref, ours, 1, static_cast<uint32_t>(n));
			for (uint32_t d = 1; d < kLength; ++d) {
				expect(bits(fp::delay::read<L>(ours.line(), ours.w, static_cast<f32>(d)))).to_equal(bits(ref.read(d)));
			}
		}
	});
	it("reads at an integer delay with Hermite as it reads without", _ {
		StmlibLine ref;
		ScalarLine<L> ours;
		fill(ref, ours, kLength * 2, 4);
		for (uint32_t d = 2; d < kLength - 3; ++d) {
			const f32 h = fp::delay::read_hermite<L>(ours.line(), ours.w, static_cast<f32>(d));
			expect(bits(h)).to_equal(bits(fp::delay::read<L>(ours.line(), ours.w, static_cast<f32>(d))));
		}
	});
	it("reads Hermite and linear taps as stmlib does, across the wrap", _ {
		StmlibLine ref;
		ScalarLine<L> ours;
		std::mt19937 rng{9};
		std::uniform_real_distribution<f32> delay{1.f, static_cast<f32>(kLength) - 3.f};
		// Every write index, the ones below 3 (where the guard samples serve the taps) among them.
		for (std::size_t n = 0; n < 2 * kLength; ++n) {
			fill(ref, ours, 1, 100 + static_cast<uint32_t>(n));
			for (int k = 0; k < 32; ++k) {
				const f32 d = delay(rng);
				to_be_at_most(expect(std::fabs(fp::delay::read_hermite<L>(ours.line(), ours.w, d) - ref.read_hermite(d))), 1e-6f);
				to_be_at_most(expect(std::fabs(fp::delay::read_linear<L>(ours.line(), ours.w, d) - ref.read_linear(d))), 1e-6f);
			}
		}
	});
	it("reads a linear tap older than the oldest written sample as 0, each tap on its own", _ {
		ScalarLine<L> ours;
		std::ranges::fill(ours.storage, 1e6f); // memory never written
		for (int i = 1; i <= 5; ++i) {
			ours.write(static_cast<f32>(i)); // after these, age k holds 6 − k: age 1 is 5, age 5 is 1
		}
		const auto read = [&](f32 d) { return fp::delay::read_linear_written<L>(ours.line(), ours.w, d, 5.f); };
		// Both taps written: read_linear's bits.
		expect(bits(read(3.25f))).to_equal(bits(fp::delay::read_linear<L>(ours.line(), ours.w, 3.25f)));
		expect(bits(read(4.f))).to_equal(bits(fp::delay::read_linear<L>(ours.line(), ours.w, 4.f)));
		// The older tap unwritten: the newer one, weighted by 1 − fraction, as read_linear with that tap 0.
		expect(bits(read(5.f))).to_equal(bits(1.f));
		expect(bits(read(5.25f))).to_equal(bits(1.f + ((0.f - 1.f) * 0.25f)));
		// Neither written.
		expect(read(6.5f)).to_equal(0.f);
		// A full line has written everything.
		expect(bits(fp::delay::read_linear_written<L>(ours.line(), ours.w, 6.5f, static_cast<f32>(kLength))))
		    .to_equal(bits(fp::delay::read_linear<L>(ours.line(), ours.w, 6.5f)));
	});
	it("runs the allpass as stmlib's Allpass, with unit magnitude", _ {
		fp::FlushToZero ftz;
		StmlibLine ref;
		ScalarLine<L> ours;
		std::mt19937 rng{12};
		std::uniform_real_distribution<f32> d{-1.f, 1.f};
		double in_power = 0.0;
		double out_power = 0.0;
		for (int i = 0; i < 200000; ++i) {
			const f32 x = d(rng);
			const f32 want = ref.allpass(x, 37, 0.6f);
			const f32 got = fp::delay::allpass<L>(ours.line(), ours.w, x, 37.f, 0.6f);
			ours.w = fp::delay::step_back(ours.line(), ours.w);
			to_be_at_most(expect(std::fabs(got - want)), 1e-6f);
			if (i >= 1000) {
				in_power += static_cast<double>(x) * static_cast<double>(x);
				out_power += static_cast<double>(got) * static_cast<double>(got);
			}
		}
		expect(std::fabs(std::sqrt(out_power / in_power) - 1.0)).to_be_less_than(0.01);
	});
	// clang-format on
}

/// N lanes at different delays over one storage, each lane equal to its own scalar line bit for bit.
template <Layout L, std::size_t N>
void expect_lanes_equal_scalar(auto& self) {
	fp::FlushToZero ftz;
	using V = Pack<f32, N>;
	std::vector<f32> storage(fp::delay::storage_size<L, V>(kLength), 0.f);
	const fp::delay::Line line{.data = storage.data(), .length = kLength};
	std::array<ScalarLine<L>, N> scalar{};
	V w{0.f};
	// The lanes start at different write indices, so their wraps fall at different samples.
	for (std::size_t l = 0; l < N; ++l) {
		for (std::size_t k = 0; k < l * 5; ++k) {
			scalar[l].w = fp::delay::step_back(scalar[l].line(), scalar[l].w);
		}
		w.set(l, scalar[l].w);
	}
	std::mt19937 rng{31};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::uniform_real_distribution<f32> delay{1.f, static_cast<f32>(kLength) - 3.f};
	for (int i = 0; i < 4 * static_cast<int>(kLength); ++i) {
		V x{};
		V dl{};
		for (std::size_t l = 0; l < N; ++l) {
			x.set(l, d(rng));
			dl.set(l, delay(rng));
		}
		const V h = fp::delay::read_hermite<L>(line, w, dl);
		const V r = fp::delay::read_linear<L>(line, w, dl);
		const V a = fp::delay::allpass<L>(line, w, x, V{17.f} + trunc_nonnegative(dl * V{0.25f}), V{-0.4f});
		for (std::size_t l = 0; l < N; ++l) {
			auto sl = scalar[l].line();
			expect(bits(h.get(l))).to_equal(bits(fp::delay::read_hermite<L>(sl, scalar[l].w, dl.get(l))));
			expect(bits(r.get(l))).to_equal(bits(fp::delay::read_linear<L>(sl, scalar[l].w, dl.get(l))));
			const f32 sa =
			    fp::delay::allpass<L>(sl, scalar[l].w, x.get(l), 17.f + trunc_nonnegative(dl.get(l) * 0.25f), -0.4f);
			expect(bits(a.get(l))).to_equal(bits(sa));
			scalar[l].w = fp::delay::step_back(sl, scalar[l].w);
		}
		w = fp::delay::step_back(line, w);
	}
}

/// The same writes and reads through both layouts give the same bits.
template <std::size_t N>
void expect_layouts_agree(auto& self) {
	fp::FlushToZero ftz;
	using V = Pack<f32, N>;
	std::vector<f32> cs(fp::delay::storage_size<Layout::CONTIGUOUS, V>(kLength), 0.f);
	std::vector<f32> is(fp::delay::storage_size<Layout::INTERLEAVED, V>(kLength), 0.f);
	const fp::delay::Line c{.data = cs.data(), .length = kLength};
	const fp::delay::Line in{.data = is.data(), .length = kLength};
	V w{0.f};
	std::mt19937 rng{41};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::uniform_real_distribution<f32> delay{1.f, static_cast<f32>(kLength) - 3.f};
	for (int i = 0; i < 4 * static_cast<int>(kLength); ++i) {
		V x{};
		V dl{};
		for (std::size_t l = 0; l < N; ++l) {
			x.set(l, d(rng));
			dl.set(l, delay(rng));
		}
		fp::delay::write<Layout::CONTIGUOUS>(c, w, x);
		fp::delay::write<Layout::INTERLEAVED>(in, w, x);
		const V hc = fp::delay::read_hermite<Layout::CONTIGUOUS>(c, w, dl);
		const V hi = fp::delay::read_hermite<Layout::INTERLEAVED>(in, w, dl);
		for (std::size_t l = 0; l < N; ++l) {
			expect(bits(hc.get(l))).to_equal(bits(hi.get(l)));
		}
		w = fp::delay::step_back(c, w);
	}
}

} // namespace

// clang-format off
describe float_delay_line_spec_body("float delay line", ${
	context("contiguous", _ { layout_specs<Layout::CONTIGUOUS>(self); });
	context("interleaved", _ { layout_specs<Layout::INTERLEAVED>(self); });
	it("steps each pack lane exactly as its scalar line, contiguous", _ {
		expect_lanes_equal_scalar<Layout::CONTIGUOUS, 2>(self);
		expect_lanes_equal_scalar<Layout::CONTIGUOUS, 4>(self);
	});
	it("steps each pack lane exactly as its scalar line, interleaved", _ {
		expect_lanes_equal_scalar<Layout::INTERLEAVED, 2>(self);
		expect_lanes_equal_scalar<Layout::INTERLEAVED, 4>(self);
	});
	it("gives the same bits in either layout", _ {
		expect_layouts_agree<2>(self);
		expect_layouts_agree<4>(self);
	});
	it("sizes the storage for the guard samples or the lanes", _ {
		expect(fp::delay::storage_size<Layout::CONTIGUOUS, f32>(kLength)).to_equal(std::size_t{kLength + 3});
		expect(fp::delay::storage_size<Layout::CONTIGUOUS, Pack<f32, 4>>(kLength)).to_equal(std::size_t{4 * (kLength + 3)});
		expect(fp::delay::storage_size<Layout::INTERLEAVED, Pack<f32, 4>>(kLength)).to_equal(std::size_t{4 * kLength});
	});
});
// clang-format on

DELUGE_SPEC(float_delay_line_spec, float_delay_line_spec_body)
