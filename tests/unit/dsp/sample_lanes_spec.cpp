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

// SampleLanes<K, N> (lanes as consecutive samples) against Mono<K>: the same output, bit for bit, over blocks of every
// length (an empty one among them), ramps moving and still; and each kernel's advance against its step's state update.

#include "dsp/core/mono.h"
#include "dsp/core/sample_lanes.h"
#include "dsp/float/shaping/clip_drive.h"

#include <array>
#include <bit>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <tuple>
#include <vector>

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using namespace deluge::dsp;

namespace {

constexpr std::array<std::size_t, 11> kBlocks{0, 128, 7, 1, 3, 64, 33, 4, 2, 128, 5};
constexpr std::size_t kNoDifference = std::numeric_limits<std::size_t>::max();

[[nodiscard]] std::vector<f32> noise(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

[[nodiscard]] std::size_t total() {
	std::size_t n = 0;
	for (const std::size_t b : kBlocks) {
		n += b;
	}
	return n;
}

/// The first sample, counted over the whole run, where SampleLanes<K, N>'s output differs in its bits from Mono<K>'s,
/// or kNoDifference: block b configured from settings(b), processors fed @p in.
template <class K, std::size_t N, class Settings>
[[nodiscard]] std::size_t first_difference(Settings settings, const std::vector<f32>& in) {
	Mono<K> mono;
	SampleLanes<K, N> lanes;
	std::size_t at = 0;
	for (std::size_t b = 0; b < kBlocks.size(); ++b) {
		const std::size_t n = kBlocks[b];
		mono.configure(settings(b));
		lanes.configure(settings(b));
		std::vector<f32> a(n);
		std::vector<f32> t(n);
		if constexpr (processor_kernel<K>) {
			const fp::Signal x{in.data() + at, n};
			mono.render_block(x, fp::Buffer{a});
			lanes.render_block(x, fp::Buffer{t});
		}
		else {
			mono.render_block(fp::Buffer{a});
			lanes.render_block(fp::Buffer{t});
		}
		for (std::size_t i = 0; i < n; ++i) {
			if (std::bit_cast<uint32_t>(a[i]) != std::bit_cast<uint32_t>(t[i])) {
				return at + i;
			}
		}
		at += n;
	}
	return kNoDifference;
}

/// The bits of every field of @p s, in `fields` order.
template <class S>
[[nodiscard]] std::vector<uint32_t> field_bits(const S& s) {
	std::vector<uint32_t> bits;
	std::apply([&](auto... member) { (bits.push_back(std::bit_cast<uint32_t>(s.*member)), ...); }, S::fields);
	return bits;
}

/// For 64 random states and blocks of K (each made by @p make), the index of the first field where one `advance` and
/// one `step` on a random input leave different bits, or -1 for none. @p step_one steps a state once.
template <class K, class Make, class StepOne>
[[nodiscard]] int first_advance_difference(Make make, StepOne step_one) {
	std::mt19937 rng{0xADu};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	for (int trial = 0; trial < 64; ++trial) {
		const auto [state, block] = make(rng);
		typename K::State stepped = state;
		typename K::State advanced = state;
		step_one(block, stepped, d(rng));
		K::advance(block, advanced);
		const std::vector<uint32_t> a = field_bits(stepped);
		const std::vector<uint32_t> b = field_bits(advanced);
		for (std::size_t i = 0; i < a.size(); ++i) {
			if (a[i] != b[i]) {
				return static_cast<int>(i);
			}
		}
	}
	return -1;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe sample_lanes_spec_body("SampleLanes", ${
	const std::vector<f32> in = noise(total(), 0x71AE);

	it("takes ClipDrive, which declares advance", _ {
		expect(sample_kernel<fp::ClipDrive>).to_be_true();
	});

	it("is Mono bit for bit with ClipDrive's ramp moving and still, at four and two lanes", _ {
		const auto moving = [](std::size_t b) { return fp::ClipDrive::Settings{.drive = 0.1f * static_cast<f32>(b)}; };
		const auto still = [](std::size_t /*b*/) { return fp::ClipDrive::Settings{.drive = 0.6f}; };
		expect(first_difference<fp::ClipDrive, 4>(moving, in)).to_equal(kNoDifference);
		expect(first_difference<fp::ClipDrive, 2>(moving, in)).to_equal(kNoDifference);
		expect(first_difference<fp::ClipDrive, 4>(still, in)).to_equal(kNoDifference);
	});

	it("advances ClipDrive's state as step does", _ {
		const auto make = [](std::mt19937& rng) {
			std::uniform_real_distribution<f32> d{0.f, 1.f};
			return std::pair{fp::ClipDrive::State{.drive = d(rng)}, fp::ClipDrive::Block{.drive = d(rng) * 0.01f}};
		};
		const auto step_one = [](const fp::ClipDrive::Block& b, fp::ClipDrive::State& s, f32 x) {
			static_cast<void>(fp::ClipDrive::step<f32>(fp::ClipDrive::Coefficients{}, b, s, x));
		};
		expect(first_advance_difference<fp::ClipDrive>(make, step_one)).to_equal(-1);
	});
});
// clang-format on

DELUGE_SPEC(sample_lanes_spec, sample_lanes_spec_body)
