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

/// @file
/// @brief The physical engine (src/dsp/fixed/osc/physical): strings tuned and decaying as asked, modes where their
/// structure puts them, exciters as long as they're meant to be, and resonators that have died away left alone.

#include "cppspec.hpp"
#include "dsp/fixed/osc/physical/modal.h"
#include "dsp/fixed/osc/physical/part.h"
#include "dsp/fixed/osc/physical/string.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace engine = deluge::dsp::fixed::physical;
using engine::BlockParams;
using engine::Exciter;
using engine::Resonator;

namespace {

constexpr double kSampleRate = 44100.;
constexpr double kTau = 6.283185307179586;

/// The phase increment of @p hz
uint32_t increment_of(double hz) {
	return static_cast<uint32_t>(std::lround(hz / kSampleRate * 4294967296.));
}

/// A source's setup with everything filled in
struct Voice {
	engine::SourceState state = engine::SourceState::starting(1);
	std::vector<float> line = std::vector<float>(engine::kStringStorage, 0.f);
	engine::SourceSetup setup{};

	Voice(Exciter exciter, Resonator resonator, double hz, float damping, float shape, float timbre = 0.f,
	      float colour = 0.f) {
		state.retrigger();
		setup = {
		    .exciter = exciter,
		    .resonator = resonator,
		    .increment = increment_of(hz),
		    .exciter_params = {.timbre = {timbre, timbre}, .colour = {colour, colour}, .shape = {0.f, 0.f}},
		    .resonator_params = {.timbre = {1.f, 1.f}, .colour = {damping, damping}, .shape = {shape, shape}},
		    .gain = {0x1p30f, 0x1p30f}, // half scale
		    .state = &state,
		    .line = line.data() + engine::kStringFront,
		};
	}

	/// @p samples more, in blocks of @p block (gain set to @p gain for them), as floats at full scale 1
	std::vector<double> render(int samples, int block = 128, float gain = 0x1p30f) {
		setup.gain = {gain, gain};
		engine::Scratch scratch{};
		std::vector<double> out;
		alignas(16) std::array<int32_t, engine::kMaxBlock> buffer{};
		for (int done = 0; done < samples; done += block) {
			const int n = std::min(block, samples - done);
			engine::render_part({&setup, nullptr},
			                    std::span{reinterpret_cast<deluge::dsp::q31*>(buffer.data()), static_cast<size_t>(n)},
			                    engine::Output::REPLACE, scratch);
			for (int i = 0; i < n; i++) {
				out.push_back(buffer[i] * 0x1p-31);
			}
		}
		return out;
	}
};

double rms(std::span<const double> x) {
	double sum = 0;
	for (double v : x) {
		sum += v * v;
	}
	return std::sqrt(sum / static_cast<double>(x.size()));
}

double peak(std::span<const double> x) {
	double p = 0;
	for (double v : x) {
		p = std::max(p, std::abs(v));
	}
	return p;
}

/// The period, in samples, of @p x's strongest repetition between @p shortest and @p longest samples: the lag of its
/// autocorrelation's highest peak, refined by a parabola through the peak and its neighbours
double period(std::span<const double> x, int shortest, int longest) {
	std::vector<double> r(longest + 2, 0.);
	for (int lag = shortest - 1; lag <= longest + 1; lag++) {
		double sum = 0;
		for (size_t i = 0; i + lag < x.size(); i++) {
			sum += x[i] * x[i + lag];
		}
		r[lag] = sum;
	}
	int best = shortest;
	for (int lag = shortest; lag <= longest; lag++) {
		if (r[lag] > r[best]) {
			best = lag;
		}
	}
	const double a = r[best - 1];
	const double b = r[best];
	const double c = r[best + 1];
	return best + (0.5 * (a - c) / (a - (2. * b) + c));
}

/// The level of @p x at @p hz (a Goertzel filter: the DFT at one frequency)
double level_at(std::span<const double> x, double hz) {
	const double w = kTau * hz / kSampleRate;
	double re = 0;
	double im = 0;
	for (size_t i = 0; i < x.size(); i++) {
		re += x[i] * std::cos(w * static_cast<double>(i));
		im += x[i] * std::sin(w * static_cast<double>(i));
	}
	return std::hypot(re, im) * 2. / static_cast<double>(x.size());
}

/// The time, in seconds, @p x takes to fall 60 dB, from its RMS in two windows @p from and @p to seconds in
double t60(std::span<const double> x, double from, double to) {
	constexpr int kWindow = 2048;
	const auto at = [&](double seconds) {
		const auto start = static_cast<size_t>(seconds * kSampleRate);
		return rms(x.subspan(start, kWindow));
	};
	const double db = 20. * std::log10(at(from) / at(to));
	return 60. * (to - from) / db;
}

} // namespace

describe physical(
    "Physical engine", $ {
	    it(
	        "tunes a plucked string to its note, fractional periods included", _ {
		        for (const double hz : {110., 220., 261.63, 440., 1046.5}) {
			        Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.1f, 1.f};
			        const std::vector<double> out = voice.render(16384);
			        const double expected = kSampleRate / hz;
			        const double found = period(std::span{out}.subspan(4096), static_cast<int>(expected * 0.8),
			                                    static_cast<int>(expected * 1.2));
			        expect(found / expected).to_be_between(0.997, 1.003);
		        }
	        });

	    it(
	        "decays a string in about the time its damping asks, high and dark too", _ {
		        // Damping 0.25, halfway up its menu: 20 s · 2^−4.5 ≈ 0.88 s. Bright, the loss filter takes nothing
		        // from the fundamental; dark and high, the loop gain makes up what it takes
		        for (const auto [hz, tone] : {std::pair{220., 1.f}, std::pair{220., 0.f}, std::pair{1760., 0.f}}) {
			        Voice voice{Exciter::STRIKE, Resonator::STRING, hz, 0.25f, tone, 0.f};
			        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 0.6));
			        expect(t60(out, 0.1, 0.5)).to_be_between(0.88 * 0.75, 0.88 * 1.25);
		        }
	        });

	    it(
	        "rings for a long time undamped", _ {
		        for (const Resonator resonator : {Resonator::STRING, Resonator::MODAL}) {
			        Voice voice{Exciter::STRIKE, resonator, 220., 0.f, 1.f, 0.f};
			        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 2.5));
			        expect(t60(out, 0.5, 2.4)).to_be_greater_than(10.);
		        }
	        });

	    it(
	        "lets a quiet note ring out as long as a loud one", _ {
		        // Rung 25 dB down from where it was struck (0.37 s at a 0.88 s T60): the modes struck 60 dB down, past
		        // where a level fixed at −72 dBFS would have cut them; the string 36 dB down, as far as its 16 bits go
		        for (const auto [resonator, gain] :
		             {std::pair{Resonator::MODAL, 0x1p20f}, std::pair{Resonator::STRING, 0x1p24f}}) {
			        Voice voice{Exciter::STRIKE, resonator, 220., 0.25f, 0.5f, 0.f};
			        voice.render(static_cast<int>(kSampleRate * 0.37), 128, gain);
			        expect(voice.state.resonator.quiet).to_be_false();
		        }
	        });

	    it(
	        "darkens a string with its tone", _ {
		        Voice bright{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 1.f, 1.f, 1.f};
		        Voice dark{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.f, 1.f, 1.f};
		        const std::vector<double> b = bright.render(16384);
		        const std::vector<double> d = dark.render(16384);
		        const auto tail = [](const std::vector<double>& x) { return std::span{x}.subspan(8192); };
		        const double bright_ratio = level_at(tail(b), 220. * 8) / level_at(tail(b), 220.);
		        const double dark_ratio = level_at(tail(d), 220. * 8) / level_at(tail(d), 220.);
		        expect(dark_ratio).to_be_less_than(bright_ratio * 0.5);
	        });

	    it(
	        "gets the same string from its four-wide and eight-wide loops", _ {
		        engine::ResonatorState narrow_state{};
		        engine::ResonatorState wide_state{};
		        std::vector<float> narrow_line(engine::kStringStorage, 0.f);
		        std::vector<float> wide_line(engine::kStringStorage, 0.f);
		        const engine::StringCoeffs coeffs = engine::string_coeffs(37.3f, 0.7f, 0.4f);
		        alignas(16) std::array<float, engine::kMaxBlock> input{};
		        alignas(16) std::array<int32_t, engine::kMaxBlock> narrow{};
		        alignas(16) std::array<int32_t, engine::kMaxBlock> wide{};
		        bool same = true;
		        for (int block = 0; block < 40; block++) {
			        const int n = (block % 3 == 0) ? 125 : 128; // the odd length leaves each a tail to overrun
			        for (int i = 0; i < n; i++) {
				        input[i] = block < 2 ? std::sin(i * 0.37f) * 0.4f : 0.f;
			        }
			        engine::render_string<true, false, false>(narrow.data(), n, input.data(), coeffs,
			                                                  narrow_line.data() + engine::kStringFront, narrow_state);
			        engine::render_string<true, false, true>(wide.data(), n, input.data(), coeffs,
			                                                 wide_line.data() + engine::kStringFront, wide_state);
			        same = same && std::equal(narrow.begin(), narrow.begin() + n, wide.begin());
		        }
		        expect(same).to_be_true();
	        });

	    it(
	        "puts a harmonic modal resonator's modes on the harmonics, and a bar's on a bar's ratios", _ {
		        Voice harmonic{Exciter::STRIKE, Resonator::MODAL, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> h = harmonic.render(16384);
		        // On the harmonics, and nothing between them
		        expect(level_at(h, 440.) / level_at(h, 330.)).to_be_greater_than(10.);
		        Voice bar{Exciter::STRIKE, Resonator::MODAL, 220., 0.1f, 0.5f, 1.f};
		        const std::vector<double> b = bar.render(16384);
		        expect(level_at(b, 220. * 2.756) / level_at(b, 440.)).to_be_greater_than(10.);
	        });

	    it(
	        "rings at about the level it's struck at", _ {
		        for (const Resonator resonator : {Resonator::STRING, Resonator::MODAL}) {
			        Voice voice{Exciter::STRIKE, resonator, 220., 0.8f, 0.5f, 0.5f};
			        const double loudest = peak(voice.render(8192));
			        expect(loudest).to_be_between(0.05, 1.);
		        }
	        });

	    it(
	        "keeps its modes stable and in range at the ends of every param", _ {
		        bool sane = true;
		        for (const double hz : {20., 440., 8000., 20000.}) {
			        for (const float damping : {0.f, 1.f, 2.f}) {
				        for (const float shape : {-1.f, 0.f, 1.f, 3.f}) {
					        Voice voice{Exciter::NOISE, Resonator::MODAL, hz, damping, shape};
					        for (double v : voice.render(4096)) {
						        sane = sane && std::isfinite(v) && std::abs(v) <= 1.;
					        }
				        }
			        }
		        }
		        expect(sane).to_be_true();
	        });

	    it(
	        "strikes and plucks for as long as they're meant to, then has nothing more", _ {
		        engine::ExciterState state = engine::SourceState::starting(3).exciter;
		        alignas(16) std::array<float, engine::kMaxBlock> out{};
		        const engine::ExciterCoeffs strike{.type = Exciter::STRIKE,
		                                           .length = 200,
		                                           .step = 1.f / 200.f,
		                                           .threshold = 0xFFFFFFFFu,
		                                           .pole = 0.f,
		                                           .level = 1.f};
		        expect(engine::render_exciter(strike, 1.f, 128, state, out.data())).to_be_true();
		        expect(engine::render_exciter(strike, 1.f, 128, state, out.data())).to_be_true();
		        expect(engine::render_exciter(strike, 1.f, 128, state, out.data())).to_be_false();
		        // Noise goes on
		        const engine::ExciterCoeffs noise{.type = Exciter::NOISE,
		                                          .length = 0,
		                                          .step = 0.f,
		                                          .threshold = 0xFFFFFFFFu,
		                                          .pole = 0.5f,
		                                          .level = 1.f};
		        for (int block = 0; block < 10; block++) {
			        expect(engine::render_exciter(noise, 1.f, 128, state, out.data())).to_be_true();
		        }
	        });

	    it(
	        "thins noise to dust at the bottom of its timbre", _ {
		        Voice dust{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f, -1.f, 1.f};
		        const std::vector<double> out = dust.render(static_cast<int>(kSampleRate));
		        const auto clicks = std::count_if(out.begin(), out.end(), [](double v) { return std::abs(v) > 0.01; });
		        // 1 in 4096 let through: about 11 a second, each smeared over a few samples by the lowpass
		        expect(static_cast<double>(clicks)).to_be_between(2., 200.);
	        });

	    it(
	        "leaves a resonator that's died away alone until it's struck again", _ {
		        for (const Resonator resonator : {Resonator::STRING, Resonator::MODAL}) {
			        Voice voice{Exciter::STRIKE, resonator, 440., 1.f, 0.5f, 0.5f};
			        voice.render(static_cast<int>(kSampleRate * 0.5)); // fully damped, 40 ms T60: long gone
			        expect(voice.state.resonator.quiet).to_be_true();
			        expect(peak(voice.render(1024))).to_equal(0.);
			        voice.state.retrigger();
			        expect(peak(voice.render(1024))).to_be_greater_than(0.01);
		        }
	        });

	    it(
	        "carries a string on ringing with its exciter's gain at 0", _ {
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.5f};
		        voice.render(4096);
		        const double ringing = rms(voice.render(4096, 128, 0.f));
		        expect(ringing).to_be_greater_than(0.01);
	        });
    });

CPPSPEC_SPEC(physical)
