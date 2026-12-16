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
#include "dsp/float/wavetable/builtin/builtin.h"

#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/fft/real_fft.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace deluge::dsp::fp::wavetable {

namespace {

/// The built-ins' names, by Builtin.
constexpr std::array<std::pair<std::string_view, Builtin>, 4> kNames{{
    {"harmonic-scan", Builtin::HarmonicScan},
    {"vowels", Builtin::Vowels},
    {"sine-saw", Builtin::SineSaw},
    {"drawbars", Builtin::Drawbars},
}};

/// The read rate a Vowels build without one places its formants for.
constexpr f32 kDefaultRateHz = 44100.f;

/// A vowel's three formants, in Hz.
using Formants = std::array<f32, 3>;
constexpr std::array<Formants, 5> kVowels{{
    {730.f, 1090.f, 2440.f}, // A
    {530.f, 1840.f, 2480.f}, // E
    {270.f, 2290.f, 3010.f}, // I
    {570.f, 840.f, 2410.f},  // O
    {300.f, 870.f, 2240.f},  // U
}};
constexpr Formants kBandwidths{90.f, 110.f, 170.f};
constexpr Formants kFormantGains{1.f, 0.55f, 0.3f};

/// The drawbar harmonics and three registrations' levels (0 … 8), mellow, middle, bright.
constexpr std::array<std::size_t, 7> kDrawbarHarmonics{1, 2, 3, 4, 6, 8, 10};
constexpr std::array<std::array<f32, 7>, 3> kRegistrations{{
    {8.f, 5.f, 0.f, 3.f, 0.f, 0.f, 0.f},
    {8.f, 8.f, 5.f, 5.f, 3.f, 0.f, 0.f},
    {8.f, 8.f, 8.f, 8.f, 8.f, 6.f, 6.f},
}};

/// The frame position of @p frame among @p frames, 0 … 1.
[[nodiscard]] f32 position(uint32_t frame, uint32_t frames) {
	return frames > 1 ? static_cast<f32>(frame) / static_cast<f32>(frames - 1) : 0.f;
}

void harmonic_scan(f32 t, std::span<f32, kBuiltinHarmonics> a) {
	constexpr f32 kWidth = 0.7f;
	const f32 centre = 1.f + (23.f * t);
	a[1] = 0.5f;
	for (std::size_t h = 1; h < a.size(); ++h) {
		const f32 d = (static_cast<f32>(h) - centre) / kWidth;
		a[h] += std::exp(-0.5f * d * d);
	}
}

void vowels(f32 t, f32 f0_hz, std::span<f32, kBuiltinHarmonics> a) {
	const f32 at = t * static_cast<f32>(kVowels.size() - 1);
	const std::size_t from = std::min(static_cast<std::size_t>(at), kVowels.size() - 2);
	const f32 frac = at - static_cast<f32>(from);
#pragma clang loop vectorize(disable) interleave(disable) // a spectrum built once a table: nothing to gain
	for (std::size_t h = 1; h < a.size(); ++h) {
		const f32 f = static_cast<f32>(h) * f0_hz;
		f32 sum = 0.f;
		for (std::size_t k = 0; k < 3; ++k) {
			const f32 centre = kVowels[from][k] + ((kVowels[from + 1][k] - kVowels[from][k]) * frac);
			const f32 d = (f - centre) / (0.5f * kBandwidths[k]);
			sum += kFormantGains[k] / std::sqrt(1.f + (d * d));
		}
		a[h] = sum / std::sqrt(static_cast<f32>(h));
	}
}

void sine_saw(f32 t, std::span<f32, kBuiltinHarmonics> a) {
	const f32 count = 1.f + (120.f * t * t);
	const auto full = static_cast<std::size_t>(count);
	const f32 edge = count - static_cast<f32>(full);
#pragma clang loop vectorize(disable) interleave(disable) // a spectrum built once a table: nothing to gain
	for (std::size_t h = 1; h <= full && h < a.size(); ++h) {
		a[h] = 1.f / static_cast<f32>(h);
	}
	if (full + 1 < a.size()) {
		a[full + 1] = edge / static_cast<f32>(full + 1);
	}
}

void drawbars(f32 t, std::span<f32, kBuiltinHarmonics> a) {
	const f32 at = t * static_cast<f32>(kRegistrations.size() - 1);
	const std::size_t from = std::min(static_cast<std::size_t>(at), kRegistrations.size() - 2);
	const f32 frac = at - static_cast<f32>(from);
	for (std::size_t k = 0; k < kDrawbarHarmonics.size(); ++k) {
		const f32 level = kRegistrations[from][k] + ((kRegistrations[from + 1][k] - kRegistrations[from][k]) * frac);
		a[kDrawbarHarmonics[k]] = level / 8.f;
	}
}

/// Builds @p b once, Vowels' formants placed for @p f0_hz, into @p table and @p gains.
[[nodiscard]] BuildError build_once(Builtin b, Kind kind, f32 f0_hz, std::span<int16_t> table,
                                    std::span<f32, kSawBands> gains, Scratch scratch, TransformFor transforms) {
	constexpr int32_t kMagnitude = 11; // log2(kBuiltinCycle)
	const fft::RealFft* inverse = transforms(kMagnitude);
	if (inverse == nullptr) {
		return BuildError::NO_TRANSFORM;
	}
	constexpr std::size_t kBins = (kBuiltinCycle / 2) + 1;
	if (scratch.bins.size() < kBins) {
		return BuildError::NOT_LOADABLE;
	}
	const uint32_t cycles = builtin_cycles(b);
	TableBuilder builder{{.cycle_size = kBuiltinCycle, .cycles = cycles}, kind, scratch, transforms};
	std::array<f32, kBuiltinHarmonics> amplitudes{};
	const std::span<fft::Complex> bins = scratch.bins.first(kBins);
	for (uint32_t j = 0; j < cycles; ++j) {
		builtin_spectrum(b, j, f0_hz, amplitudes);
		f32 sum = 0.f;
#pragma clang loop vectorize(disable) interleave(disable) // once a cycle, and the sum keeps its order
		for (const f32 x : amplitudes) {
			sum += x;
		}
		const f32 scale = 1.f / std::max(1.f, sum); // the cycle within ±1
		// The unscaled inverse makes x_n = Σ Re(2X_h e^(2πihn/N)): X_h = −i·a/2 is a sine of amplitude a.
		std::ranges::fill(bins, fft::Complex{.r = 0.f, .i = 0.f});
#pragma clang loop vectorize(disable) interleave(disable) // a short fill before an FFT: nothing to gain
		for (std::size_t h = 1; h < kBuiltinHarmonics; ++h) {
			bins[h] = {.r = 0.f, .i = -0.5f * amplitudes[h] * scale};
		}
		inverse->inverse(bins, builder.cycle_input());
		if (const BuildError e = builder.add_cycle(); e != BuildError::NONE) {
			return e;
		}
	}
	return builder.finish(table, gains);
}

} // namespace

std::optional<BuiltinRequest> parse_builtin(std::string_view path) {
	constexpr std::string_view kPrefix = "builtin:";
	if (!path.starts_with(kPrefix)) {
		return std::nullopt;
	}
	path.remove_prefix(kPrefix.size());
	const std::size_t at = path.find('@');
	const std::string_view name = path.substr(0, at);
	const auto* found = std::ranges::find(kNames, name, &std::pair<std::string_view, Builtin>::first);
	if (found == kNames.end()) {
		return std::nullopt;
	}
	BuiltinRequest request{.which = found->second};
	if (at == std::string_view::npos) {
		return request;
	}
	const std::string_view digits = path.substr(at + 1);
	if (digits.empty() || digits.size() > 9) {
		return std::nullopt;
	}
	uint32_t rate = 0;
	for (const char c : digits) {
		if (c < '0' || c > '9') {
			return std::nullopt;
		}
		rate = (rate * 10) + static_cast<uint32_t>(c - '0');
	}
	if (rate == 0) {
		return std::nullopt;
	}
	request.rate_hz = rate;
	return request;
}

f32 band_centre_hz(std::size_t band, f32 rate_hz) {
	return rate_hz * std::exp2(static_cast<f32>(band) - 11.5f);
}

void builtin_spectrum(Builtin b, uint32_t frame, f32 f0_hz, std::span<f32, kBuiltinHarmonics> amplitudes) {
	std::ranges::fill(amplitudes, 0.f);
	const f32 t = position(frame, builtin_cycles(b));
	switch (b) {
	case Builtin::HarmonicScan:
		harmonic_scan(t, amplitudes);
		break;
	case Builtin::Vowels:
		vowels(t, f0_hz, amplitudes);
		break;
	case Builtin::SineSaw:
		sine_saw(t, amplitudes);
		break;
	case Builtin::Drawbars:
		drawbars(t, amplitudes);
		break;
	}
	amplitudes[0] = 0.f;
}

BuildError build_builtin(Builtin b, Kind kind, f32 rate_hz, std::span<int16_t> table, std::span<f32, kSawBands> gains,
                         std::span<int16_t> band_scratch, Scratch scratch, TransformFor transforms) {
	const uint32_t frames = frames_for(kind, builtin_cycles(b));
	const std::size_t samples = table_samples(frames);
	if (table.size() < samples) {
		return BuildError::NOT_LOADABLE;
	}
	if (b != Builtin::Vowels) {
		return build_once(b, kind, 0.f, table, gains, scratch, transforms);
	}
	if (band_scratch.size() < samples) {
		return BuildError::NOT_LOADABLE;
	}
	const f32 rate = rate_hz > 0.f ? rate_hz : kDefaultRateHz;
	std::array<f32, kSawBands> band_gains{};
	for (std::size_t band = 0; band < kSawBands; ++band) {
		if (const BuildError e =
		        build_once(b, kind, band_centre_hz(band, rate), band_scratch, band_gains, scratch, transforms);
		    e != BuildError::NONE) {
			return e;
		}
		const std::size_t from = band_offset(frames, band);
		std::copy_n(band_scratch.begin() + static_cast<std::ptrdiff_t>(from), band_samples(frames, band),
		            table.begin() + static_cast<std::ptrdiff_t>(from));
		gains[band] = band_gains[band];
	}
	return BuildError::NONE;
}

} // namespace deluge::dsp::fp::wavetable
