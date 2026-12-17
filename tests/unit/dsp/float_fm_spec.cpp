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

// fp::FmPair, MI's 2-op FM core, and fp::SinePm, a sine with a phase-modulation input: the pair's sidebands sit at
// MI's levels for its ratios, amounts and feedbacks; feedback stays bounded and tails stay finite; a SinePm fed
// nothing is a sine; every Poly lane equals its Mono; NaN settings clamp; digests pin the outputs.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/fm_pair.h"
#include "dsp/float/osc/sine_pm.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"
#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <numbers>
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

[[nodiscard]] fp::FmPair::Settings pair(f32 carrier, f32 modulator, f32 amount, f32 feedback) {
	return {.carrier_frequency = carrier, .modulator_frequency = modulator, .amount = amount, .feedback = feedback};
}

/// Test-only event: replaces a lane's whole state.
void set_state(fp::FmPair::State& s, const fp::FmPair::State& to) {
	s = to;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_fm_spec_body("fp::FmPair and fp::SinePm", ${
	it("are a Poly-ready generator and processor", _ {
		expect(generator_kernel<fp::FmPair>).to_be_true();
		expect(poly_kernel<fp::FmPair>).to_be_true();
		expect(processor_kernel<fp::SinePm>).to_be_true();
		expect(poly_kernel<fp::SinePm>).to_be_true();
	});

#ifndef DSP_SPEC_ON_QEMU
	it("FmPair matches MI's 2-op FM", _ {
		fp::FlushToZero ftz;
		constexpr std::size_t kCarrierBins = 64;
		for (const double ratio : {1.0, 2.0, 3.5}) {
			for (const f32 amount : {0.f, 2.f, 6.f}) {
				for (const f32 feedback : {-1.f, 0.f, 1.f}) {
					const auto carrier = static_cast<f32>(static_cast<double>(kCarrierBins) / static_cast<double>(kN));
					const auto modulator = static_cast<f32>(ratio * static_cast<double>(carrier));
					ref::FmLoop reference{};
					reference.Init();
					Mono<fp::FmPair> ours{pair(carrier, modulator, amount, feedback)};
					// Both start at phase 0 with their settings in place (no ramp in), as the reference does: at integer
					// ratios the sidebands fold onto each other, so their levels hang on the two phases' offset.
					fp::FmPair::State start{};
					start.carrier_frequency = carrier;
					start.modulator_frequency = modulator;
					start.amount = amount;
					start.feedback = feedback;
					ours.on<&set_state>(start);
					static_cast<void>(macro::render(ours, 4096));
					for (int i = 0; i < 4096; ++i) {
						static_cast<void>(reference.Next(carrier, modulator, amount, feedback));
					}
					const std::vector<f32> a = macro::render(ours, kN);
					std::vector<f32> b(kN);
					for (f32& x : b) {
						x = reference.Next(carrier, modulator, amount, feedback);
					}
					const std::vector<double> ma = spectrum::magnitude_spectrum(a);
					const std::vector<double> mb = spectrum::magnitude_spectrum(b);
					if (amount > 4.f && std::fabs(feedback) > 0.5f) {
						// Strong modulation with full feedback is sensitive to its own state: a 1e-6 nudge of the
						// one-pole sends it on another path, and MI's table sine differs from ours by 2e-5. Its
						// spectrum's shape, in 256-bin bands, is what holds.
						for (std::size_t lo = 4; lo < kN / 2; lo += 256) {
							const double la = spectrum::band_db(ma, lo, lo + 256);
							const double lb = spectrum::band_db(mb, lo, lo + 256);
							if (lb > -60.0) {
								expect(std::fabs(la - lb)).to_be_less_than(5.0);
							}
						}
						continue;
					}
					const auto mod_bins = static_cast<long>(std::lround(ratio * kCarrierBins));
					for (long k = -16; k <= 16; ++k) {
						const long bin = std::labs(static_cast<long>(kCarrierBins) + (k * mod_bins));
						if (bin < 4 || bin > static_cast<long>(kN / 2) - 4) {
							continue;
						}
						const double la = 20.0 * std::log10(ma[static_cast<std::size_t>(bin)] + 1e-300);
						const double lb = 20.0 * std::log10(mb[static_cast<std::size_t>(bin)] + 1e-300);
						if (lb > -60.0) {
							expect(std::fabs(la - lb)).to_be_less_than(1.0);
						}
						else {
							expect(la).to_be_less_than(-50.0);
						}
					}
				}
			}
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("feedback stays bounded", _ {
		fp::FlushToZero ftz;
		for (const f32 amount : {0.f, 3.f, 8.f}) {
			Mono<fp::FmPair> fm{};
			f32 worst = 0.f;
			bool finite = true;
			constexpr std::size_t kBlocks = 480000 / 128;
			for (std::size_t b = 0; b < kBlocks; ++b) {
				const f32 feedback = -1.f + (2.f * static_cast<f32>(b) / static_cast<f32>(kBlocks - 1));
				fm.configure(pair(0.013f, 0.029f, amount, feedback));
				for (const f32 x : macro::render(fm, 128)) {
					finite = finite && std::isfinite(x);
					worst = std::max(worst, std::fabs(x));
				}
			}
			expect(finite).to_be_true();
			to_be_at_most(expect(worst), 1.0001f);
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("long tails stay finite", _ {
		fp::FlushToZero ftz;
		for (const f32 feedback : {-1.f, 1.f}) {
			Mono<fp::FmPair> fm{pair(1e-6f, 1e-6f, 8.f, feedback)};
			bool finite = true;
			for (std::size_t b = 0; b < 10'000'000 / 1024; ++b) {
				for (const f32 x : macro::render(fm, 1024, 1024)) {
					finite = finite && std::isfinite(x);
				}
			}
			expect(finite).to_be_true();
		}
	});
#endif

	it("SinePm with zero input is a sine", _ {
		fp::FlushToZero ftz;
		constexpr f32 kF = 0.0123f;
		Mono<fp::SinePm> sine{fp::SinePm::Settings{.frequency = kF}};
		// The first block ramps the frequency in from its initial value; from the second, the phase moves by the
		// ramp's settled value each sample.
		static_cast<void>(macro::process(sine, std::vector<f32>(128)));
		static_cast<void>(macro::process(sine, std::vector<f32>(128)));
		f32 phase = sine.state().phase;
		const f32 increment = sine.state().frequency;
		const std::vector<f32> out = macro::process(sine, std::vector<f32>(4096));
		double worst = 0.0;
		for (const f32 x : out) {
			worst = std::max(worst, std::fabs(static_cast<double>(x) - std::sin(2.0 * std::numbers::pi * static_cast<double>(phase))));
			phase = phase + increment;
			phase = phase >= 1.f ? phase - 1.f : phase;
		}
		to_be_at_most(expect(worst), 2e-6);
	});

	it("a Poly lane equals Mono", _ {
		const auto fm_for = [](std::size_t l, std::size_t b) {
			const f32 lf = static_cast<f32>(l);
			const f32 bf = static_cast<f32>(b);
			return pair(0.004f + (0.03f * lf) + (0.01f * bf), 0.011f + (0.02f * lf), 1.f + lf + bf, -1.f + (0.6f * lf) + (0.2f * bf));
		};
		const auto pm_for = [](std::size_t l, std::size_t b) {
			return fp::SinePm::Settings{.frequency = 0.003f + (0.05f * static_cast<f32>(l)) + (0.01f * static_cast<f32>(b))};
		};
		const auto input_for = [](std::size_t l, std::size_t i) {
			return 2.f * std::sin(0.01f * static_cast<f32>(i * (l + 1)));
		};
		for (const std::size_t block : {128uz, 7uz}) {
			macro::expect_generator_lanes_equal_mono<fp::FmPair, 2>(self, fm_for, block);
			macro::expect_generator_lanes_equal_mono<fp::FmPair, 4>(self, fm_for, block);
			macro::expect_processor_lanes_equal_mono<fp::SinePm, 2>(self, pm_for, input_for, block);
			macro::expect_processor_lanes_equal_mono<fp::SinePm, 4>(self, pm_for, input_for, block);
		}
	});

	it("NaN settings clamp", _ {
		fp::FlushToZero ftz;
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		Mono<fp::FmPair> nan{pair(kNaN, kNaN, kNaN, kNaN)};
		Mono<fp::FmPair> low{pair(1e-6f, 1e-6f, 0.f, 0.f)};
		const std::vector<f32> a = macro::render(nan, 1024);
		expect(macro::bounded(a, 1.0001f)).to_be_true();
		expect(macro::digest(a)).to_equal(macro::digest(macro::render(low, 1024)));
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		Mono<fp::FmPair> inf{pair(kInf, -kInf, kInf, -kInf)};
		expect(macro::bounded(macro::render(inf, 1024), 1.0001f)).to_be_true();
		Mono<fp::SinePm> pm_nan{fp::SinePm::Settings{.frequency = kNaN}};
		Mono<fp::SinePm> pm_low{fp::SinePm::Settings{.frequency = 1e-6f}};
		const std::vector<f32> in(1024, 0.25f);
		expect(macro::digest(macro::process(pm_nan, in))).to_equal(macro::digest(macro::process(pm_low, in)));
	});

	it("matches its digest records", _ {
		fp::FlushToZero ftz;
		Mono<fp::FmPair> fm{pair(0.0137f, 0.0274f, 2.5f, -0.4f)};
		std::vector<f32> a = macro::render(fm, 512);
		fm.configure(pair(0.021f, 0.0735f, 5.f, 0.7f));
		const std::vector<f32> a2 = macro::render(fm, 512, 100);
		a.insert(a.end(), a2.begin(), a2.end());
		expect(macro::digest(a)).to_equal(records::kFmPair);
		Mono<fp::SinePm> pm{fp::SinePm::Settings{.frequency = 0.0091f}};
		std::vector<f32> in(1024);
		for (std::size_t i = 0; i < in.size(); ++i) {
			in[i] = 3.f * std::sin(0.031f * static_cast<f32>(i));
		}
		expect(macro::digest(macro::process(pm, in, 100))).to_equal(records::kSinePm);
	});
});
// clang-format on

DELUGE_SPEC(float_fm_spec, float_fm_spec_body)
