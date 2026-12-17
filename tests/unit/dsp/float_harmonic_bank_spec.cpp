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

// fp::HarmonicBank<K>, MI's Chebyshev additive bank: each harmonic at its level, the series offset by its first
// harmonic, sparse amplitudes leaving the rest silent, MI's levels, click-free amplitude ramps, every Poly lane
// equal to its Mono, NaN settings clamped, digests pinning the output.

#include "dsp/core/bank.h"
#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/harmonic_bank.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"
#include "spectrum.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <span>
#include <vector>

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace spectrum = deluge::dsp::test::spectrum;
namespace macro = deluge::dsp::test::macro;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr std::size_t kN = 8192;
constexpr double kF0Bins = 64.0;
constexpr f32 kF0 = static_cast<f32>(kF0Bins / static_cast<double>(kN));

template <std::size_t K>
[[nodiscard]] std::array<f32, K> random_amplitudes(uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{0.05f, 1.f};
	std::array<f32, K> a{};
	for (f32& x : a) {
		x = d(rng) / static_cast<f32>(K);
	}
	return a;
}

/// The magnitude spectrum of 8192 samples of @p bank after a 4096-sample settle.
template <std::size_t K>
[[nodiscard]] std::vector<double> settled_spectrum(const typename fp::HarmonicBank<K>::Settings& s) {
	fp::FlushToZero ftz;
	Mono<fp::HarmonicBank<K>> bank{s};
	static_cast<void>(macro::render(bank, 4096));
	return spectrum::magnitude_spectrum(macro::render(bank, kN));
}

/// What MI's level for harmonic h of amplitude a is: a·(1 − 2·min(h·f0, 0.5)).
[[nodiscard]] double expected_db(f32 a, std::size_t h) {
	const double f = std::min(static_cast<double>(kF0) * static_cast<double>(h), 0.5);
	return 20.0 * std::log10(static_cast<double>(a) * (1.0 - (2.0 * f)));
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_harmonic_bank_spec_body("fp::HarmonicBank", ${
	it("is a Poly-ready generator", _ {
		expect(generator_kernel<fp::HarmonicBank<24>>).to_be_true();
		expect(poly_kernel<fp::HarmonicBank<24>>).to_be_true();
	});

#ifndef DSP_SPEC_ON_QEMU
	it("each harmonic sits at its level", _ {
		const auto a = random_amplitudes<24>(3);
		const std::vector<double> m = settled_spectrum<24>({.frequency = kF0, .first_harmonic = 1, .amplitudes = a});
		for (std::size_t h = 1; h <= 24; ++h) {
			expect(std::fabs(spectrum::harmonic_db(m, kF0Bins, h) - expected_db(a[h - 1], h))).to_be_less_than(0.1);
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("first_harmonic offsets the series", _ {
		const auto a = random_amplitudes<24>(5);
		const std::vector<double> m = settled_spectrum<24>({.frequency = kF0, .first_harmonic = 13, .amplitudes = a});
		for (std::size_t h = 1; h < 13; ++h) {
			expect(spectrum::harmonic_db(m, kF0Bins, h)).to_be_less_than(-80.0);
		}
		for (std::size_t h = 13; h <= 36; ++h) {
			expect(std::fabs(spectrum::harmonic_db(m, kF0Bins, h) - expected_db(a[h - 13], h))).to_be_less_than(0.1);
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("sparse organ amplitudes", _ {
		std::array<f32, 12> a{};
		for (const std::size_t h : {1uz, 2uz, 3uz, 4uz, 6uz, 8uz, 10uz, 12uz}) {
			a[h - 1] = 0.1f;
		}
		const std::vector<double> m = settled_spectrum<12>({.frequency = kF0, .first_harmonic = 1, .amplitudes = a});
		for (std::size_t h = 1; h <= 14; ++h) {
			if (h <= 12 && a[h - 1] > 0.f) {
				expect(std::fabs(spectrum::harmonic_db(m, kF0Bins, h) - expected_db(a[h - 1], h))).to_be_less_than(0.1);
			}
			else {
				expect(spectrum::harmonic_db(m, kF0Bins, h)).to_be_less_than(-80.0);
			}
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("matches MI's harmonic oscillator", _ {
		fp::FlushToZero ftz;
		const auto a = random_amplitudes<24>(9);
		ref::HarmonicOscillator<24> reference{};
		reference.Init();
		std::vector<f32> b(4096 + kN);
		for (std::size_t i = 0; i < b.size(); i += 12) {
			reference.Render<1>(kF0, a.data(), b.data() + i, 12);
		}
		const std::vector<double> mb = spectrum::magnitude_spectrum(std::span<const f32>{b}.subspan(4096));
		const std::vector<double> ma = settled_spectrum<24>({.frequency = kF0, .first_harmonic = 1, .amplitudes = a});
		for (std::size_t h = 1; h <= 24; ++h) {
			expect(std::fabs(spectrum::harmonic_db(ma, kF0Bins, h) - spectrum::harmonic_db(mb, kF0Bins, h))).to_be_less_than(0.1);
		}
	});
#endif

	it("amplitudes ramp without clicks", _ {
		fp::FlushToZero ftz;
		std::array<f32, 24> loud{};
		loud.fill(1.f / 24.f);
		Mono<fp::HarmonicBank<24>> bank{{.frequency = 0.003f, .amplitudes = {}}};
		std::vector<f32> out = macro::render(bank, 256);
		bank.configure({.frequency = 0.003f, .amplitudes = loud});
		const std::vector<f32> rise = macro::render(bank, 128);
		const std::vector<f32> steady = macro::render(bank, 1024);
		bank.configure({.frequency = 0.003f, .amplitudes = {}});
		const std::vector<f32> fall = macro::render(bank, 128);
		const f32 steady_step = macro::largest_step(steady);
		to_be_at_most(expect(macro::largest_step(rise)), steady_step * 1.01f);
		to_be_at_most(expect(macro::largest_step(fall)), steady_step * 1.01f);
	});

	context("lanes as harmonics (stride 4)", _ {
		using Stride = fp::HarmonicBankStride4<6>;
		using Serial = fp::HarmonicBank<24>;
		const auto bank_of = [](const Serial::Settings& serial) {
			Bank<Stride, 4, mix::Sum> bank;
			std::array<Stride::Settings, 4> lanes{};
			fp::deinterleave_harmonics<6>(serial, lanes);
			for (std::size_t l = 0; l < 4; ++l) {
				bank.configure(l, lanes[l]);
			}
			return bank;
		};
		it("is a Poly-ready generator", _ {
			expect(generator_kernel<Stride>).to_be_true();
			expect(poly_kernel<Stride>).to_be_true();
		});
		// Both recurrences amplify rounding near their own singular phases (the serial one's 1/cos θ, the stride-4 one's
		// 1/sin 4θ): measured 1.6e-5 apart at worst over 10 s, −96 dBFS.
#ifndef DSP_SPEC_ON_QEMU
		it("stride-4 equals the serial bank within 2e-5", _ {
			fp::FlushToZero ftz;
			for (const uint32_t first : {1U, 2U, 13U}) {
				const Serial::Settings settings{.frequency = 0.0049f, .first_harmonic = first, .amplitudes = random_amplitudes<24>(first)};
				Mono<Serial> serial{settings};
				auto bank = bank_of(settings);
				f32 worst = 0.f;
				std::vector<f32> a(128);
				std::vector<f32> b(128);
				for (std::size_t block = 0; block < 480000 / 128; ++block) {
					serial.render_block(fp::Buffer{a});
					bank.render_block(fp::Buffer{b});
					for (std::size_t i = 0; i < 128; ++i) {
						worst = std::max(worst, std::fabs(a[i] - b[i]));
					}
				}
				to_be_at_most(expect(worst), 2e-5f);
			}
		});
#endif
		it("a Bank lane equals its Mono", _ {
			fp::FlushToZero ftz;
			const Serial::Settings settings{.frequency = 0.0071f, .first_harmonic = 3, .amplitudes = random_amplitudes<24>(21)};
			auto bank = bank_of(settings);
			std::array<Stride::Settings, 4> lanes{};
			fp::deinterleave_harmonics<6>(settings, lanes);
			std::array<Mono<Stride>, 4> mono{};
			std::array<std::vector<f32>, 4> ref{};
			std::vector<f32> out(300);
			for (std::size_t l = 0; l < 4; ++l) {
				mono[l].configure(lanes[l]);
				ref[l].resize(300);
				mono[l].render_block(fp::Buffer{ref[l]});
			}
			bank.render_block(fp::Buffer{out});
			bool same = true;
			for (std::size_t i = 0; i < out.size(); ++i) {
				const f32 want = ((ref[0][i] + ref[1][i]) + ref[2][i]) + ref[3][i];
				same = same && std::bit_cast<uint32_t>(out[i]) == std::bit_cast<uint32_t>(want);
			}
			expect(same).to_be_true();
			for (std::size_t l = 0; l < 4; ++l) {
				const auto bs = bank.state(l);
				const auto ms = mono[l].state();
				expect(std::bit_cast<std::array<uint8_t, sizeof(bs)>>(bs)).to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
			}
		});
		it("matches its own digest record", _ {
			fp::FlushToZero ftz;
			auto bank = bank_of({.frequency = 0.0071f, .first_harmonic = 1, .amplitudes = random_amplitudes<24>(11)});
			std::vector<f32> out(1024);
			for (std::size_t i = 0; i < out.size(); i += 128) {
				bank.render_block(fp::Buffer{out}.subspan(i, 128));
			}
			expect(macro::digest(out)).to_equal(records::kHarmonicStride4);
		});
	});

	it("a Poly lane equals Mono", _ {
		const auto settings_for = [](std::size_t l, std::size_t b) {
			fp::HarmonicBank<24>::Settings s{.frequency = 0.002f + (0.007f * static_cast<f32>(l)) + (0.001f * static_cast<f32>(b)),
			                                 .first_harmonic = 1 + (static_cast<uint32_t>(l) * 3),
			                                 .amplitudes = random_amplitudes<24>(static_cast<uint32_t>((l * 7) + b))};
			return s;
		};
		for (const std::size_t block : {128uz, 7uz}) {
			macro::expect_generator_lanes_equal_mono<fp::HarmonicBank<24>, 2>(self, settings_for, block);
			macro::expect_generator_lanes_equal_mono<fp::HarmonicBank<24>, 4>(self, settings_for, block);
		}
	});

	it("NaN settings clamp", _ {
		fp::FlushToZero ftz;
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		std::array<f32, 8> nans{};
		nans.fill(kNaN);
		Mono<fp::HarmonicBank<8>> nan{{.frequency = kNaN, .first_harmonic = 0, .amplitudes = nans}};
		Mono<fp::HarmonicBank<8>> low{{.frequency = 1e-6f, .first_harmonic = 1, .amplitudes = {}}};
		expect(macro::digest(macro::render(nan, 1024))).to_equal(macro::digest(macro::render(low, 1024)));
		std::array<f32, 8> big{};
		big.fill(std::numeric_limits<f32>::infinity());
		Mono<fp::HarmonicBank<8>> inf{{.frequency = std::numeric_limits<f32>::infinity(), .first_harmonic = 100000000, .amplitudes = big}};
		expect(macro::bounded(macro::render(inf, 1024), 8.f)).to_be_true();
	});

	it("matches its digest records", _ {
		fp::FlushToZero ftz;
		Mono<fp::HarmonicBank<24>> bank{{.frequency = 0.0071f, .first_harmonic = 1, .amplitudes = random_amplitudes<24>(11)}};
		std::vector<f32> out = macro::render(bank, 512);
		bank.configure({.frequency = 0.0113f, .first_harmonic = 5, .amplitudes = random_amplitudes<24>(12)});
		const std::vector<f32> more = macro::render(bank, 512, 100);
		out.insert(out.end(), more.begin(), more.end());
		expect(macro::digest(out)).to_equal(records::kHarmonicBank);
	});
});
// clang-format on

DELUGE_SPEC(float_harmonic_bank_spec, float_harmonic_bank_spec_body)
