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

// The FIR-loop string spike: four samples a step are the scalar loop bit for bit; a pluck sounds its fundamental
// within a cent; the loop stays bounded at full feedback.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/sample.h"
#include "dsp/float/physical/fir_string.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <random>
#include <span>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {

constexpr f32 kRate = 44100.f;

/// A 200-sample noise burst, then silence, @p n samples.
[[nodiscard]] std::vector<f32> pluck(std::size_t n) {
	std::mt19937 rng{0x5717};
	std::uniform_real_distribution<f32> d{-0.5f, 0.5f};
	std::vector<f32> x(n, 0.f);
	for (std::size_t i = 0; i < 200; ++i) {
		x[i] = d(rng);
	}
	return x;
}

/// One voice's line and state, owned here as a pool slot and lane would own them; the view is made afresh for each
/// block, as the pool's stage makes it.
template <bool Neon>
struct Voice {
	using String = fp::FirString<Neon>;
	alignas(16) std::array<f32, String::kLineFloats> line{};
	fp::FirStringState state{};
	typename String::Settings settings{};
	std::optional<f32> pickup; ///< The pickup's position each view takes, when set.

	explicit Voice(const typename String::Settings& s, std::optional<f32> at = std::nullopt)
	    : state{String::start(s.frequency)}, settings{s}, pickup{at} {}
	/// A view with the voice's tone and pickup, at its state's period.
	[[nodiscard]] String view() {
		String string{std::span{line}, state};
		string.set_tone(settings.feedback, settings.brightness);
		if (pickup) {
			string.set_pickup(*pickup);
		}
		return string;
	}
};

/// Plays @p in from @p s with the pickup at @p at (none: never set), in 128-sample blocks.
template <bool Neon, class S>
[[nodiscard]] std::vector<f32> picked(const S& s, std::optional<f32> at, const std::vector<f32>& in) {
	Voice<Neon> voice{{.frequency = s.frequency, .feedback = s.feedback, .brightness = s.brightness}, at};
	std::vector<f32> out(in.size());
	for (std::size_t i = 0; i < in.size(); i += 128) {
		voice.view().render(in.data() + i, out.data() + i, std::min<std::size_t>(128, in.size() - i));
	}
	return out;
}

/// The magnitude of @p y's component at @p f cycles a sample over [from, from + n), Hann-windowed.
[[nodiscard]] double bin(const std::vector<f32>& y, std::size_t from, std::size_t n, double f) {
	double re = 0.0;
	double im = 0.0;
	for (std::size_t k = 0; k < n; ++k) {
		const double w =
		    0.5 - (0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n)));
		const double a = 2.0 * std::numbers::pi * f * static_cast<double>(k);
		re += w * y[from + k] * std::cos(a);
		im -= w * y[from + k] * std::sin(a);
	}
	return std::hypot(re, im);
}

template <bool Neon>
[[nodiscard]] std::vector<f32> play(const typename fp::FirString<Neon>::Settings& s, const std::vector<f32>& in,
                                    std::size_t block = 128) {
	Voice<Neon> voice{s};
	std::vector<f32> out(in.size());
	for (std::size_t at = 0; at < in.size(); at += block) {
		const std::size_t n = std::min(block, in.size() - at);
		voice.view().render(in.data() + at, out.data() + at, n);
	}
	return out;
}

/// Plays @p in from @p s, gliding to @p to across the first 8,192 samples (64 blocks) and holding it after.
template <bool Neon>
[[nodiscard]] std::vector<f32> glide(const typename fp::FirString<Neon>::Settings& s, f32 to,
                                     const std::vector<f32>& in) {
	Voice<Neon> voice{s};
	std::vector<f32> out(in.size());
	for (std::size_t at = 0; at < in.size(); at += 128) {
		const f32 progress = std::min(static_cast<f32>(at + 128) / 8192.f, 1.f);
		auto string = voice.view();
		string.glide_to(s.frequency + ((to - s.frequency) * progress));
		string.render(in.data() + at, out.data() + at, 128);
	}
	return out;
}

/// The period, in samples, of @p y over [from, from + span): the autocorrelation's peak near @p guess, refined by a
/// parabola through it and its neighbours.
[[nodiscard]] double period(const std::vector<f32>& y, std::size_t from, std::size_t span, double guess) {
	// The loop passes DC at its full gain while its damping takes the top off, so a pluck's offset can outlast a
	// high note: the window's mean comes off first.
	double mean = 0.0;
	for (std::size_t i = from; i < from + span + static_cast<std::size_t>(guess * 1.2) + 2; ++i) {
		mean += y[i];
	}
	mean /= static_cast<double>(span + static_cast<std::size_t>(guess * 1.2) + 2);
	const auto corr = [&](std::size_t lag) {
		double s = 0.0;
		for (std::size_t i = from; i < from + span; ++i) {
			s += (static_cast<double>(y[i]) - mean) * (static_cast<double>(y[i + lag]) - mean);
		}
		return s;
	};
	const auto lo = static_cast<std::size_t>(guess * 0.9);
	const auto hi = static_cast<std::size_t>(guess * 1.1) + 2;
	std::size_t best = lo;
	double peak = corr(lo);
	for (std::size_t lag = lo + 1; lag <= hi; ++lag) {
		const double c = corr(lag);
		if (c > peak) {
			peak = c;
			best = lag;
		}
	}
	const double a = corr(best - 1);
	const double c = corr(best + 1);
	return static_cast<double>(best) + (0.5 * (a - c) / (a - (2.0 * peak) + c));
}

} // namespace

// clang-format off
describe fir_string_spec_body("FirString", ${
	fp::FlushToZero ftz;

	it("steps four samples at a time as the scalar loop does, to the blocker's rounding, gliding or not", _ {
		for (const f32 hz : {55.f, 110.f, 440.f, 3000.f}) {
			for (const f32 to : {hz, hz * 1.5f}) {
				const std::vector<f32> in = pluck(8192);
				const std::vector<f32> neon = glide<true>({.frequency = hz / kRate, .feedback = 0.998f, .brightness = 0.2f}, to / kRate, in);
				const std::vector<f32> scalar = glide<false>({.frequency = hz / kRate, .feedback = 0.998f, .brightness = 0.2f}, to / kRate, in);
				double worst = 0.0;
				for (std::size_t i = 0; i < in.size(); ++i) {
					worst = std::max(worst, std::fabs(static_cast<double>(neon[i]) - scalar[i]));
				}
				to_be_at_most(expect(worst), 1e-5);
			}
		}
	});

	it("blocks the DC a constant drive builds in the loop", _ {
		const std::vector<f32> in(65536, 0.01f);
		// Feedback 0.9: the step's ringing dies out, leaving the loop's DC (0.1) for the blocker.
		const std::vector<f32> y = play<true>({.frequency = 110.f / kRate, .feedback = 0.9f, .brightness = 0.1f}, in);
		double mean = 0.0;
		for (std::size_t i = 49152; i < y.size(); ++i) {
			mean += y[i];
		}
		to_be_at_most(expect(std::fabs(mean / 16384.0)), 1e-3);
	});

	it("glides to its new pitch", _ {
		const std::vector<f32> y = glide<true>({.frequency = 220.f / kRate, .feedback = 0.9995f, .brightness = 0.05f}, 440.f / kRate, pluck(16384));
		const double expected = kRate / 440.0;
		const double cents = 1200.0 * std::log2(expected / period(y, 10240, 2048, expected));
		to_be_at_most(expect(std::fabs(cents)), 1.0);
	});

	it("sounds its fundamental within a cent", _ {
		for (const f32 hz : {55.f, 220.f, 880.f, 3000.f}) {
			// Light damping and an early window: at 3 kHz the loop makes ~70 passes in the first 1,024 samples.
			const std::vector<f32> y = play<true>({.frequency = hz / kRate, .feedback = 0.999f, .brightness = 0.05f}, pluck(16384));
			const double expected = kRate / hz;
			const double measured = period(y, 1024, 2048, expected);
			const double cents = 1200.0 * std::log2(expected / measured);
			to_be_at_most(expect(std::fabs(cents)), 1.0);
		}
	});

	it("reads samples it has not written as silence", _ {
		for (const bool neon : {true, false}) {
			const fp::FirString<true>::Settings s{.frequency = 220.f / kRate, .feedback = 0.999f, .brightness = 0.1f};
			std::vector<f32> y;
			if (neon) {
				Voice<true> voice{s};
				voice.line.fill(1e6f);
				y.resize(4096);
				const std::vector<f32> in(4096, 0.f);
				for (std::size_t at = 0; at < y.size(); at += 128) {
					voice.view().render(in.data() + at, y.data() + at, 128);
				}
			}
			else {
				Voice<false> voice{{.frequency = s.frequency, .feedback = s.feedback, .brightness = s.brightness}};
				voice.line.fill(1e6f);
				y.resize(4096);
				const std::vector<f32> in(4096, 0.f);
				for (std::size_t at = 0; at < y.size(); at += 128) {
					voice.view().render(in.data() + at, y.data() + at, 128);
				}
			}
			for (const f32 v : y) {
				expect(v).to_equal(0.f);
			}
		}
	});

	it("survives a view rebuilt every block", _ {
		const fp::FirString<true>::Settings s{.frequency = 330.f / kRate, .feedback = 0.998f, .brightness = 0.15f};
		const std::vector<f32> in = pluck(1024);
		const std::vector<f32> per_block = play<true>(s, in, 128);
		const std::vector<f32> whole = play<true>(s, in, 1024);
		for (std::size_t i = 0; i < in.size(); ++i) {
			expect(std::bit_cast<uint32_t>(per_block[i])).to_equal(std::bit_cast<uint32_t>(whole[i]));
		}
	});

	it("clamps pitch out of range", _ {
		for (const f32 to : {5.f / kRate, 0.4f}) {
			const std::vector<f32> y = glide<true>({.frequency = 220.f / kRate, .feedback = 0.999f, .brightness = 0.1f}, to, pluck(2048));
			for (const f32 v : y) {
				expect(std::isfinite(v)).to_equal(true);
			}
		}
	});

	it("glides down to the shortest period without its newest tap reaching the group it writes", _ {
		// From 6.9 samples to the clamp at 6 in uneven steps: the accumulated period can round under 6, which without
		// a clamp in set_pitch gives a tap only 3 samples old, read by lane 3 before its group writes it.
		for (const f32 from : {6.9f, 7.3f, 6.37f}) {
			const fp::FirString<true>::Settings s{.frequency = 1.f / from, .feedback = 0.999f, .brightness = 0.1f};
			const std::vector<f32> in = pluck(127 * 24);
			const auto glided = [&]<bool Neon>() {
				Voice<Neon> voice{{.frequency = s.frequency, .feedback = s.feedback, .brightness = s.brightness}};
				std::vector<f32> out(in.size());
				for (std::size_t at = 0; at < in.size(); at += 127) {
					auto string = voice.view();
					string.glide_to(0.4f); // past the top of the range: the period clamps at 6
					string.render(in.data() + at, out.data() + at, 127);
				}
				return out;
			};
			const std::vector<f32> neon = glided.template operator()<true>();
			const std::vector<f32> scalar = glided.template operator()<false>();
			double worst = 0.0;
			for (std::size_t i = 0; i < in.size(); ++i) {
				worst = std::max(worst, std::fabs(static_cast<double>(neon[i]) - scalar[i]));
			}
			to_be_at_most(expect(worst), 1e-5);
		}
	});

	it("leaves the output bit-equal at position 0", _ {
		const fp::FirString<true>::Settings s{.frequency = 0.01f, .feedback = 0.998f, .brightness = 0.1f};
		const std::vector<f32> in = pluck(4096);
		const std::vector<f32> off = picked<true>(s, std::nullopt, in);
		const std::vector<f32> zero = picked<true>(s, 0.f, in);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < in.size(); ++i) {
			differ += std::bit_cast<uint32_t>(off[i]) != std::bit_cast<uint32_t>(zero[i]) ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("removes the even harmonics at position 0.5", _ {
		const fp::FirString<true>::Settings s{.frequency = 0.01f, .feedback = 0.999f, .brightness = 0.05f};
		const std::vector<f32> in = pluck(8192);
		const auto ratio_db = [&](std::optional<f32> at) {
			const std::vector<f32> y = picked<true>(s, at, in);
			return 20.0 * std::log10(bin(y, 2048, 4096, 0.02) / bin(y, 2048, 4096, 0.01));
		};
		to_be_at_most(expect(ratio_db(0.5f)), -30.0);
		to_be_at_least(expect(ratio_db(std::nullopt)), -20.0);
	});

	it("keeps the fundamental's level across positions", _ {
		const fp::FirString<true>::Settings s{.frequency = 0.01f, .feedback = 0.999f, .brightness = 0.05f};
		const std::vector<f32> in = pluck(8192);
		std::vector<double> levels;
		for (const f32 at : {0.1f, 0.2f, 0.3f, 0.5f}) {
			levels.push_back(20.0 * std::log10(bin(picked<true>(s, at, in), 2048, 4096, 0.01)));
		}
		const auto [lo, hi] = std::minmax_element(levels.begin(), levels.end());
		to_be_at_most(expect(*hi - *lo), 3.0);
	});

	it("agrees NEON and scalar with the pickup on", _ {
		const std::vector<f32> in = pluck(127 * 40);
		for (const f32 at : {0.3f, 0.97f}) {
			for (const bool gliding : {false, true}) {
				const fp::FirString<true>::Settings s{.frequency = 0.0123f, .feedback = 0.998f, .brightness = 0.1f};
				const auto run = [&]<bool Neon>() {
					Voice<Neon> voice{{.frequency = s.frequency, .feedback = s.feedback, .brightness = s.brightness}, at};
					std::vector<f32> out(in.size());
					for (std::size_t i = 0; i < in.size(); i += 127) {
						auto string = voice.view();
						if (gliding) {
							string.glide_to(0.0123f + (static_cast<f32>(i) * 1e-6f));
						}
						string.render(in.data() + i, out.data() + i, 127);
					}
					return out;
				};
				const std::vector<f32> neon = run.template operator()<true>();
				const std::vector<f32> scalar = run.template operator()<false>();
				double worst = 0.0;
				for (std::size_t i = 0; i < in.size(); ++i) {
					worst = std::max(worst, std::fabs(static_cast<double>(neon[i]) - scalar[i]));
				}
				to_be_at_most(expect(worst), 1e-5);
			}
		}
	});

	it("reads a dirty line as silence with the pickup on", _ {
		const fp::FirString<true>::Settings s{.frequency = 0.005f, .feedback = 0.998f, .brightness = 0.1f};
		Voice<true> voice{s, 0.3f};
		voice.line.fill(1e3f);
		const std::vector<f32> in = pluck(256);
		std::vector<f32> out(in.size());
		for (std::size_t i = 0; i < in.size(); i += 128) {
			voice.view().render(in.data() + i, out.data() + i, 128);
		}
		double worst = 0.0;
		for (const f32 y : out) {
			worst = std::max(worst, std::fabs(static_cast<double>(y)));
		}
		to_be_at_most(expect(worst), 2.0);
	});

	it("clamps the tap at a sample on the top notes", _ {
		const fp::FirString<true>::Settings s{.frequency = 1.f / 6.f, .feedback = 0.999f, .brightness = 0.1f};
		const std::vector<f32> in = pluck(127 * 8);
		const std::vector<f32> neon = picked<true>(s, 0.05f, in);
		const std::vector<f32> scalar = picked<false>(s, 0.05f, in);
		double worst = 0.0;
		std::size_t finite = 0;
		for (std::size_t i = 0; i < in.size(); ++i) {
			worst = std::max(worst, std::fabs(static_cast<double>(neon[i]) - scalar[i]));
			finite += std::isfinite(neon[i]) ? 1 : 0;
		}
		expect(finite).to_equal(in.size());
		to_be_at_most(expect(worst), 1e-5);
	});

	it("holds the fundamental's level on a top note at a low position", _ {
		// P = 8: at position 0.05 the tap clamps to a sample, which is position 0.125 of this string
		const fp::FirString<true>::Settings s{.frequency = 0.125f, .feedback = 0.999f, .brightness = 0.05f};
		const std::vector<f32> in = pluck(8192);
		const double low = 20.0 * std::log10(bin(picked<true>(s, 0.05f, in), 2048, 4096, 0.125));
		const double mid = 20.0 * std::log10(bin(picked<true>(s, 0.3f, in), 2048, 4096, 0.125));
		to_be_at_most(expect(std::fabs(low - mid)), 3.0);
	});

	it("keeps the fundamental's level through the pickup's fade-in", _ {
		const fp::FirString<true>::Settings s{.frequency = 0.01f, .feedback = 0.999f, .brightness = 0.05f};
		const std::vector<f32> in = pluck(8192);
		const double off = 20.0 * std::log10(bin(picked<true>(s, std::nullopt, in), 2048, 4096, 0.01));
		for (const f32 at : {0.01f, 0.025f, 0.04f}) {
			const double on = 20.0 * std::log10(bin(picked<true>(s, at, in), 2048, 4096, 0.01));
			to_be_at_most(expect(std::fabs(on - off)), 2.0);
		}
	});

	it("crossfades a position change across the block", _ {
		const fp::FirString<true>::Settings s{.frequency = 0.001f, .feedback = 0.999f, .brightness = 0.05f};
		const std::vector<f32> in = pluck(256);
		const auto two = [&](f32 first, f32 second) {
			Voice<true> voice{s, first};
			std::vector<f32> out(256);
			voice.view().render(in.data(), out.data(), 128);
			voice.pickup = second;
			voice.view().render(in.data() + 128, out.data() + 128, 128);
			return out;
		};
		const std::vector<f32> a = two(0.1f, 0.1f);
		const std::vector<f32> b = two(0.4f, 0.4f);
		const std::vector<f32> c = two(0.1f, 0.4f);
		// The block starts at the old position's output, and reaches the new one's by its last sample
		to_be_at_most(expect(std::fabs(static_cast<double>(c[128]) - a[128])),
		              (std::fabs(static_cast<double>(a[128]) - b[128]) / 32.0) + 1e-7);
		to_be_at_most(expect(std::fabs(static_cast<double>(c[255]) - b[255])), 1e-6);
		const fp::FirString<false>::Settings t{.frequency = s.frequency, .feedback = s.feedback, .brightness = s.brightness};
		Voice<false> scalar{t, 0.1f};
		std::vector<f32> d(256);
		scalar.view().render(in.data(), d.data(), 128);
		scalar.pickup = 0.4f;
		scalar.view().render(in.data() + 128, d.data() + 128, 128);
		double worst = 0.0;
		for (std::size_t i = 0; i < 256; ++i) {
			worst = std::max(worst, std::fabs(static_cast<double>(c[i]) - d[i]));
		}
		to_be_at_most(expect(worst), 1e-5);
	});

	it("renders a length that is not a multiple of 4", _ {
		const fp::FirString<true>::Settings s{.frequency = 220.f / kRate, .feedback = 0.998f, .brightness = 0.2f};
		const std::vector<f32> in = pluck(127 * 16);
		const std::vector<f32> neon = play<true>(s, in, 127);
		const std::vector<f32> scalar = play<false>({.frequency = s.frequency, .feedback = s.feedback, .brightness = s.brightness}, in, 127);
		double worst = 0.0;
		for (std::size_t i = 0; i < in.size(); ++i) {
			worst = std::max(worst, std::fabs(static_cast<double>(neon[i]) - scalar[i]));
		}
		to_be_at_most(expect(worst), 1e-5);
	});

	it("stays bounded at full feedback under a constant drive", _ {
		std::mt19937 rng{0xB0B};
		std::uniform_real_distribution<f32> d{-0.1f, 0.1f};
		std::vector<f32> in(65536);
		for (f32& x : in) {
			x = d(rng);
		}
		const std::vector<f32> y = play<true>({.frequency = 110.f / kRate, .feedback = 0.9999f, .brightness = 0.0f}, in);
		for (const f32 v : y) {
			expect(std::isfinite(v)).to_equal(true);
			to_be_at_most(expect(std::fabs(v)), 1000.f);
		}
	});
});
// clang-format on

DELUGE_SPEC(fir_string_spec, fir_string_spec_body)
