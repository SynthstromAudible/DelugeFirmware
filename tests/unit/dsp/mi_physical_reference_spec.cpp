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

// The modal bank and the string, with their voicing, against MI's own resonator and string (reference_mi_physical.h)
// by character, not by bits: at MI's 48 kHz, MI in its 24-sample blocks and ours in 128, the same knobs and an
// impulse, each channel's first partials sit at the same frequencies (3 cents), decay at the same rates (10%), and the
// first half second has the same level (1 dB). It guards the voicing, not the kernels' arithmetic. Host only.

#include "dsp/core/mono.h"
#include "dsp/core/types.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/flush_to_zero.h"
#include "dsp/float/physical/modal_bank.h"
#include "dsp/float/physical/string.h"
#include "dsp/float/physical/voicing.h"

#include "reference_mi_physical.h"

#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdio>
#include <numbers>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace voicing = deluge::dsp::fp::voicing;

namespace {

constexpr f32 kRate = 48000.f;
constexpr std::size_t kLength = 48000; // one second, analysed
/// Both run this long on silence before the impulse, so that every per-block interpolator has settled (MI's start
/// from zero: its first block ramps the string's FIR gain and delay compensation up from 0, which would swallow an
/// impulse at sample 0, as a running module never would). A multiple of both block sizes.
constexpr std::size_t kWarm = 1920;
constexpr std::size_t kTotal = kWarm + kLength;
constexpr std::size_t kOurBlock = 128;
constexpr std::size_t kMiBlock = 24;

struct Stereo {
	std::vector<f32> out = std::vector<f32>(kTotal, 0.f);
	std::vector<f32> aux = std::vector<f32>(kTotal, 0.f);
	/// Drops the warm-up, leaving the impulse at sample 0.
	void trim() {
		out.erase(out.begin(), out.begin() + kWarm);
		aux.erase(aux.begin(), aux.begin() + kWarm);
	}
};

/// Silence, then an impulse at kWarm.
[[nodiscard]] std::vector<f32> impulse_after_warm_up() {
	std::vector<f32> in(kTotal, 0.f);
	in[kWarm] = 1.f;
	return in;
}

/// |DFT| of @p y under a Hann window from @p start, @p window long, at @p f cycles per sample.
[[nodiscard]] double magnitude_at(const std::vector<f32>& y, double f, std::size_t start, std::size_t window) {
	std::complex<double> acc{};
	const std::complex<double> turn = std::polar(1.0, -2.0 * std::numbers::pi * f);
	std::complex<double> rotor{1.0, 0.0};
	for (std::size_t i = 0; i < window; ++i) {
		const double hann = 0.5 - (0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / window));
		acc += hann * static_cast<double>(y[start + i]) * rotor;
		rotor *= turn;
	}
	return std::abs(acc);
}

/// The strongest spectral peak of @p y within ±@p width (relative) of @p around, scanned in 0.5-cent steps and refined
/// by a parabola.
[[nodiscard]] double peak_frequency(const std::vector<f32>& y, double around, double width, std::size_t window) {
	const double step = std::pow(2.0, 0.5 / 1200.0);
	double best = around;
	double best_m = -1.0;
	for (double f = around * (1.0 - width); f <= around * (1.0 + width); f *= step) {
		const double m = magnitude_at(y, f, 0, window);
		if (m > best_m) {
			best_m = m;
			best = f;
		}
	}
	const double a = magnitude_at(y, best / step, 0, window);
	const double c = magnitude_at(y, best * step, 0, window);
	const double denominator = a - (2.0 * best_m) + c;
	const double offset = denominator == 0.0 ? 0.0 : 0.5 * (a - c) / denominator;
	return best * std::pow(step, offset);
}

/// The decay rate, in nepers per sample, of @p y's component at @p f, from its magnitude in two windows.
[[nodiscard]] double decay_rate(const std::vector<f32>& y, double f, std::size_t later) {
	constexpr std::size_t kWindow = 4096;
	const double early = magnitude_at(y, f, 0, kWindow);
	const double late = magnitude_at(y, f, later, kWindow);
	return std::log(early / late) / static_cast<double>(later);
}

[[nodiscard]] double rms_db(const std::vector<f32>& y, std::size_t n) {
	double acc = 0.0;
	for (std::size_t i = 0; i < n; ++i) {
		acc += static_cast<double>(y[i]) * static_cast<double>(y[i]);
	}
	return 10.0 * std::log10(acc / static_cast<double>(n));
}

[[nodiscard]] double cents(double ratio) {
	return 1200.0 * std::log2(ratio);
}

/// Each channel of @p ours and @p mi agrees at @p partials (cycles per sample): frequency within 3 cents, decay within
/// 10% (where the partial decays measurably), level of the first half second within 1 dB; and at @p envelope (modes
/// too broad or crowded to resolve as peaks) the spectrum's magnitude within 1 dB.
void expect_same_character(auto& self, const Stereo& ours, const Stereo& mi,
                           const std::array<std::vector<double>, 2>& partials, const char* what,
                           const std::array<std::vector<double>, 2>& envelope = {}) {
	const std::array<const std::vector<f32>*, 2> o{&ours.out, &ours.aux};
	const std::array<const std::vector<f32>*, 2> m{&mi.out, &mi.aux};
	for (std::size_t ch = 0; ch < 2; ++ch) {
		const double level_ours = rms_db(*o[ch], kLength / 2);
		const double level_mi = rms_db(*m[ch], kLength / 2);
		if (std::fabs(level_ours - level_mi) >= 1.0) {
			printf("  %s ch %zu: level %.2f dB against %.2f dB\n", what, ch, level_ours, level_mi);
		}
		expect(std::fabs(level_ours - level_mi)).to_be_less_than(1.0);
		for (const double f : envelope[ch]) {
			constexpr std::size_t kWindow = 4096;
			const double db =
			    20.0 * std::log10(magnitude_at(*o[ch], f, 0, kWindow) / magnitude_at(*m[ch], f, 0, kWindow));
			if (std::fabs(db) >= 1.0) {
				printf("  %s ch %zu: spectrum at %.6f differs by %.2f dB\n", what, ch, f, db);
			}
			expect(std::fabs(db)).to_be_less_than(1.0);
		}
		for (const double f : partials[ch]) {
			const double fm = peak_frequency(*m[ch], f, 0.01, 16384);
			const double fo = peak_frequency(*o[ch], fm, 0.005, 16384);
			if (std::fabs(cents(fo / fm)) >= 3.0) {
				printf("  %s ch %zu: partial %.6f at %.6f against %.6f\n", what, ch, f, fo, fm);
			}
			expect(std::fabs(cents(fo / fm))).to_be_less_than(3.0);
			const double rm = decay_rate(*m[ch], fm, 24000);
			const double ro = decay_rate(*o[ch], fm, 24000);
			// Below 1e-6 nepers per sample (a T60 beyond two minutes) the windows' leakage is the measurement.
			if (rm > 1e-6) {
				if (std::fabs(ro / rm - 1.0) >= 0.1) {
					printf("  %s ch %zu: partial %.6f decays %.3g against %.3g\n", what, ch, fm, ro, rm);
				}
				expect(std::fabs(ro / rm - 1.0)).to_be_less_than(0.1);
			}
		}
	}
}

/// Ours and MI's resonator at @p hz with the knobs given, from an impulse; the first eight partials of each channel.
void expect_resonator_like_mi(auto& self, f32 hz, f32 structure, f32 brightness, f32 damping) {
	fp::FlushToZero ftz;
	const voicing::ModalKnobs knobs{.sample_rate = kRate,
	                                .frequency_hz = hz,
	                                .structure = structure,
	                                .brightness = brightness,
	                                .damping = damping,
	                                .position = 0.3f,
	                                .spread = 1.f,
	                                .resolution = 64};
	fp::ModalBank<64>::Settings settings{};
	voicing::modal_voicing<64>(knobs, settings);
	Mono<fp::ModalBank<64>> bank{settings};
	const std::vector<f32> in = impulse_after_warm_up();
	Stereo ours;
	for (std::size_t i = 0; i < kTotal; i += kOurBlock) {
		bank.configure(settings);
		bank.render_block(fp::Signal{in}.subspan(i, kOurBlock), fp::Buffer{ours.out}.subspan(i, kOurBlock),
		                  fp::Buffer{ours.aux}.subspan(i, kOurBlock));
	}
	mi_reference::Resonator rings;
	rings.Init();
	rings.set_frequency(hz / kRate);
	rings.set_structure(structure);
	rings.set_brightness(brightness);
	rings.set_damping(damping);
	rings.set_position(0.3f);
	rings.set_resolution(64);
	Stereo mi;
	for (std::size_t i = 0; i < kTotal; i += kMiBlock) {
		rings.Process(in.data() + i, mi.out.data() + i, mi.aux.data() + i, kMiBlock);
	}
	ours.trim();
	mi.trim();
	// The first sixteen modes, eight per channel, where a mode is a resolvable peak: Q at least 20, and no other mode
	// of its channel within 3%. A broad or crowded mode's "peak" is where its neighbours' skirts happen to sum, which
	// moves with differences far below hearing (the two agree sample by sample to about 1e-4 of full scale).
	std::array<std::vector<double>, 2> partials{};
	std::array<std::vector<double>, 2> envelope{};
	for (std::size_t i = 0; i < 16 && i < settings.active; ++i) {
		const f32 f = settings.modes[i].frequency;
		bool isolated = settings.modes[i].q >= 20.f && f < 0.45f;
		for (std::size_t j = i % 2; j < settings.active; j += 2) {
			if (j != i && std::fabs(settings.modes[j].frequency - f) < 0.03f * f) {
				isolated = false;
			}
		}
		(isolated ? partials : envelope)[i % 2].push_back(static_cast<double>(f));
	}
	char what[96];
	snprintf(what, sizeof(what), "resonator s=%.2f b=%.2f d=%.2f", structure, brightness, damping);
	expect_same_character(self, ours, mi, partials, what, envelope);
}

/// Ours and MI's string at @p hz from an impulse; the first eight partials, found in MI's output near n·f0 (within 15%,
/// which dispersion's stretch stays inside for the partials compared).
void expect_string_like_mi(auto& self, f32 hz, f32 structure) {
	fp::FlushToZero ftz;
	using String = fp::String<fp::delay::Layout::CONTIGUOUS>;
	const voicing::StringKnobs knobs{.sample_rate = kRate,
	                                 .frequency_hz = hz,
	                                 .structure = structure,
	                                 .brightness = 0.5f,
	                                 .damping = 0.5f,
	                                 .position = 0.3f};
	String::Settings settings{};
	voicing::string_voicing(knobs, settings);
	std::vector<f32> string_line(fp::delay::storage_size<fp::delay::Layout::CONTIGUOUS, f32>(2048), 0.f);
	std::vector<f32> stretch_line(fp::delay::storage_size<fp::delay::Layout::CONTIGUOUS, f32>(1024), 0.f);
	Mono<String> string{settings};
	string.set_memory({.string = {.data = string_line.data(), .length = 2048},
	                   .stretch = {.data = stretch_line.data(), .length = 1024}});
	const std::vector<f32> in = impulse_after_warm_up();
	const std::vector<f32> silence(kTotal, 0.f);
	Stereo ours;
	for (std::size_t i = 0; i < kTotal; i += kOurBlock) {
		string.configure(settings);
		string.render_block(fp::Signal{in}.subspan(i, kOurBlock), fp::Signal{silence}.subspan(i, kOurBlock),
		                    fp::Buffer{ours.out}.subspan(i, kOurBlock), fp::Buffer{ours.aux}.subspan(i, kOurBlock));
	}
	mi_reference::String rings;
	rings.Init(settings.mode == String::Mode::DISPERSION, hz / kRate);
	rings.set_dispersion(settings.dispersion);
	rings.set_brightness(knobs.brightness);
	rings.set_damping(knobs.damping);
	rings.set_position(knobs.position);
	Stereo mi;
	for (std::size_t i = 0; i < kTotal; i += kMiBlock) {
		rings.Process(in.data() + i, mi.out.data() + i, mi.aux.data() + i, kMiBlock);
	}
	ours.trim();
	mi.trim();
	std::array<std::vector<double>, 2> partials{};
	const double f0 = static_cast<double>(hz / kRate);
	for (int n = 1; n <= 8; ++n) {
		const double near = peak_frequency(mi.out, f0 * n, 0.15, 16384);
		partials[0].push_back(near);
		partials[1].push_back(near);
	}
	char what[64];
	snprintf(what, sizeof(what), "string %.0f Hz s=%.2f", static_cast<double>(hz), static_cast<double>(structure));
	expect_same_character(self, ours, mi, partials, what);
}

} // namespace

// clang-format off
describe mi_physical_reference_spec_body("the modal bank and the string against MI's", ${
	voicing::build_tables();
	it("rings as MI's resonator does across structure, brightness and damping", _ {
		for (const f32 structure : {0.f, 0.25f, 0.75f}) {
			for (const f32 brightness : {0.2f, 0.8f}) {
				for (const f32 damping : {0.3f, 0.8f}) {
					expect_resonator_like_mi(self, 110.f, structure, brightness, damping);
				}
			}
		}
	});
	it("rings as MI's string does, plain and dispersed, at 110 and 440 Hz", _ {
		for (const f32 hz : {110.f, 440.f}) {
			expect_string_like_mi(self, hz, 0.25f);
			expect_string_like_mi(self, hz, 0.75f);
		}
	});
});
// clang-format on

DELUGE_SPEC(mi_physical_reference_spec, mi_physical_reference_spec_body)
