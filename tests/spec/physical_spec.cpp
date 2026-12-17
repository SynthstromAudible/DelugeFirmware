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
#include <iterator>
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

	/// A copy, ringing on from where @p other is
	Voice(const Voice& other) : state{other.state}, line{other.line}, setup{other.setup} {
		setup.state = &state;
		setup.line = line.data() + engine::kStringFront;
	}
	Voice& operator=(const Voice&) = delete;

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
		        for (const Resonator resonator :
		             {Resonator::STRING, Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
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
		             {std::pair{Resonator::BAR, 0x1p20f}, std::pair{Resonator::STRING, 0x1p24f}}) {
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
	        "tunes a bar from a free bar's modes to a marimba's", _ {
		        Voice free_bar{Exciter::STRIKE, Resonator::BAR, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> f = free_bar.render(16384);
		        expect(level_at(f, 220. * 2.756) / level_at(f, 220. * 4.)).to_be_greater_than(10.);
		        Voice marimba{Exciter::STRIKE, Resonator::BAR, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> m = marimba.render(16384);
		        expect(level_at(m, 220. * 4.) / level_at(m, 220. * 2.756)).to_be_greater_than(10.);
	        });

	    it(
	        "tunes a bell from a church bell's modes to a glass's", _ {
		        Voice bell{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> b = bell.render(16384);
		        expect(level_at(b, 110.) / level_at(b, 220. * 2.32)).to_be_greater_than(10.);
		        Voice glass{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> g = glass.render(16384);
		        expect(level_at(g, 220. * 2.32) / level_at(g, 110.)).to_be_greater_than(10.);
	        });

	    it(
	        "tunes a drum from a membrane's modes to a timpani's", _ {
		        Voice membrane{Exciter::STRIKE, Resonator::DRUM, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> d = membrane.render(16384);
		        expect(level_at(d, 220. * 1.594) / level_at(d, 330.)).to_be_greater_than(10.);
		        Voice timpani{Exciter::STRIKE, Resonator::DRUM, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> t = timpani.render(16384);
		        expect(level_at(t, 330.) / level_at(t, 220. * 1.594)).to_be_greater_than(10.);
	        });

	    it(
	        "takes out a bell's modes that have a node where it's struck", _ {
		        Voice off{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> o = off.render(16384);
		        Voice middle{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        middle.setup.exciter_params.shape = {1.f, 1.f}; // position 0.5: the mode at ratio 2 has a node there
		        const std::vector<double> m = middle.render(16384);
		        const double before = level_at(o, 440.) / level_at(o, 220.);
		        const double after = level_at(m, 440.) / level_at(m, 220.);
		        expect(after / before).to_be_less_than(0.1);
	        });

	    it(
	        "keeps a struck mode resonator about as loud wherever it's struck, the knob's first step too", _ {
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK, Exciter::NOISE}) {
				        for (const float timbre : {-1.f, 1.f}) {
					        Voice off{exciter, family, 220.5, 0.5f, 0.5f, timbre};
					        const double reference = rms(off.render(8192));
					        for (const float shape : {0.02f, 0.1f, 0.5f, 1.f}) {
						        Voice voice{exciter, family, 220.5, 0.5f, 0.5f, timbre};
						        voice.setup.exciter_params.shape = {shape, shape};
						        expect(rms(voice.render(8192)) / reference).to_be_between(0.5, 2.);
					        }
				        }
			        }
		        }
	        });

	    it(
	        "rings at about the level it's struck at", _ {
		        for (const Resonator resonator :
		             {Resonator::STRING, Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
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
					        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
						        Voice voice{Exciter::NOISE, family, hz, damping, shape};
						        for (double v : voice.render(4096)) {
							        sane = sane && std::isfinite(v) && std::abs(v) <= 1.;
						        }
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
		        for (const Resonator resonator :
		             {Resonator::STRING, Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        Voice voice{Exciter::STRIKE, resonator, 440., 1.f, 0.5f, 0.5f};
			        voice.render(static_cast<int>(kSampleRate * 0.5)); // fully damped, 40 ms T60: long gone
			        expect(voice.state.resonator.quiet).to_be_true();
			        expect(peak(voice.render(1024))).to_equal(0.);
			        voice.state.retrigger();
			        expect(peak(voice.render(1024))).to_be_greater_than(0.01);
		        }
	        });

	    it(
	        "combs a string's excitation, history and all, from a line full of junk", _ {
		        engine::ResonatorState state{};
		        std::vector<float> storage(engine::kStringStorage, 123.f); // junk: an old note's samples
		        float* line = storage.data() + engine::kStringFront;
		        state.write = 2045; // the history crosses the ring's end
		        constexpr uint32_t kDelay = 100;
		        std::vector<float> got;
		        alignas(16) std::array<float, engine::kMaxBlock> block{};
		        for (int b = 0; b < 8; b++) { // blocks of 37: the impulse's echo lands two blocks on
			        std::fill(block.begin(), block.end(), 0.f);
			        if (b == 0) {
				        block[5] = 1.f;
			        }
			        engine::comb_excitation(block.data(), 37, kDelay, 0.70710678f, line, state);
			        got.insert(got.end(), block.begin(), block.begin() + 37);
			        state.write = (state.write + 37) & (engine::kStringLength - 1); // as render_string moves it on
		        }
		        double worst = 0.;
		        for (size_t i = 0; i < got.size(); i++) {
			        const double want = i == 5 ? 0.70710678 : i == 5 + kDelay ? -0.70710678 : 0.;
			        worst = std::max(worst, std::abs(got[i] - want));
		        }
		        expect(worst).to_be_less_than(1e-6);
	        });

	    it(
	        "takes the even harmonics out of a string plucked in the middle", _ {
		        // 220.5 Hz: a period of exactly 200 samples, so the comb's delay is 100
		        Voice off{Exciter::STRIKE, Resonator::STRING, 220.5, 0.3f, 1.f, 1.f};
		        const std::vector<double> o = off.render(16384);
		        Voice middle{Exciter::STRIKE, Resonator::STRING, 220.5, 0.3f, 1.f, 1.f};
		        middle.setup.exciter_params.shape = {1.f, 1.f};
		        const std::vector<double> m = middle.render(16384);
		        const double before = level_at(o, 441.) / level_at(o, 220.5);
		        const double after = level_at(m, 441.) / level_at(m, 220.5);
		        expect(after / before).to_be_less_than(0.1);
	        });

	    it(
	        "keeps combing a string after its strike or pluck is over, until the comb's copy is all in", _ {
		        // Periods of exactly 400, 800 and 1200 samples (delays of 200, 400, 600 at the middle): the copy
		        // lands blocks after a strike or pluck is over, however the blocks fall
		        for (const double period : {400., 800., 1200.}) {
			        for (const int block : {128, 37, 32}) {
				        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK}) {
					        const double hz = kSampleRate / period;
					        Voice off{exciter, Resonator::STRING, hz, 0.3f, 1.f, 1.f};
					        const std::vector<double> o = off.render(32768, block);
					        Voice middle{exciter, Resonator::STRING, hz, 0.3f, 1.f, 1.f};
					        middle.setup.exciter_params.shape = {1.f, 1.f};
					        const std::vector<double> m = middle.render(32768, block);
					        const double before = level_at(o, 2. * hz) / level_at(o, hz);
					        const double after = level_at(m, 2. * hz) / level_at(m, hz);
					        expect(after / before).to_be_less_than(0.1);
				        }
			        }
		        }
	        });

	    it(
	        "leaves position off below the lowest period it has room for", _ {
		        const engine::StringCoeffs low = engine::string_coeffs(1300.f, 0.f, 1.f);
		        expect(engine::comb_delay(0.5f, low)).to_equal(0u);
		        const engine::StringCoeffs edge = engine::string_coeffs(1270.f, 0.f, 1.f);
		        expect(engine::comb_delay(0.5f, edge)).to_equal(static_cast<uint32_t>(engine::kCombMaxDelay));
		        const engine::StringCoeffs middle = engine::string_coeffs(200.f, 0.f, 1.f);
		        expect(engine::comb_delay(0.f, middle)).to_equal(0u);
		        expect(engine::comb_delay(0.5f, middle)).to_equal(100u);
	        });

	    it(
	        "keeps a string's taps off its comb's history when its note drops below where the comb has room", _ {
		        // Combed at 36 Hz (a period of 1225), then let ring at 25 Hz (1764): the comb's history is still in the
		        // line, ahead of where the string writes, until the string writes over it. Changed in one of two
		        // otherwise identical strings, it mustn't be heard. Blocks of 125 leave the comb's last a tail of 3;
		        // a tone short of bright weights the taps beside the period, so a hold 2 short is heard
		        constexpr uint32_t kMask = engine::kStringLength - 1;
		        for (const int block : {128, 125, 37}) {
			        Voice a{Exciter::NOISE, Resonator::STRING, 36., 0.05f, 0.5f};
			        Voice b{Exciter::NOISE, Resonator::STRING, 36., 0.05f, 0.5f};
			        for (Voice* voice : {&a, &b}) {
				        voice->setup.exciter_params.shape = {1.f, 1.f};
				        voice->render(block * 40, block);
			        }
			        // Every sample the comb wrote that the string hasn't yet, ring copies and all: up to its last
			        // block's end, rounded up to 4, kCombOffset ahead
			        const uint32_t write = b.state.resonator.write;
			        const auto kept = static_cast<uint32_t>(engine::kCombOffset + ((block + 3) & ~3) - block);
			        for (size_t i = 0; i < engine::kStringStorage; i++) {
				        const uint32_t slot = (i + engine::kStringLength - engine::kStringFront) & kMask;
				        if (((slot - write) & kMask) < kept) {
					        b.line[i] += 0.25f;
				        }
			        }
			        for (Voice* voice : {&a, &b}) {
				        voice->setup.increment = increment_of(25.);
			        }
			        const std::vector<double> heard = a.render(block * 40, block, 0.f);
			        expect(b.render(block * 40, block, 0.f) == heard).to_be_true();
			        // And once the string's written over it, the note's own pitch
			        const std::vector<double> later = a.render(16384, block, 0.f);
			        expect(period(later, 1600, 1900) / (kSampleRate / 25.)).to_be_between(0.997, 1.003);
		        }
	        });

	    it(
	        "keeps a string about as loud wherever it's struck or plucked, the knob's first step too", _ {
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK, Exciter::NOISE}) {
			        for (const float timbre : {-1.f, 1.f}) {
				        Voice off{exciter, Resonator::STRING, 220.5, 0.5f, 0.5f, timbre};
				        const double reference = rms(off.render(8192));
				        for (const float shape : {0.02f, 0.1f, 0.5f, 1.f}) {
					        Voice voice{exciter, Resonator::STRING, 220.5, 0.5f, 0.5f, timbre};
					        voice.setup.exciter_params.shape = {shape, shape};
					        expect(rms(voice.render(8192)) / reference).to_be_between(0.5, 2.);
				        }
			        }
		        }
	        });

	    it(
	        "strikes or plucks a ringing string along its length as it would a silent one", _ {
		        // A string's linear: struck again while ringing, it plays what it would have rung on with, plus what
		        // the same strike plays on a silent line, but for rounding. Unless the comb reads the old note's
		        // samples, which fill the line where its history's to go, as the strike's: before it, it's silence
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK}) {
			        Voice ringing{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.5f, 1.f};
			        ringing.setup.exciter_params.shape = {1.f, 1.f}; // combed, so its own history's in the line too
			        ringing.render(8192, 128, 0x1p29f);
			        Voice rung{ringing};
			        Voice struck{ringing};
			        Voice fresh{exciter, Resonator::STRING, 220., 0.1f, 0.5f, 1.f};
			        for (Voice* voice : {&struck, &fresh}) {
				        voice->setup.exciter = exciter;
				        voice->setup.exciter_params.shape = {1.f, 1.f};
			        }
			        struck.state.retrigger();
			        struck.state.exciter = fresh.state.exciter;
			        const std::vector<double> l = rung.render(4096, 128, 0.f);
			        const std::vector<double> s = struck.render(4096, 128, 0x1p29f);
			        const std::vector<double> f = fresh.render(4096, 128, 0x1p29f);
			        double worst = 0.;
			        for (size_t i = 0; i < f.size(); i++) {
				        worst = std::max(worst, std::abs(s[i] - l[i] - f[i]));
			        }
			        expect(peak(f)).to_be_greater_than(0.01);
			        expect(worst).to_be_less_than(1e-6); // rounding: a few 1e-8
		        }
	        });

	    it(
	        "changes position mid-pluck without reading history it never wrote", _ {
		        // As above, with the position moved from near the end to the middle 32 samples in, while the pluck or
		        // noise is still coming in: the comb's delay grows from 28 to 100, reaching further back than it did,
		        // past the excitation's start into the silence before it, never the old note
		        for (const Exciter exciter : {Exciter::PLUCK, Exciter::NOISE}) {
			        Voice ringing{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.5f, 1.f};
			        ringing.render(8192, 128, 0x1p29f);
			        Voice rung{ringing};
			        Voice struck{ringing};
			        // A pluck two periods long; noise at its densest
			        Voice fresh{exciter, Resonator::STRING, 220., 0.1f, 0.5f, exciter == Exciter::PLUCK ? -1.f : 1.f};
			        for (Voice* voice : {&struck, &fresh}) {
				        voice->setup.exciter = exciter;
				        voice->setup.exciter_params = fresh.setup.exciter_params;
				        voice->setup.exciter_params.shape = {0.2f, 0.2f};
			        }
			        struck.state.retrigger();
			        struck.state.exciter = fresh.state.exciter;
			        std::vector<double> l = rung.render(32, 32, 0.f);
			        std::vector<double> s = struck.render(32, 32, 0x1p27f);
			        std::vector<double> f = fresh.render(32, 32, 0x1p27f);
			        for (Voice* voice : {&struck, &fresh}) {
				        voice->setup.exciter_params.shape = {1.f, 1.f};
			        }
			        std::ranges::copy(rung.render(2048, 128, 0.f), std::back_inserter(l));
			        std::ranges::copy(struck.render(2048, 128, 0x1p27f), std::back_inserter(s));
			        std::ranges::copy(fresh.render(2048, 128, 0x1p27f), std::back_inserter(f));
			        double worst = 0.;
			        for (size_t i = 0; i < f.size(); i++) {
				        worst = std::max(worst, std::abs(s[i] - l[i] - f[i]));
			        }
			        expect(peak(f)).to_be_greater_than(0.01);
			        expect(peak(s)).to_be_less_than(1.);
			        expect(worst).to_be_less_than(1e-6); // rounding: a few 1e-8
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
