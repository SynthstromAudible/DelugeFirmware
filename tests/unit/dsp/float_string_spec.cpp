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

// fp::String: Karplus-Strong with dispersion over owner-held lines. Its pitch holds across the range, the reduced-rate
// low notes included; it decays as its per-period loss implies; it is silent on silence, never reads line memory it has
// not written, stretches its partials with dispersion, and every Poly lane equals its Mono bit for bit.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/physical/string.h"

#include "float_kernel_records.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_least'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using fp::delay::Layout;

// The spec's own float arithmetic rounds as written; its unsafe-math twin compares against IEEE order.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using String = fp::String<Layout::CONTIGUOUS>;
static_assert(mixer_kernel<String> && stereo_output_kernel<String> && has_memory<String> && poly_kernel<String>);

constexpr f32 kRate = 44100.f;
constexpr uint32_t kStringLength = 2048;
constexpr uint32_t kStretchLength = 1024;

[[nodiscard]] uint32_t bits(f32 x) {
	return std::bit_cast<uint32_t>(x);
}

[[nodiscard]] uint32_t digest(std::span<const f32> out) {
	uint32_t h = 2166136261U;
	for (f32 x : out) {
		h = (h ^ std::bit_cast<uint32_t>(x)) * 16777619U;
	}
	return h;
}

[[nodiscard]] std::vector<f32> noise(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

/// The phase delay, in steps, of the loop's low-pass (fp::Svf's section, Q = 0.5, at @p fc) at a period of @p period
/// steps: the bilinear transform of 1/(s² + 2s + 1) prewarped to fc.
[[nodiscard]] double low_pass_delay(double fc, double period) {
	const double g = std::tan(std::numbers::pi * fc);
	const double w = 2.0 * std::numbers::pi / period;
	const std::complex<double> z = std::polar(1.0, w);
	const std::complex<double> s = (1.0 / g) * (1.0 - (1.0 / z)) / (1.0 + (1.0 / z));
	const std::complex<double> h = 1.0 / ((s * s) + (2.0 * s) + 1.0);
	return -std::arg(h) / w;
}

/// Settings for a near-lossless string at @p hz: brightness 1 (the FIR a pure one-step delay), the loop's low-pass at
/// 0.45, and the compensation that cancels its phase delay at the fundamental.
[[nodiscard]] String::Settings tuned(f32 hz, f32 damping = 0.9995f) {
	const double period = std::min(static_cast<double>(kRate / hz), static_cast<double>(kStringLength - 4));
	constexpr double kCutoff = 0.45;
	return {.frequency = hz / kRate,
	        .damping = damping,
	        .brightness = 1.f,
	        .loop_cutoff = static_cast<f32>(kCutoff),
	        .delay_compensation = static_cast<f32>(1.0 - (low_pass_delay(kCutoff, period) / period)),
	        .dispersion = 0.f,
	        .position = 0.3f,
	        .noise_filter = 0.5f,
	        .line_length = static_cast<f32>(kStringLength),
	        .mode = String::Mode::PLAIN};
}

/// One string's lines, owned here as an engine would own them.
template <Layout L, class V>
struct Lines {
	std::vector<f32> string = std::vector<f32>(fp::delay::storage_size<L, V>(kStringLength), 0.f);
	std::vector<f32> stretch = std::vector<f32>(fp::delay::storage_size<L, V>(kStretchLength), 0.f);
	[[nodiscard]] typename fp::String<L>::Memory memory() {
		return {.string = {.data = string.data(), .length = kStringLength},
		        .stretch = {.data = stretch.data(), .length = kStretchLength}};
	}
};

struct Out {
	std::vector<f32> out;
	std::vector<f32> aux;
};

/// @p n samples of a Mono string from settings @p s, excited by @p x, its noise input @p nz.
Out run(const String::Settings& s, const std::vector<f32>& x, const std::vector<f32>& nz, std::size_t block = 128,
        f32 garbage = 0.f) {
	Lines<Layout::CONTIGUOUS, f32> lines;
	std::fill(lines.string.begin(), lines.string.end(), garbage);
	std::fill(lines.stretch.begin(), lines.stretch.end(), garbage);
	Mono<String> mono{s};
	mono.set_memory(lines.memory());
	Out o{std::vector<f32>(x.size()), std::vector<f32>(x.size())};
	for (std::size_t i = 0; i < x.size(); i += block) {
		const std::size_t n = std::min(block, x.size() - i);
		mono.render_block(fp::Signal{x}.subspan(i, n), fp::Signal{nz}.subspan(i, n), fp::Buffer{o.out}.subspan(i, n),
		                  fp::Buffer{o.aux}.subspan(i, n));
	}
	return o;
}

/// A pluck: four samples of 1, so that a reduced-rate string, which takes its input only on the samples its loop
/// steps (as MI's does), takes some of it.
/// As run(), over a stiffness line of @p stretch_length samples (MI's macro-oscillator's is 256).
Out run_with_stretch(const String::Settings& s, const std::vector<f32>& x, uint32_t stretch_length) {
	std::vector<f32> string(fp::delay::storage_size<Layout::CONTIGUOUS, f32>(kStringLength), 0.f);
	std::vector<f32> stretch(fp::delay::storage_size<Layout::CONTIGUOUS, f32>(stretch_length), 0.f);
	Mono<String> mono{s};
	mono.set_memory({.string = {.data = string.data(), .length = kStringLength},
	                 .stretch = {.data = stretch.data(), .length = stretch_length}});
	const std::vector<f32> silence(x.size(), 0.f);
	Out o{std::vector<f32>(x.size()), std::vector<f32>(x.size())};
	for (std::size_t i = 0; i < x.size(); i += 128) {
		const std::size_t n = std::min<std::size_t>(128, x.size() - i);
		mono.render_block(fp::Signal{x}.subspan(i, n), fp::Signal{silence}.subspan(i, n),
		                  fp::Buffer{o.out}.subspan(i, n), fp::Buffer{o.aux}.subspan(i, n));
	}
	return o;
}

[[nodiscard]] std::vector<f32> impulse(std::size_t n) {
	std::vector<f32> x(n, 0.f);
	std::fill_n(x.begin(), 4, 1.f);
	return x;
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

/// The frequency, in cycles per sample, of the strongest spectral peak of @p y within ±@p width of @p around: a scan in
/// 2-cent steps, then in 0.05-cent steps around the best, then a parabola through the best three.
[[nodiscard]] double peak_frequency(const std::vector<f32>& y, double around, double width, std::size_t start,
                                    std::size_t window) {
	const auto scan = [&](double lo, double hi, double step_cents) {
		double best = lo;
		double best_m = -1.0;
		for (double f = lo; f <= hi; f *= std::pow(2.0, step_cents / 1200.0)) {
			const double m = magnitude_at(y, f, start, window);
			if (m > best_m) {
				best_m = m;
				best = f;
			}
		}
		return best;
	};
	const double coarse = scan(around * (1.0 - width), around * (1.0 + width), 2.0);
	const double step = std::pow(2.0, 0.05 / 1200.0);
	const double fine = scan(coarse / std::pow(2.0, 2.0 / 1200.0), coarse * std::pow(2.0, 2.0 / 1200.0), 0.05);
	const double a = magnitude_at(y, fine / step, start, window);
	const double b = magnitude_at(y, fine, start, window);
	const double c = magnitude_at(y, fine * step, start, window);
	const double offset = 0.5 * (a - c) / (a - (2.0 * b) + c);
	return fine * std::pow(step, offset);
}

[[nodiscard]] double cents(double ratio) {
	return 1200.0 * std::log2(ratio);
}

/// Poly<fp::String<L>, N> against N Monos over their own lines, lanes at different pitches (lane 1 in the reduced-rate
/// range), three blocks of @p block, in mode @p mode.
template <Layout L, std::size_t N>
void expect_poly_lanes_equal_mono(auto& self, std::size_t block, bool dispersion) {
	fp::FlushToZero ftz;
	using K = fp::String<L>;
	const auto mode = dispersion ? K::Mode::DISPERSION : K::Mode::PLAIN;
	constexpr std::array<f32, 4> kHz{220.f, 15.f, 1234.5f, 61.7f};
	Poly<K, N> poly;
	Lines<L, Pack<f32, N>> shared;
	poly.set_memory(shared.memory());
	std::array<Lines<L, f32>, N> own{};
	std::array<Mono<K>, N> mono{};
	std::array<std::vector<f32>, N> x{}, nz{}, out{}, aux{}, ref_out{}, ref_aux{};
	for (std::size_t l = 0; l < N; ++l) {
		const auto t = tuned(kHz[l], 0.99f);
		typename K::Settings s{.frequency = t.frequency,
		                       .damping = t.damping,
		                       .brightness = t.brightness,
		                       .loop_cutoff = t.loop_cutoff,
		                       .delay_compensation = t.delay_compensation,
		                       .dispersion = 0.f,
		                       .position = t.position,
		                       .noise_filter = t.noise_filter,
		                       .line_length = t.line_length,
		                       .mode = mode};
		s.dispersion = mode == K::Mode::DISPERSION ? (l % 2 == 0 ? 0.8f : -0.4f) : 0.f;
		s.brightness = 0.3f + (0.1f * static_cast<f32>(l));
		poly.configure(l, s);
		mono[l].configure(s);
		mono[l].set_memory(own[l].memory());
		x[l] = noise(block * 3, 50 + static_cast<uint32_t>(l));
		nz[l] = noise(block * 3, 60 + static_cast<uint32_t>(l));
		out[l].resize(x[l].size());
		aux[l].resize(x[l].size());
		ref_out[l].resize(x[l].size());
		ref_aux[l].resize(x[l].size());
	}
	for (std::size_t b = 0; b < 3; ++b) {
		std::array<fp::Signal, N> xs{}, ns{};
		std::array<fp::Buffer, N> os{}, as{};
		for (std::size_t l = 0; l < N; ++l) {
			xs[l] = fp::Signal{x[l]}.subspan(b * block, block);
			ns[l] = fp::Signal{nz[l]}.subspan(b * block, block);
			os[l] = fp::Buffer{out[l]}.subspan(b * block, block);
			as[l] = fp::Buffer{aux[l]}.subspan(b * block, block);
			mono[l].render_block(xs[l], ns[l], fp::Buffer{ref_out[l]}.subspan(b * block, block),
			                     fp::Buffer{ref_aux[l]}.subspan(b * block, block));
		}
		poly.render_block(xs, ns, os, as);
	}
	for (std::size_t l = 0; l < N; ++l) {
		for (std::size_t i = 0; i < out[l].size(); ++i) {
			expect(bits(out[l][i])).to_equal(bits(ref_out[l][i]));
			expect(bits(aux[l][i])).to_equal(bits(ref_aux[l][i]));
		}
	}
}

} // namespace

// clang-format off
describe float_string_spec_body("fp::String", ${
	it("holds its pitch within 5 cents from 15 Hz (the reduced-rate range) to 3520 Hz", _ {
		fp::FlushToZero ftz;
		for (const f32 hz : {15.f, 55.f, 220.f, 880.f, 3520.f}) {
			const double f0 = static_cast<double>(hz / kRate);
			const std::size_t window = hz < 50.f ? 65536 : 16384;
			const Out o = run(tuned(hz), impulse(4096 + window), std::vector<f32>(4096 + window, 0.f));
			const double got = peak_frequency(o.out, f0, 0.03, 4096, window);
			expect(std::fabs(cents(got / f0))).to_be_less_than(5.0);
		}
	});
	it("decays as its per-period loss implies, within 10%", _ {
		fp::FlushToZero ftz;
		constexpr f32 kHz = 220.f;
		constexpr f32 kDamping = 0.995f;
		const auto s = tuned(kHz, kDamping);
		const auto period = static_cast<std::size_t>(std::lround(kRate / kHz));
		const std::size_t n = period * 400;
		const Out o = run(s, impulse(n), std::vector<f32>(n, 0.f));
		// The loop's low-pass loses a little at the fundamental too.
		const double g = std::tan(std::numbers::pi * static_cast<double>(s.loop_cutoff));
		const double f0 = static_cast<double>(kHz / kRate);
		const std::complex<double> z = std::polar(1.0, 2.0 * std::numbers::pi * f0);
		const std::complex<double> sv = (1.0 / g) * (1.0 - (1.0 / z)) / (1.0 + (1.0 / z));
		const double loss = static_cast<double>(kDamping) * std::abs(1.0 / ((sv * sv) + (2.0 * sv) + 1.0));
		// The fundamental alone (the pluck excites every partial, and they decay at their own rates).
		const std::size_t window = period * 10;
		const double early = magnitude_at(o.out, f0, period * 50, window);
		const double late = magnitude_at(o.out, f0, period * 300, window);
		const double per_period = std::pow(late / early, 1.0 / 250.0);
		expect(std::fabs(std::log(per_period) / std::log(loss) - 1.0)).to_be_less_than(0.1);
	});
	it("is silent on silence, in either mode", _ {
		fp::FlushToZero ftz;
		for (const auto mode : {String::Mode::PLAIN, String::Mode::DISPERSION}) {
			auto s = tuned(110.f);
			s.mode = mode;
			s.dispersion = 0.9f;
			const Out o = run(s, std::vector<f32>(4096, 0.f), noise(4096, 3));
			for (std::size_t i = 0; i < o.out.size(); ++i) {
				expect(o.out[i]).to_equal(0.f);
				expect(o.aux[i]).to_equal(0.f);
			}
		}
	});
	it("never reads line memory it has not written", _ {
		fp::FlushToZero ftz;
		for (const auto mode : {String::Mode::PLAIN, String::Mode::DISPERSION}) {
			auto s = tuned(110.f);
			s.mode = mode;
			s.dispersion = 0.5f;
			const Out o = run(s, impulse(4096), noise(4096, 4), 128, 1e9f);
			for (std::size_t i = 0; i < o.out.size(); ++i) {
				expect(std::fabs(o.out[i])).to_be_less_than(10.f);
				expect(std::fabs(o.aux[i])).to_be_less_than(10.f);
			}
		}
	});
	it("renders silence until its lines are handed over", _ {
		fp::FlushToZero ftz;
		Mono<String> mono{tuned(220.f)};
		const auto x = impulse(128);
		const auto nz = noise(128, 12);
		std::vector<f32> o(128, 99.f), a(128, 99.f);
		mono.render_block(fp::Signal{x}, fp::Signal{nz}, fp::Buffer{o}, fp::Buffer{a});
		for (std::size_t i = 0; i < 128; ++i) {
			expect(o[i]).to_equal(0.f);
			expect(a[i]).to_equal(0.f);
		}
		expect(String::Memory{}.valid()).to_be_false();
	});
	it("sounds the same in DISPERSION at zero dispersion as in PLAIN, so Poly lanes can share DISPERSION", _ {
		fp::FlushToZero ftz;
		auto plain = tuned(196.f, 0.99f);
		auto dispersed = plain;
		dispersed.mode = String::Mode::DISPERSION;
		const auto x = noise(2048, 13);
		const auto nz = noise(2048, 14);
		const Out a = run(plain, x, nz);
		const Out b = run(dispersed, x, nz);
		for (std::size_t i = 0; i < x.size(); ++i) {
			expect(a.out[i]).to_equal(b.out[i]);
			expect(a.aux[i]).to_equal(b.aux[i]);
		}
	});
	it("starts a reused Poly lane silent", _ {
		fp::FlushToZero ftz;
		Poly<String, 4> poly;
		Lines<Layout::CONTIGUOUS, Pack<f32, 4>> lines;
		poly.set_memory(lines.memory());
		std::array<std::vector<f32>, 4> o{}, a{};
		std::array<fp::Signal, 4> xs{}, ns{};
		std::array<fp::Buffer, 4> os{}, as{};
		const auto x = impulse(128);
		const auto nz = noise(128, 5);
		const std::vector<f32> silence(128, 0.f);
		for (std::size_t l = 0; l < 4; ++l) {
			poly.configure(l, tuned(100.f + (50.f * static_cast<f32>(l))));
			o[l].resize(128);
			a[l].resize(128);
			xs[l] = fp::Signal{x};
			ns[l] = fp::Signal{nz};
			os[l] = fp::Buffer{o[l]};
			as[l] = fp::Buffer{a[l]};
		}
		for (int b = 0; b < 8; ++b) {
			poly.render_block(xs, ns, os, as);
			xs[1] = fp::Signal{silence};
		}
		poly.park(1);
		poly.configure(1, tuned(300.f));
		for (int b = 0; b < 4; ++b) {
			poly.render_block(xs, ns, os, as);
			for (std::size_t i = 0; i < 128; ++i) {
				expect(o[1][i]).to_equal(0.f);
				expect(a[1][i]).to_equal(0.f);
			}
		}
	});
	it("moves its partials off the harmonic series with dispersion, and stays bounded with a curved bridge", _ {
		fp::FlushToZero ftz;
		constexpr f32 kHz = 110.f;
		const double f0 = static_cast<double>(kHz / kRate);
		const std::size_t n = 2048 + 32768;
		// The fifth partial against five times the first: on the series without dispersion, off it by more than
		// 10 cents with (MI's allpass stiffness pulls the upper partials flat of the series at this setting).
		const auto fifth_off_series = [&](f32 dispersion) {
			auto s = tuned(kHz, 0.9999f);
			s.mode = dispersion == 0.f ? String::Mode::PLAIN : String::Mode::DISPERSION;
			s.dispersion = dispersion;
			const Out o = run(s, impulse(n), std::vector<f32>(n, 0.f));
			const double first = peak_frequency(o.out, f0, 0.08, 2048, 32768);
			const double fifth = peak_frequency(o.out, 5.0 * first, 0.1, 2048, 32768);
			return cents(fifth / (5.0 * first));
		};
		expect(std::fabs(fifth_off_series(0.f))).to_be_less_than(5.0);
		expect(std::fabs(fifth_off_series(0.5f))).to_be_greater_than(10.0);
		auto s = tuned(kHz, 0.9999f);
		s.mode = String::Mode::DISPERSION;
		s.dispersion = -0.5f;
		const Out curved = run(s, impulse(16384), noise(16384, 6));
		for (const f32 y : curved.out) {
			expect(std::isfinite(y)).to_be_true();
			expect(std::fabs(y)).to_be_less_than(10.f);
		}
	});
	it("takes a stiffness line too short for the allpass out of the allpass, not out of the period", _ {
		fp::FlushToZero ftz;
		auto s = tuned(55.f, 0.9999f);
		s.mode = String::Mode::DISPERSION;
		s.dispersion = 0.6f; // the allpass would be about 319 steps: more than a 256-sample line holds
		constexpr uint32_t kShort = 256;
		const Out o = run_with_stretch(s, impulse(2048), kShort);
		// The pluck's first return through the allpass's direct path comes after the main delay: the read delay less
		// the allpass clamped to its line.
		const double read_delay = (static_cast<double>(kRate) / 55.0) * static_cast<double>(s.delay_compensation) - 1.0;
		std::size_t first = 0;
		for (std::size_t k = 50; k < o.out.size(); ++k) {
			if (std::fabs(o.out[k]) > 1e-4f) {
				first = k;
				break;
			}
		}
		to_be_at_least(expect(static_cast<double>(first)), read_delay - static_cast<double>(kShort - 1));
	});
	it("steps each Poly lane exactly as Mono, a reduced-rate lane among them", _ {
		for (const std::size_t block : {128UZ, 7UZ, 0UZ}) {
			for (const bool dispersion : {false, true}) {
				expect_poly_lanes_equal_mono<Layout::CONTIGUOUS, 4>(self, block, dispersion);
				expect_poly_lanes_equal_mono<Layout::CONTIGUOUS, 2>(self, block, dispersion);
				expect_poly_lanes_equal_mono<Layout::INTERLEAVED, 4>(self, block, dispersion);
				expect_poly_lanes_equal_mono<Layout::INTERLEAVED, 2>(self, block, dispersion);
			}
		}
	});
	it("holds the delay compensation to [0.75, 1], so a short period keeps two taps of history", _ {
		auto s = tuned(220.f);
		s.delay_compensation = 0.5f;
		expect(String::coefficients(s).compensation).to_equal(0.75f);
		s.delay_compensation = std::numeric_limits<f32>::quiet_NaN();
		expect(String::coefficients(s).compensation).to_equal(0.75f);
	});
	it("takes a NaN dispersion as none, not as a full curved bridge", _ {
		auto s = tuned(220.f);
		s.dispersion = 0.f;
		const auto none = String::coefficients(s);
		s.dispersion = std::numeric_limits<f32>::quiet_NaN();
		const auto nan = String::coefficients(s);
		expect(nan.ac_blocking).to_equal(none.ac_blocking);
		expect(nan.bridge_curving).to_equal(none.bridge_curving);
		expect(nan.stretch_point).to_equal(none.stretch_point);
		expect(nan.ap_gain).to_equal(none.ap_gain);
	});
	it("refuses lines too long for indices held in floats", _ {
		std::vector<f32> line(16);
		String::Memory m{.string = {.data = line.data(), .length = 1U << 22}, .stretch = {.data = line.data(), .length = 8}};
		expect(m.valid()).to_be_true();
		m.string.length = 1U << 23;
		expect(m.valid()).to_be_false();
		m.string.length = 1U << 22;
		m.stretch.length = 1U << 23;
		expect(m.valid()).to_be_false();
	});
	it("clamps NaN settings to finite output", _ {
		fp::FlushToZero ftz;
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		for (const auto mode : {String::Mode::PLAIN, String::Mode::DISPERSION}) {
			const String::Settings s{.frequency = nan, .damping = nan, .brightness = nan, .loop_cutoff = nan,
			                         .delay_compensation = nan, .dispersion = nan, .position = nan,
			                         .noise_filter = nan, .dc_pole = nan, .line_length = nan, .mode = mode};
			const Out o = run(s, noise(4096, 7), noise(4096, 8));
			for (std::size_t i = 0; i < o.out.size(); ++i) {
				expect(std::isfinite(o.out[i])).to_be_true();
				expect(std::isfinite(o.aux[i])).to_be_true();
			}
		}
	});
	it("matches its records, Mono and Poly, in both modes", _ {
		fp::FlushToZero ftz;
		for (const auto mode : {String::Mode::PLAIN, String::Mode::DISPERSION}) {
			auto s = tuned(196.f, 0.99f);
			s.mode = mode;
			s.dispersion = mode == String::Mode::DISPERSION ? 0.6f : 0.f;
			s.brightness = 0.5f;
			const auto x = noise(512, 9);
			const auto nz = noise(512, 10);
			const Out o = run(s, x, nz);
			const bool plain = mode == String::Mode::PLAIN;
			expect(digest(o.out)).to_equal(plain ? records::kStringPlainOut : records::kStringDispersionOut);
			expect(digest(o.aux)).to_equal(plain ? records::kStringPlainAux : records::kStringDispersionAux);
			Poly<String, 4> poly;
			Lines<Layout::CONTIGUOUS, Pack<f32, 4>> lines;
			poly.set_memory(lines.memory());
			std::array<std::vector<f32>, 4> po{}, pa{};
			for (std::size_t l = 0; l < 4; ++l) {
				poly.configure(l, s);
				po[l].resize(x.size());
				pa[l].resize(x.size());
			}
			for (std::size_t b = 0; b < 4; ++b) {
				std::array<fp::Signal, 4> xs{}, ns{};
				std::array<fp::Buffer, 4> os{}, as{};
				for (std::size_t l = 0; l < 4; ++l) {
					xs[l] = fp::Signal{x}.subspan(b * 128, 128);
					ns[l] = fp::Signal{nz}.subspan(b * 128, 128);
					os[l] = fp::Buffer{po[l]}.subspan(b * 128, 128);
					as[l] = fp::Buffer{pa[l]}.subspan(b * 128, 128);
				}
				poly.render_block(xs, ns, os, as);
			}
			for (std::size_t l = 0; l < 4; ++l) {
				expect(digest(po[l])).to_equal(digest(o.out));
				expect(digest(pa[l])).to_equal(digest(o.aux));
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(float_string_spec, float_string_spec_body)
