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

// fp::TableShaper and fp::Folder over MI's waveshaper and wavefolder curves, regenerated from their formulas: the
// curves match MI's tables; the shaper and the folders match MI's waveshaping loop; the build runs once; every
// Poly lane equals its Mono; NaN settings and inputs clamp; digests pin the outputs.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/shaping/bit_crush.h"
#include "dsp/float/shaping/clip_drive.h"
#include "dsp/float/shaping/folder.h"
#include "dsp/float/shaping/macro_curves.h"
#include "dsp/float/shaping/table_shaper.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <set>
#include <vector>

#include "reference_mi_macro_tables.h"

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace tables = mi_macro_ref_tables;
namespace macro = deluge::dsp::test::macro;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

[[nodiscard]] std::vector<f32> random_inputs(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

void set_shaper(fp::TableShaper::State& s, const fp::TableShaper::State& to) {
	s = to;
}
void set_folder(fp::Folder::State& s, const fp::Folder::State& to) {
	s = to;
}

/// @p in through a TableShaper whose ramp already sits on @p settings' target (a flat ramp), in one block.
[[nodiscard]] std::vector<f32> settled(const fp::TableShaper::Settings& settings, const std::vector<f32>& in) {
	Mono<fp::TableShaper> k{settings};
	k.on<&set_shaper>(fp::TableShaper::State{.shape = fp::TableShaper::coefficients(settings).shape});
	return macro::process(k, in, in.size());
}

/// @p in through a Folder whose ramp already sits on @p settings' target, in one block.
[[nodiscard]] std::vector<f32> settled(const fp::Folder::Settings& settings, const std::vector<f32>& in) {
	Mono<fp::Folder> k{settings};
	k.on<&set_folder>(fp::Folder::State{.gain = fp::Folder::coefficients(settings).gain});
	return macro::process(k, in, in.size());
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_shapers_spec_body("fp::TableShaper and fp::Folder", ${
	fp::build_macro_curves();

	it("are Poly-ready processors", _ {
		expect(processor_kernel<fp::TableShaper>).to_be_true();
		expect(poly_kernel<fp::TableShaper>).to_be_true();
		expect(processor_kernel<fp::Folder>).to_be_true();
		expect(poly_kernel<fp::Folder>).to_be_true();
	});

	it("generated curves match MI's tables", _ {
		const std::array<const int16_t*, 5> ws{tables::lut_ws_inverse_tan.data(), tables::lut_ws_inverse_sin.data(),
		                                       tables::lut_ws_linear.data(), tables::lut_ws_bump.data(),
		                                       tables::lut_ws_double_bump.data()};
		for (std::size_t c = 0; c < 5; ++c) {
			f32 worst = 0.f;
			for (std::size_t i = 0; i < fp::kWsCurveSize; ++i) {
				worst = std::max(worst, std::fabs(fp::ws_curve(c)[i] - (static_cast<f32>(ws[c][i]) / 32768.f)));
			}
			to_be_at_most(expect(worst), 2.f / 32768.f);
		}
		for (std::size_t c = 0; c < 2; ++c) {
			const auto& want = c == 0 ? tables::lut_fold : tables::lut_fold_2;
			// Exact: MI's printed values round to the same floats as the regenerated ones.
			bool same = true;
			for (std::size_t i = 0; i < fp::kFoldCurveSize; ++i) {
				same = same && std::bit_cast<uint32_t>(fp::fold_curve(c)[i]) == std::bit_cast<uint32_t>(want[i]);
			}
			expect(same).to_be_true();
		}
	});

	it("build is idempotent", _ {
		const f32 before = fp::ws_curve(3)[200];
		fp::build_macro_curves();
		expect(fp::ws_curve(3)[200]).to_equal(before);
	});

	it("TableShaper matches the waveshaping loop", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> in = random_inputs(4096, 1);
		for (const f32 shape : {0.f, 0.13f, 0.5f, 0.77f, 1.f}) {
			const std::vector<f32> out = settled(fp::TableShaper::Settings{.shape = shape}, in);
			f32 worst = 0.f;
			for (std::size_t i = 0; i < in.size(); ++i) {
				worst = std::max(worst, std::fabs(out[i] - ref::Waveshape(in[i], shape)));
			}
			// The regenerated curves are unquantised; MI's are rounded to 1/32768.
			to_be_at_most(expect(worst), 3e-5f);
		}
	});

	it("Folder matches", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> in = random_inputs(4096, 2);
		for (const f32 gain : {0.03f, 0.2f, 0.49f}) {
			const std::vector<f32> fold = settled(fp::Folder::Settings{.gain = gain, .mode = fp::Folder::Mode::FOLD}, in);
			const std::vector<f32> fold_2 = settled(fp::Folder::Settings{.gain = gain, .mode = fp::Folder::Mode::FOLD_2}, in);
			f32 worst = 0.f;
			for (std::size_t i = 0; i < in.size(); ++i) {
				const f32 index = (in[i] * gain) + 0.5f;
				worst = std::max(worst, std::fabs(fold[i] - ref::Fold(index)));
				worst = std::max(worst, std::fabs(fold_2[i] - ref::Fold2(index)));
			}
			to_be_at_most(expect(worst), 1e-5f);
		}
	});

	it("a Poly lane equals Mono", _ {
		const auto input_for = [](std::size_t l, std::size_t i) {
			return std::sin(0.013f * static_cast<f32>(i * (l + 1))) * 1.1f;
		};
		const auto shaper_for = [](std::size_t l, std::size_t b) {
			return fp::TableShaper::Settings{.shape = std::fmod(0.1f + (0.27f * static_cast<f32>(l)) + (0.2f * static_cast<f32>(b)), 1.f)};
		};
		const auto folder_for = [](std::size_t l, std::size_t b) {
			return fp::Folder::Settings{.gain = 0.05f + (0.1f * static_cast<f32>(l)) + (0.03f * static_cast<f32>(b)), .mode = fp::Folder::Mode::FOLD_2};
		};
		for (const std::size_t block : {128uz, 7uz}) {
			macro::expect_processor_lanes_equal_mono<fp::TableShaper, 2>(self, shaper_for, input_for, block);
			macro::expect_processor_lanes_equal_mono<fp::TableShaper, 4>(self, shaper_for, input_for, block);
			macro::expect_processor_lanes_equal_mono<fp::Folder, 2>(self, folder_for, input_for, block);
			macro::expect_processor_lanes_equal_mono<fp::Folder, 4>(self, folder_for, input_for, block);
		}
	});

	it("NaN settings and inputs clamp", _ {
		fp::FlushToZero ftz;
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		const std::vector<f32> wild{kNaN, kInf, -kInf, 3.f, -3.f, 0.5f};
		Mono<fp::TableShaper> shaper_nan{{.shape = kNaN}};
		Mono<fp::TableShaper> shaper_low{{.shape = 0.f}};
		const std::vector<f32> in = random_inputs(256, 3);
		expect(macro::digest(macro::process(shaper_nan, in))).to_equal(macro::digest(macro::process(shaper_low, in)));
		expect(macro::bounded(macro::process(shaper_nan, wild), 1.01f)).to_be_true();
		for (const auto mode : {fp::Folder::Mode::FOLD, fp::Folder::Mode::FOLD_2}) {
			Mono<fp::Folder> folder_nan{{.gain = kNaN, .mode = mode}};
			Mono<fp::Folder> folder_low{{.gain = 0.f, .mode = mode}};
			expect(macro::digest(macro::process(folder_nan, in))).to_equal(macro::digest(macro::process(folder_low, in)));
			Mono<fp::Folder> folder_inf{{.gain = kInf, .mode = mode}};
			expect(macro::bounded(macro::process(folder_inf, wild), 1.1f)).to_be_true();
		}
	});

	it("matches its digest records", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> in = random_inputs(1024, 4);
		Mono<fp::TableShaper> shaper{{.shape = 0.3f}};
		std::vector<f32> a = macro::process(shaper, std::vector<f32>(in.begin(), in.begin() + 512));
		shaper.configure({.shape = 0.85f});
		const std::vector<f32> a2 = macro::process(shaper, std::vector<f32>(in.begin() + 512, in.end()), 100);
		a.insert(a.end(), a2.begin(), a2.end());
		expect(macro::digest(a)).to_equal(records::kTableShaper);
		Mono<fp::Folder> folder{{.gain = 0.1f, .mode = fp::Folder::Mode::FOLD}};
		std::vector<f32> b = macro::process(folder, std::vector<f32>(in.begin(), in.begin() + 512));
		folder.configure({.gain = 0.45f, .mode = fp::Folder::Mode::FOLD});
		const std::vector<f32> b2 = macro::process(folder, std::vector<f32>(in.begin() + 512, in.end()), 100);
		b.insert(b.end(), b2.begin(), b2.end());
		expect(macro::digest(b)).to_equal(records::kFolder);
	});

	context("the layered-drum part stage", _ {
		using Mode = fp::Folder::Mode;
		/// @p in through a Mono at @p settings, its ramps settled first by a block of silence.
		const auto settled_of = []<class K>(const typename K::Settings& settings, const std::vector<f32>& in) {
			Mono<K> k{settings};
			static_cast<void>(macro::process(k, std::vector<f32>(256, 0.f)));
			return macro::process(k, in);
		};
		it("PARABOLIC is linear, (1 + F)·x, below 1 − F", _ {
			std::vector<f32> in;
			for (int i = -100; i <= 100; ++i) {
				in.push_back(0.69f * static_cast<f32>(i) / 100.f);
			}
			const auto y = settled_of.template operator()<fp::Folder>({.gain = 0.f, .mode = Mode::PARABOLIC, .amount = 0.3f}, in);
			for (std::size_t i = 0; i < in.size(); ++i) {
				to_be_at_most(expect(std::fabs(y[i] - (1.3f * in[i]))), 1e-6f); // F ramped to 0.3 to rounding
			}
		});
		it("PARABOLIC folds above it", _ {
			const auto y = settled_of.template operator()<fp::Folder>({.gain = 0.f, .mode = Mode::PARABOLIC, .amount = 0.5f},
			                                                          std::vector<f32>{1.f, -1.f, 0.8f});
			to_be_at_most(expect(std::fabs(y[0] - (1.5f * (1.f - 1.5625f)))), 1e-6f);
			to_be_at_most(expect(std::fabs(y[1] + (1.5f * (1.f - 1.5625f)))), 1e-6f);
			const f32 over = ((0.5f - 1.f) + 0.8f) * 2.5f;
			to_be_at_most(expect(std::fabs(y[2] - (1.5f * (0.8f - (over * over))))), 1e-6f);
		});
		it("FOLD and FOLD_2 ignore the amount", _ {
			const std::vector<f32> in = random_inputs(512, 9);
			for (const Mode mode : {Mode::FOLD, Mode::FOLD_2}) {
				const auto a = settled_of.template operator()<fp::Folder>({.gain = 0.3f, .mode = mode, .amount = 0.f}, in);
				const auto b = settled_of.template operator()<fp::Folder>({.gain = 0.3f, .mode = mode, .amount = 0.5f}, in);
				expect(a).to_equal(b);
			}
		});
		it("BitCrush at 6 levels has 13 output values over [−1, 1]", _ {
			std::vector<f32> in;
			for (int i = -10000; i <= 10000; ++i) {
				in.push_back(static_cast<f32>(i) / 10000.f);
			}
			const auto y = settled_of.template operator()<fp::BitCrush>({.levels = 6.f}, in);
			const std::set<f32> values(y.begin(), y.end());
			expect(values.size()).to_equal(std::size_t{13});
			// Rounded half away from zero.
			const auto h = settled_of.template operator()<fp::BitCrush>({.levels = 2.f}, std::vector<f32>{0.25f, -0.25f, 0.2f});
			expect(h[0]).to_equal(0.5f);
			expect(h[1]).to_equal(-0.5f);
			expect(h[2]).to_equal(0.f);
			// At its finest it passes a float's worth of detail.
			const auto fine = settled_of.template operator()<fp::BitCrush>({}, in);
			for (std::size_t i = 0; i < in.size(); ++i) {
				to_be_at_most(expect(std::fabs(fine[i] - in[i])), 1e-7f);
			}
		});
		it("ClipDrive at 0 is the identity and at 1 a hard clip at 2.016", _ {
			const std::vector<f32> in = random_inputs(2048, 10);
			const auto zero = settled_of.template operator()<fp::ClipDrive>({.drive = 0.f}, in);
			const auto one = settled_of.template operator()<fp::ClipDrive>({.drive = 1.f}, in);
			for (std::size_t i = 0; i < in.size(); ++i) {
				expect(zero[i]).to_equal(in[i]);
				const f32 x = in[i] * (1.f + 0.412537575f); // the drive's 0.4125
				const f32 expected = 2.016f * std::clamp(x, -1.f, 1.f);
				to_be_at_most(expect(std::fabs(one[i] - expected)), 1e-6f);
			}
			const auto loud = settled_of.template operator()<fp::ClipDrive>({.drive = 1.f}, std::vector<f32>{5.f, -5.f});
			expect(loud[0]).to_equal(2.016f);
			expect(loud[1]).to_equal(-2.016f);
		});
		it("NaN settings clamp", _ {
			const f32 nan = std::numeric_limits<f32>::quiet_NaN();
			const std::vector<f32> in = random_inputs(1024, 11);
			expect(macro::bounded(settled_of.template operator()<fp::Folder>({.gain = 0.f, .mode = Mode::PARABOLIC, .amount = nan}, in), 4.f)).to_be_true();
			expect(macro::bounded(settled_of.template operator()<fp::BitCrush>({.levels = nan}, in), 2.f)).to_be_true();
			expect(macro::bounded(settled_of.template operator()<fp::ClipDrive>({.drive = nan}, in), 2.1f)).to_be_true();
			const std::vector<f32> wild{nan, 1e30f, -1e30f, std::numeric_limits<f32>::infinity()};
			expect(macro::bounded(settled_of.template operator()<fp::Folder>({.gain = 0.f, .mode = Mode::PARABOLIC, .amount = 0.5f}, wild), 20.f)).to_be_true();
			expect(macro::bounded(settled_of.template operator()<fp::BitCrush>({.levels = 16777215.f}, wild), 2.f)).to_be_true();
			expect(macro::bounded(settled_of.template operator()<fp::ClipDrive>({.drive = 0.5f}, wild), 4.f)).to_be_true();
		});
		it("steps each Poly lane exactly as Mono", _ {
			const auto input_for = [](std::size_t l, std::size_t i) {
				return 1.1f * std::sin(0.03f * static_cast<f32>((l + 1) * i));
			};
			macro::expect_processor_lanes_equal_mono<fp::Folder, 4>(
			    self, [](std::size_t l, std::size_t b) {
				    return fp::Folder::Settings{.gain = 0.f, .mode = Mode::PARABOLIC,
				                                .amount = 0.1f * static_cast<f32>(l) + 0.05f * static_cast<f32>(b)};
			    }, input_for, 64, 6);
			macro::expect_processor_lanes_equal_mono<fp::BitCrush, 4>(
			    self, [](std::size_t l, std::size_t b) {
				    return fp::BitCrush::Settings{.levels = 3.f + (40.f * static_cast<f32>(l)) + (7.f * static_cast<f32>(b))};
			    }, input_for, 64, 6);
			macro::expect_processor_lanes_equal_mono<fp::ClipDrive, 4>(
			    self, [](std::size_t l, std::size_t b) {
				    return fp::ClipDrive::Settings{.drive = 0.2f * static_cast<f32>(l) + 0.05f * static_cast<f32>(b)};
			    }, input_for, 64, 6);
		});
		it("matches the part stage's records", _ {
			fp::FlushToZero ftz;
			const std::vector<f32> in = random_inputs(1024, 12);
			Mono<fp::Folder> fold{{.gain = 0.f, .mode = Mode::PARABOLIC, .amount = 0.2f}};
			Mono<fp::BitCrush> crush{{.levels = 37.f}};
			Mono<fp::ClipDrive> drive{{.drive = 0.4f}};
			std::vector<f32> f = macro::process(fold, in);
			std::vector<f32> c = macro::process(crush, in);
			std::vector<f32> d = macro::process(drive, in);
			fold.configure({.gain = 0.f, .mode = Mode::PARABOLIC, .amount = 0.45f});
			crush.configure({.levels = 1000.f});
			drive.configure({.drive = 0.9f});
			for (auto* p : {&f, &c, &d}) {
				p->reserve(2048);
			}
			const auto f2 = macro::process(fold, in);
			const auto c2 = macro::process(crush, in);
			const auto d2 = macro::process(drive, in);
			f.insert(f.end(), f2.begin(), f2.end());
			c.insert(c.end(), c2.begin(), c2.end());
			d.insert(d.end(), d2.begin(), d2.end());
			expect(macro::digest(f)).to_equal(records::kFolderParabolic);
			expect(macro::digest(c)).to_equal(records::kBitCrush);
			expect(macro::digest(d)).to_equal(records::kClipDrive);
		});
	});
});
// clang-format on

DELUGE_SPEC(float_shapers_spec, float_shapers_spec_body)
