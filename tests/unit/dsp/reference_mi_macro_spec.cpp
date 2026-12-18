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

// The vendored MI macro-oscillator reference (reference_mi_macro.h) and the spectrum helper the Macro kernels'
// character checks read (spectrum.h): the helper finds a sine where it is, and the reference's variable-shape saw
// is band-limited, so the checks built on the two measure what they claim. Host only.

#include "dsp/core/sample.h"
#include "reference_mi_macro.h"
#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace spectrum = deluge::dsp::test::spectrum;

namespace {

constexpr std::size_t kN = 8192;
constexpr double kFs = 48000.0;

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe reference_mi_macro_spec_body("the MI macro-oscillator reference and the spectrum helper", ${
	it("magnitude_spectrum finds a sine's bin", _ {
		for (const double bin : {37.0, 75.0, 1000.3, 3000.7}) {
			std::vector<f32> x(kN);
			for (std::size_t i = 0; i < kN; ++i) {
				x[i] = static_cast<f32>(0.5 * std::sin(2.0 * std::numbers::pi * bin * static_cast<double>(i)
				                                       / static_cast<double>(kN)));
			}
			const std::vector<double> m = spectrum::magnitude_spectrum(x);
			expect(m.size()).to_equal(kN / 2 + 1);
			expect(std::fabs(static_cast<double>(spectrum::peak_bin(m)) - bin)).to_be_less_than(1.5);
			expect(std::fabs(spectrum::peak_hz(m, kFs) - (bin * kFs / static_cast<double>(kN))))
			    .to_be_less_than(kFs / static_cast<double>(kN));
		}
	});

	it("the reference saw is band-limited", _ {
		// 440 Hz rounded to a whole bin, so every harmonic sits on one and the Hann window leaks nothing past it.
		const double f0_bins = std::round(440.0 * static_cast<double>(kN) / kFs);
		const auto f0 = static_cast<f32>(f0_bins / static_cast<double>(kN));
		ref::VariableShapeOscillator osc{};
		osc.Init();
		std::vector<f32> warm(4096);
		osc.Render(f0, 0.5f, 0.5f, warm.data(), warm.size());
		std::vector<f32> x(kN);
		for (std::size_t i = 0; i < kN; i += 12) {
			osc.Render(f0, 0.5f, 0.5f, x.data() + i, std::min<std::size_t>(12, kN - i));
		}
		const std::vector<double> m = spectrum::magnitude_spectrum(x);
		expect(spectrum::alias_floor_db(m, f0_bins)).to_be_less_than(-40.0);
		// A saw: the second harmonic is half the first, −6 dB.
		expect(std::fabs(spectrum::harmonic_db(m, f0_bins, 2) - spectrum::harmonic_db(m, f0_bins, 1) + 6.02))
		    .to_be_less_than(0.5);
	});

	it("a naive saw is not band-limited", _ {
		const double f0_bins = std::round(4000.0 * static_cast<double>(kN) / kFs);
		const double f0 = f0_bins / static_cast<double>(kN);
		std::vector<f32> x(kN);
		double phase = 0.0;
		for (f32& s : x) {
			s = static_cast<f32>((2.0 * phase) - 1.0);
			phase += f0;
			phase -= std::floor(phase);
		}
		expect(spectrum::alias_floor_db(spectrum::magnitude_spectrum(x), f0_bins)).to_be_greater_than(-40.0);
	});
});
// clang-format on

DELUGE_SPEC(reference_mi_macro_spec, reference_mi_macro_spec_body)
