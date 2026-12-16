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

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/sample.h"
#include "dsp/core/sample_lanes.h"
#include "dsp/core/types.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/shaping/bit_crush.h"
#include "dsp/float/shaping/clip_drive.h"
#include "dsp/float/shaping/folder.h"
#include "dsp/float/shaping/macro_curves.h"
#include "dsp/float/shaping/table_shaper.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <tuple>
#include <utility>
#include <vector>

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {

/// A generator for the spec: a level ramping to its target over each block, its output the ramp times 1.5 plus 0.25 a
/// sample. Memoryless but for the ramp, so it may run as sample lanes.
struct RampGenerator {
	using value_type = f32;
	using step_type = f32;
	struct Settings {
		f32 level = 0.F;
	};
	template <class V>
	struct CoefficientsT {
		V level{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::level};
	};
	using Coefficients = CoefficientsT<f32>;
	template <class V>
	struct StateT {
		V level{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::level};
	};
	using State = StateT<f32>;
	template <class V>
	struct BlockT {
		V level;
	};
	using Block = BlockT<f32>;
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) { return {.level = settings.level}; }
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		return {.level = fp::ramp_step(c.level, s.level, fp::ramp_inverse(n))};
	}
	template <class V>
	[[nodiscard]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		return (fp::ramp_next(s.level, b.level) * V{1.5F}) + V{0.25F};
	}
	template <class V>
	static void advance(const BlockT<V>& b, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_cast<void>(fp::ramp_next(s.level, b.level));
	}
};
static_assert(generator_kernel<RampGenerator> && sample_kernel<RampGenerator>);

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
	// The device flushes denormals in both units; held here so a scalar VFP and a NEON path compare on equal terms.
	fp::FlushToZero ftz;
	fp::build_macro_curves();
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

	it("takes Folder, TableShaper and BitCrush, which declare advance", _ {
		expect(sample_kernel<fp::Folder>).to_be_true();
		expect(sample_kernel<fp::TableShaper>).to_be_true();
		expect(sample_kernel<fp::BitCrush>).to_be_true();
	});

	it("is Mono bit for bit for every kind, ramps moving and still, at four and two lanes", _ {
		const auto ramp = [](std::size_t b, f32 top) { return top * static_cast<f32>(b % 5) / 4.f; };
		for (const fp::Folder::Mode mode : {fp::Folder::Mode::FOLD, fp::Folder::Mode::FOLD_2,
		                                    fp::Folder::Mode::PARABOLIC}) {
			const auto moving = [&](std::size_t b) {
				return fp::Folder::Settings{.gain = ramp(b, 0.5f), .mode = mode, .amount = ramp(b + 2, 0.5f)};
			};
			const auto still = [&](std::size_t /*b*/) {
				return fp::Folder::Settings{.gain = 0.3f, .mode = mode, .amount = 0.2f};
			};
			expect(first_difference<fp::Folder, 4>(moving, in)).to_equal(kNoDifference);
			expect(first_difference<fp::Folder, 2>(moving, in)).to_equal(kNoDifference);
			expect(first_difference<fp::Folder, 4>(still, in)).to_equal(kNoDifference);
		}
		// Off 0: a shape ramped down to 0 can undershoot it by rounding, and the next block's first read then trips
		// trunc_nonnegative's debug assertion, in Mono as much as here (a defect of TableShaper's, not of the lanes).
		const auto table = [&](std::size_t b) { return fp::TableShaper::Settings{.shape = 0.05f + ramp(b, 0.95f)}; };
		expect(first_difference<fp::TableShaper, 4>(table, in)).to_equal(kNoDifference);
		expect(first_difference<fp::TableShaper, 2>(table, in)).to_equal(kNoDifference);
		const auto crush = [&](std::size_t b) { return fp::BitCrush::Settings{.levels = 6.f + (ramp(b, 1.f) * 400.f)}; };
		expect(first_difference<fp::BitCrush, 4>(crush, in)).to_equal(kNoDifference);
		expect(first_difference<fp::BitCrush, 2>(crush, in)).to_equal(kNoDifference);
	});

	it("advances each kernel's state as step does", _ {
		std::uniform_real_distribution<f32> unit{0.f, 1.f};
		const auto folder = [&](std::mt19937& rng) {
			return std::pair{fp::Folder::State{.gain = unit(rng) * 0.5f, .amount = unit(rng) * 0.5f},
			                 fp::Folder::Block{.gain = unit(rng) * 0.01f, .amount = unit(rng) * 0.01f}};
		};
		for (const fp::Folder::Mode mode : {fp::Folder::Mode::FOLD, fp::Folder::Mode::FOLD_2,
		                                    fp::Folder::Mode::PARABOLIC}) {
			const auto step_one = [&](const fp::Folder::Block& b, fp::Folder::State& s, f32 x) {
				switch (mode) {
				case fp::Folder::Mode::FOLD:
					static_cast<void>(fp::Folder::step<fp::Folder::Mode::FOLD, f32>({}, b, s, x));
					break;
				case fp::Folder::Mode::FOLD_2:
					static_cast<void>(fp::Folder::step<fp::Folder::Mode::FOLD_2, f32>({}, b, s, x));
					break;
				case fp::Folder::Mode::PARABOLIC:
					static_cast<void>(fp::Folder::step<fp::Folder::Mode::PARABOLIC, f32>({}, b, s, x));
					break;
				}
			};
			expect(first_advance_difference<fp::Folder>(folder, step_one)).to_equal(-1);
		}
		const auto table = [&](std::mt19937& rng) {
			return std::pair{fp::TableShaper::State{.shape = unit(rng)}, fp::TableShaper::Block{.shape = unit(rng) * 0.01f}};
		};
		const auto table_step = [](const fp::TableShaper::Block& b, fp::TableShaper::State& s, f32 x) {
			static_cast<void>(fp::TableShaper::step<f32>({}, b, s, x));
		};
		expect(first_advance_difference<fp::TableShaper>(table, table_step)).to_equal(-1);
		const auto crush = [&](std::mt19937& rng) {
			return std::pair{fp::BitCrush::State{.levels = 6.f + (unit(rng) * 400.f), .started = 1.f},
			                 fp::BitCrush::Block{.levels = unit(rng)}};
		};
		const auto crush_step = [](const fp::BitCrush::Block& b, fp::BitCrush::State& s, f32 x) {
			static_cast<void>(fp::BitCrush::step<f32>({}, b, s, x));
		};
		expect(first_advance_difference<fp::BitCrush>(crush, crush_step)).to_equal(-1);
	});

	it("starts BitCrush on its first block as Mono does, whether that block is shorter than a pack or packed", _ {
		for (const std::size_t opening : {std::size_t{3}, std::size_t{5}, std::size_t{128}}) {
		Mono<fp::BitCrush> mono;
		SampleLanes<fp::BitCrush, 4> lanes;
		const fp::BitCrush::Settings settings{.levels = 12.f};
		mono.configure(settings);
		lanes.configure(settings);
		std::size_t first = kNoDifference;
		std::size_t at = 0;
		for (const std::size_t n : {opening, std::size_t{128}}) {
			std::vector<f32> a(n);
			std::vector<f32> t(n);
			const fp::Signal x{in.data() + at, n};
			mono.render_block(x, fp::Buffer{a});
			lanes.render_block(x, fp::Buffer{t});
			for (std::size_t i = 0; i < n && first == kNoDifference; ++i) {
				if (std::bit_cast<uint32_t>(a[i]) != std::bit_cast<uint32_t>(t[i])) {
					first = at + i;
				}
			}
			at += n;
		}
		expect(first).to_equal(kNoDifference);
		}
	});

	it("renders a generator as Mono does, bit for bit, over ragged blocks", _ {
		Mono<RampGenerator> mono;
		SampleLanes<RampGenerator, 4> lanes;
		std::size_t first = kNoDifference;
		std::size_t at = 0;
		const std::array<f32, 4> levels{0.25f, 1.f, -0.5f, 0.75f};
		for (std::size_t b = 0; b < kBlocks.size(); ++b) {
			const std::size_t n = kBlocks[b];
			mono.configure({.level = levels[b % levels.size()]});
			lanes.configure({.level = levels[b % levels.size()]});
			std::vector<f32> a(n);
			std::vector<f32> t(n);
			mono.render_block(fp::Buffer{a});
			lanes.render_block(fp::Buffer{t});
			for (std::size_t i = 0; i < n && first == kNoDifference; ++i) {
				if (std::bit_cast<uint32_t>(a[i]) != std::bit_cast<uint32_t>(t[i])) {
					first = at + i;
				}
			}
			at += n;
		}
		expect(first).to_equal(kNoDifference);
	});
});
// clang-format on

DELUGE_SPEC(sample_lanes_spec, sample_lanes_spec_body)
