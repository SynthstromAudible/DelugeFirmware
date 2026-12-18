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

// Kernel Memory: a kernel declaring `Memory` is pointed at owner-held storage through set_memory and receives it as its
// step's last argument; under Poly one Memory serves every lane and the kernel lays it out, so a lane over its own
// region equals a Mono over a buffer of its own, bit for bit.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/linked.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <random>
#include <tuple>
#include <type_traits>
#include <vector>

#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written; its unsafe-math twin compares against IEEE order.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// An echo three samples back over owner-held lines: lane l's line is `length` samples at data[l·length]. Returns
/// x + the sample written three steps ago.
struct TestEcho {
	using value_type = f32;
	using step_type = f32;

	struct Memory {
		f32* data = nullptr;
		uint32_t length = 0; ///< A power of two, at least 4.
		/// Whether it points at a line: until then the wrappers render silence.
		[[nodiscard]] bool valid() const { return data != nullptr && length >= 4; }
	};
	struct Settings {};
	template <class V>
	struct CoefficientsT {
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{};
	};
	using Coefficients = CoefficientsT<f32>;
	template <class V>
	struct StateT {
		V w{}; ///< The write index, an integer held in a float.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::w};
	};
	using State = StateT<f32>;

	[[nodiscard]] static Coefficients coefficients(const Settings& /*settings*/) { return {}; }
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const EmptyBlock& /*b*/,
	                                                   StateT<V>& s, std::type_identity_t<V> x, const Memory& m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V length{static_cast<f32>(m.length)};
		const V base = lane_index<V>() * length;
		V back = s.w + V{static_cast<f32>(m.length - 3)};
		back = select(back >= length, back - length, back);
		const V y = gather(m.data, base + back);
		scatter(m.data, base + s.w, x);
		const V next = s.w + V{1.f};
		s.w = select(next >= length, next - length, next);
		return x + y;
	}
};

static_assert(has_memory<TestEcho>);
static_assert(processor_kernel<TestEcho>);
static_assert(poly_kernel<TestEcho>);
/// Whether Linked<K, 2> names a class.
template <class K>
concept linkable = requires { typename Linked<K, 2>; };
static_assert(!linkable<TestEcho>, "Linked has no set_memory, so it takes no Memory kernel");

[[nodiscard]] uint32_t bits(f32 x) {
	return std::bit_cast<uint32_t>(x);
}

template <std::size_t N>
void memory_specs(auto& self) {
	// clang-format off
	it("steps a lane over its own region exactly as Mono over its own buffer", _ {
		fp::FlushToZero ftz;
		constexpr uint32_t kLength = 8;
		for (const std::size_t block : {128UZ, 7UZ, 0UZ}) {
			Poly<TestEcho, N> poly;
			std::array<Mono<TestEcho>, N> mono{};
			std::vector<f32> shared(N * kLength, 0.f);
			std::array<std::vector<f32>, N> own{}, in{}, out{}, ref{};
			poly.set_memory({.data = shared.data(), .length = kLength});
			std::mt19937 rng{static_cast<uint32_t>(block)};
			std::uniform_real_distribution<f32> d{-1.f, 1.f};
			for (std::size_t l = 0; l < N; ++l) {
				poly.configure(l, {});
				own[l].assign(kLength, 0.f);
				mono[l].set_memory({.data = own[l].data(), .length = kLength});
				in[l].resize(block * 3);
				for (f32& x : in[l]) {
					x = d(rng);
				}
				out[l].resize(in[l].size());
				ref[l].resize(in[l].size());
			}
			for (std::size_t b = 0; b < 3; ++b) {
				std::array<fp::Signal, N> is{};
				std::array<fp::Buffer, N> os{};
				for (std::size_t l = 0; l < N; ++l) {
					is[l] = fp::Signal{in[l]}.subspan(b * block, block);
					os[l] = fp::Buffer{out[l]}.subspan(b * block, block);
					mono[l].render_block(is[l], fp::Buffer{ref[l]}.subspan(b * block, block));
				}
				poly.render_block(is, os);
			}
			for (std::size_t l = 0; l < N; ++l) {
				for (std::size_t i = 0; i < out[l].size(); ++i) {
					expect(bits(out[l][i])).to_equal(bits(ref[l][i]));
				}
				for (std::size_t i = 0; i < kLength; ++i) {
					expect(bits(shared[(l * kLength) + i])).to_equal(bits(own[l][i]));
				}
			}
		}
	});
	it("renders silence and keeps its state while no memory is set", _ {
		fp::FlushToZero ftz;
		Poly<TestEcho, N> poly;
		std::array<std::vector<f32>, N> in{}, out{};
		std::array<fp::Signal, N> is{};
		std::array<fp::Buffer, N> os{};
		for (std::size_t l = 0; l < N; ++l) {
			poly.configure(l, {});
			in[l].assign(16, 1.f);
			out[l].assign(16, 99.f);
			is[l] = fp::Signal{in[l]};
			os[l] = fp::Buffer{out[l]};
		}
		poly.render_block(is, os);
		for (std::size_t l = 0; l < N; ++l) {
			for (const f32 x : out[l]) {
				expect(x).to_equal(0.f);
			}
			expect(poly.state(l).w).to_equal(0.f);
		}
	});
	it("holds the memory it was given", _ {
		std::array<f32, 4 * N> line{};
		Poly<TestEcho, N> poly;
		expect(poly.memory().data).to_equal(nullptr);
		poly.set_memory({.data = line.data(), .length = 4});
		expect(poly.memory().data).to_equal(line.data());
		expect(poly.memory().length).to_equal(4U);
	});
	// clang-format on
}

} // namespace

// clang-format off
describe kernel_memory_spec_body("kernel memory", ${
	it("echoes after three samples under Mono", _ {
		fp::FlushToZero ftz;
		std::array<f32, 8> line{};
		Mono<TestEcho> mono;
		mono.set_memory({.data = line.data(), .length = 8});
		std::array<f32, 8> in{1.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
		std::array<f32, 8> out{};
		mono.render_block(fp::Signal{in}, fp::Buffer{out});
		expect(out).to_equal(std::array<f32, 8>{1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f});
	});
	it("renders silence under Mono while no memory is set", _ {
		fp::FlushToZero ftz;
		Mono<TestEcho> mono;
		const std::array<f32, 8> in{1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f};
		std::array<f32, 8> out{};
		out.fill(99.f);
		mono.render_block(fp::Signal{in}, fp::Buffer{out});
		expect(out).to_equal(std::array<f32, 8>{});
		expect(mono.state().w).to_equal(0.f);
	});
	it("reads the memory set before the first block", _ {
		fp::FlushToZero ftz;
		std::array<f32, 8> line{};
		for (std::size_t i = 0; i < line.size(); ++i) {
			line[i] = 10.f + static_cast<f32>(i);
		}
		Mono<TestEcho> mono;
		mono.set_memory({.data = line.data(), .length = 8});
		expect(mono.memory().data).to_equal(line.data());
		std::array<f32, 3> in{};
		std::array<f32, 3> out{};
		mono.render_block(fp::Signal{in}, fp::Buffer{out});
		// Steps 0, 1, 2 read slots 5, 6, 7.
		expect(out).to_equal(std::array<f32, 3>{15.f, 16.f, 17.f});
	});
	context("at N = 2", _ { memory_specs<2>(self); });
	context("at N = 4", _ { memory_specs<4>(self); });
});
// clang-format on

DELUGE_SPEC(kernel_memory_spec, kernel_memory_spec_body)
