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
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <span>
#include <utility>
#include <vector>

namespace engine = deluge::dsp::fixed::physical;
using engine::Exciter;
using engine::Resonator;

namespace {

constexpr double kSampleRate = 44100.;
constexpr double kTau = 6.283185307179586;
/// About the gain a source gets at the default osc volume (Q31 units: 1/32 of full scale), as the emulator measured
constexpr float kTypicalGain = 0x1p26f;
/// A gain quiet enough that a string isn't pulled sharp (string.h's kStringPitchDrop: under a cent's left at pitch),
/// for what's about a string at rest: its tuning, its tone, its being linear
constexpr float kQuietGain = 0x1p22f;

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
		    .exciter_params = {.timbre = timbre, .colour = colour, .shape = 0.f},
		    .resonator_params = {.timbre = 1.f, .colour = damping, .shape = shape},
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
	template <class BeforeBlock>
	std::vector<double> render(int samples, int block, float gain, bool forceRecompute, BeforeBlock&& beforeBlock) {
		setup.gain = {gain, gain};
		engine::Scratch scratch{};
		std::vector<double> out;
		alignas(16) std::array<int32_t, engine::kMaxBlock> buffer{};
		for (int done = 0; done < samples; done += block) {
			const int n = std::min(block, samples - done);
			beforeBlock(*this, done);
			if (forceRecompute) {
				if (state.coefficients.kind == engine::CoefficientCache::Kind::STRING) {
					// Recomputed, but still glided from (part.cpp's plan_glide())
					state.coefficients.payload.string.period_input = -1.f;
				}
				else {
					state.coefficients.kind = engine::CoefficientCache::Kind::NONE;
				}
			}
			engine::render_part({&setup, nullptr},
			                    std::span{reinterpret_cast<deluge::dsp::q31*>(buffer.data()), static_cast<size_t>(n)},
			                    engine::Output::REPLACE, scratch);
			for (int i = 0; i < n; i++) {
				out.push_back(buffer[i] * 0x1p-31);
			}
		}
		return out;
	}

	std::vector<double> render(int samples, int block = 128, float gain = 0x1p30f, bool forceRecompute = false) {
		return render(samples, block, gain, forceRecompute, [](Voice&, int) {});
	}
};

bool same_rendered_state(const Voice& a, const Voice& b) {
	const auto& ae = a.state.exciter;
	const auto& be = b.state.exciter;
	const auto& ar = a.state.resonator;
	const auto& br = b.state.resonator;
	return ae.noise == be.noise && ae.position == be.position && ae.lowpass == be.lowpass
	       && ae.noise_index == be.noise_index && ar.modal.modes == br.modal.modes
	       && ar.modal.previous == br.modal.previous && ar.string.write == br.string.write
	       && ar.string.cancel == br.string.cancel && ar.string.cancel_left == br.string.cancel_left
	       && ar.level == br.level && ar.struck == br.struck && ar.quiet == br.quiet
	       && ar.string.comb.primed == br.string.comb.primed && ar.string.comb.left == br.string.comb.left
	       && ar.string.comb.scale == br.string.comb.scale && ar.string.comb.since == br.string.comb.since
	       && ar.string.clean == br.string.clean && a.line == b.line;
}

struct RenderTiming {
	double nanosecondsPerSample;
	double worstBlockNanoseconds;
};

void set_bench_controls(Voice& voice, int block, bool modulated) {
	voice.setup.increment = increment_of(220.);
	if (!modulated) {
		return;
	}
	voice.setup.increment += static_cast<uint32_t>(block % 31) * 12000u;
	voice.setup.resonator_params.colour = 0.1f + static_cast<float>(block % 13) * 0.001f;
	voice.setup.resonator_params.shape = 0.4f + static_cast<float>(block % 17) * 0.001f;
	voice.setup.exciter_params.colour = static_cast<float>(block % 9) * 0.01f;
	voice.setup.exciter_params.shape = static_cast<float>(block % 11) * 0.02f;
}

double render_timed(Voice& voice, engine::Scratch& scratch, std::array<int32_t, engine::kMaxBlock>& output, int block,
                    bool forceRecompute) {
	if (forceRecompute) {
		voice.state.coefficients.kind = engine::CoefficientCache::Kind::NONE;
	}
	const auto start = std::chrono::steady_clock::now();
	engine::render_part({&voice.setup, nullptr},
	                    std::span{reinterpret_cast<deluge::dsp::q31*>(output.data()), static_cast<size_t>(block)},
	                    engine::Output::REPLACE, scratch);
	return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
}

RenderTiming measure_onset(Voice& voice, int block, bool forceRecompute, bool modulated) {
	constexpr int kIterations = 128;
	engine::Scratch scratch{};
	alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
	double total = 0.;
	double worst = 0.;
	for (int i = 0; i < kIterations; i++) {
		set_bench_controls(voice, i, modulated);
		voice.state = engine::SourceState::starting(static_cast<uint32_t>(i * 16));
		voice.state.retrigger();
		std::fill(voice.line.begin(), voice.line.end(), 0.f);
		const double elapsed = render_timed(voice, scratch, output, block, forceRecompute);
		total += elapsed;
		worst = std::max(worst, elapsed);
	}
	return {total / (kIterations * block), worst};
}

RenderTiming measure_steady(Voice& voice, int block, bool forceRecompute, bool modulated) {
	constexpr int kIterations = 256;
	engine::Scratch scratch{};
	alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
	double total = 0.;
	double worst = 0.;
	for (int i = 16; i < 16 + kIterations; i++) {
		set_bench_controls(voice, i, modulated);
		const double elapsed = render_timed(voice, scratch, output, block, forceRecompute);
		total += elapsed;
		worst = std::max(worst, elapsed);
	}
	return {total / (kIterations * block), worst};
}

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

/// The frequency of @p x's strongest partial within @p below and @p above cents of @p hz, in Hz: the peak of its
/// Hann-windowed DTFT, found on a grid of half bins, then by golden section between the grid points either side
double partial_hz(std::span<const double> x, double hz, double below, double above) {
	const auto n = static_cast<double>(x.size());
	std::vector<double> windowed(x.size());
	for (size_t i = 0; i < x.size(); i++) {
		windowed[i] = x[i] * (0.5 - (0.5 * std::cos(kTau * static_cast<double>(i) / n)));
	}
	const auto magnitude = [&](double f) {
		const double w = kTau * f / kSampleRate;
		// A rotating phasor, renormalised now and then
		double c = 1.;
		double s = 0.;
		const double dc = std::cos(w);
		const double ds = std::sin(w);
		double re = 0.;
		double im = 0.;
		for (size_t i = 0; i < windowed.size(); i++) {
			re += windowed[i] * c;
			im -= windowed[i] * s;
			const double next = (c * dc) - (s * ds);
			s = (s * dc) + (c * ds);
			c = next;
			if ((i & 1023) == 1023) {
				const double r = 1. / std::hypot(c, s);
				c *= r;
				s *= r;
			}
		}
		return std::hypot(re, im);
	};
	const double step = 0.5 * kSampleRate / n;
	const double low = hz * std::exp2(-below / 1200.);
	const double high = hz * std::exp2(above / 1200.);
	double best = low;
	double best_magnitude = -1.;
	for (double f = low; f <= high; f += step) {
		const double m = magnitude(f);
		if (m > best_magnitude) {
			best_magnitude = m;
			best = f;
		}
	}
	double a = best - step;
	double b = best + step;
	constexpr double kGolden = 0.6180339887498949;
	double c = b - (kGolden * (b - a));
	double d = a + (kGolden * (b - a));
	double mc = magnitude(c);
	double md = magnitude(d);
	for (int i = 0; i < 40; i++) {
		if (mc > md) {
			b = d;
			d = c;
			md = mc;
			c = b - (kGolden * (b - a));
			mc = magnitude(c);
		}
		else {
			a = c;
			c = d;
			mc = md;
			d = a + (kGolden * (b - a));
			md = magnitude(d);
		}
	}
	return 0.5 * (a + b);
}

/// The string resonator's shape for @p stiffness (string.h's kMaxStringStiffness at 1)
float stiff_shape(float stiffness) {
	return stiffness / engine::kMaxStringStiffness;
}

/// A stiff string's loop, excited by @p input, through its one allpass or both (a low string's), as part.cpp picks.
/// Its taps glide from @p from's, or stay put without one
template <bool kWide>
void render_stiff(int32_t* out, int n, const float* input, const engine::StringCoeffs& coeffs, float* line,
                  engine::StringState& state, bool cancels_dc = true, const engine::StringCoeffs* from = nullptr) {
	const engine::StringCoeffs& was = from != nullptr ? *from : coeffs;
	if constexpr (!kWide) {
		engine::render_string_narrow(out, n, input, false, coeffs, was, line, state, cancels_dc);
	}
	else if (coeffs.allpass2 != 0.f) {
		engine::render_string_wide<true, false, engine::Stiffness::TWO, true>(out, n, input, coeffs, was, line, state,
		                                                                      cancels_dc);
	}
	else {
		engine::render_string_wide<true, false, engine::Stiffness::ONE, true>(out, n, input, coeffs, was, line, state,
		                                                                      cancels_dc);
	}
}

/// How far, in cents, a quiet plucked string at @p hz, @p stiffness stiff, has its partials 1 to 5 from the
/// harmonics of @p hz (the 1st's from @p hz itself)
std::array<double, 5> partial_cents(double hz, float stiffness) {
	Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.f, stiff_shape(stiffness)};
	const std::vector<double> out = voice.render(4096 + 32768, 128, kQuietGain);
	const std::span tail = std::span{out}.subspan(4096);
	std::array<double, 5> cents{};
	for (size_t k = 1; k <= 5; k++) {
		const double harmonic = hz * static_cast<double>(k);
		cents[k - 1] = 1200. * std::log2(partial_hz(tail, harmonic, 20., 80.) / harmonic);
	}
	return cents;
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

/// The T60 a resonator's fundamental is tuned to at @p damping, in seconds (decay_rate(), log2(1000) per T60), so
/// these follow it as it's retuned
double expected_t60(float damping) {
	return 9.96578428 / static_cast<double>(engine::decay_rate(damping)) / kSampleRate;
}

struct ExciterRender {
	engine::ExciterState state;
	std::vector<float> output;
	std::vector<float> next;
};

ExciterRender render_exciter_blocks(const engine::ExciterCoeffs& coeffs, int samples, int block) {
	ExciterRender result{.state = engine::SourceState::starting(17).exciter,
	                     .output = std::vector<float>(samples),
	                     .next = std::vector<float>(128)};
	alignas(16) std::array<float, engine::kMaxBlock> output{};
	for (int done = 0; done < samples; done += block) {
		const int n = std::min(block, samples - done);
		engine::render_exciter(coeffs, 0.75f, n, result.state, output.data());
		std::copy_n(output.begin(), n, result.output.begin() + done);
	}
	engine::render_exciter(coeffs, 0.75f, 128, result.state, output.data());
	std::copy_n(output.begin(), 128, result.next.begin());
	return result;
}

/// A string struck into a line holding an old note's samples (all 123, far louder than anything of its own) and into
/// a zeroed one, alike but for that, from @p start on the ring, in blocks of @p block, its period growing from 100
/// samples to @p top over its first @p ramp blocks (slowly enough, and it glides: part.cpp's plan_glide()). Struck at
/// @p shape along it: if that's not 0, combed, and struck again every 10 blocks, its comb's history going in somewhere
/// new each time. Whether they play the same, and how loud
std::pair<bool, double> reused_line_unheard(float shape, double top, int block, uint32_t start, int ramp = 30) {
	Voice fresh{Exciter::STRIKE, Resonator::STRING, kSampleRate / 100., 0.1f, 0.f, -1.f};
	fresh.setup.exciter_params.shape = shape;
	fresh.state.resonator.string.write = start;
	Voice reused{fresh};
	std::ranges::fill(reused.line, 123.f);
	reused.state.resonator.string.clean = 0;
	const auto grow = [&](Voice& voice, int done) {
		const int b = done / block;
		const double period = 100. + ((top - 100.) * std::min(b, ramp - 1) / (ramp - 1.));
		voice.setup.increment = increment_of(kSampleRate / period);
		if (shape > 0.f && b > 0 && b % 10 == 0) {
			voice.state.retrigger();
		}
	};
	const int length = block * (ramp + 30);
	const std::vector<double> heard = fresh.render(length, block, 0x1p30f, false, grow);
	return {reused.render(length, block, 0x1p30f, false, grow) == heard, peak(heard)};
}

/// Render @p voice in blocks of 64 at @p gain until its stretch has been at least a cent and then reads 0, for at
/// most 4 s. Whether it got there
bool settle(Voice& voice, float gain) {
	bool stretched = false;
	for (int done = 0; done < static_cast<int>(kSampleRate * 4.); done += 64) {
		voice.render(64, 64, gain);
		const float stretch = voice.state.resonator.stretch;
		stretched = stretched || stretch >= engine::kStretchFloor;
		if (stretched && stretch == 0.f) {
			return true;
		}
	}
	return false;
}

/// Render @p voice in up to @p blocks blocks of 64 at @p gain. Whether its stretch reached a cent
bool stretches_within(Voice& voice, float gain, int blocks) {
	for (int b = 0; b < blocks; b++) {
		voice.render(64, 64, gain);
		if (voice.state.resonator.stretch >= engine::kStretchFloor) {
			return true;
		}
	}
	return false;
}

} // namespace

describe physical(
    "Physical engine", $ {
	    it(
	        "tunes a plucked string to its note, fractional periods included", _ {
		        // Quiet: loud, it's pulled sharp (below)
		        for (const double hz : {110., 220., 261.63, 440., 1046.5}) {
			        Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.1f, 0.f};
			        const std::vector<double> out = voice.render(16384, 128, kQuietGain);
			        const double expected = kSampleRate / hz;
			        const double found = period(std::span{out}.subspan(4096), static_cast<int>(expected * 0.8),
			                                    static_cast<int>(expected * 1.2));
			        expect(found / expected).to_be_between(0.997, 1.003);
		        }
	        });

	    it(
	        "pulls a loud string sharp, settling back to pitch as it rings out", _ {
		        // Four times the default osc volume's level: a hard pluck. kStringPitchDrop sharp at the default's
		        // level, past it here but never twice it; and at pitch again once it's quiet. Noise, driving it evenly,
		        // leaves it at pitch
		        const double expected = kSampleRate / 220.;
		        const auto period_from = [&](const std::vector<double>& out, double seconds, int samples) {
			        const auto start = static_cast<size_t>(seconds * kSampleRate);
			        return period(std::span{out}.subspan(start, samples), static_cast<int>(expected * 0.8),
			                      static_cast<int>(expected * 1.2));
		        };
		        const double most = 1. / (1. + (2. * engine::kStringPitchDrop));
		        for (const Exciter exciter : {Exciter::PLUCK, Exciter::STRIKE}) {
			        Voice voice{exciter, Resonator::STRING, 220., 0.1f, 0.f};
			        const std::vector<double> out =
			            voice.render(static_cast<int>(kSampleRate * 2.), 128, kTypicalGain * 4);
			        const double early = period_from(out, 0.01, 2048) / expected;
			        expect(early).to_be_between(most - 0.001, 1. / (1. + engine::kStringPitchDrop));
			        expect(period_from(out, 1.6, 8192) / expected).to_be_between(0.997, 1.003);
		        }
		        Voice noise{Exciter::NOISE, Resonator::STRING, 220., 0.1f, 0.f};
		        const std::vector<double> out =
		            noise.render(static_cast<int>(kSampleRate * 0.5), 128, kTypicalGain * 4);
		        expect(period_from(out, 0.2, 8192) / expected).to_be_between(0.997, 1.003);
	        });

	    it(
	        "bends a string smoothly, without a step where a block starts", _ {
		        // A low, dark string, rung a second so its pluck's brightness is gone and a step in where its taps
		        // read stands out: bent up 0.4% a block, three and a bit samples of its period. Gliding, its taps move
		        // a little every four samples, a block's edge no differently; stepped a block at a time, the edges
		        // curve about six times as sharply as anywhere else. Quiet, so only the bend moves it
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 55., 0.1f, 0.f, -1.f, -1.f};
		        voice.render(static_cast<int>(kSampleRate), 128, kQuietGain);
		        const auto bend = [](Voice& v, int) {
			        v.setup.increment = static_cast<uint32_t>(static_cast<double>(v.setup.increment) * 1.004);
		        };
		        const std::vector<double> out = voice.render(128 * 16, 128, kQuietGain, false, bend);
		        double edges = 0.;
		        double steps = 0.;
		        for (size_t i = 2; i < out.size(); i++) {
			        const double curve = std::abs(out[i] - (2. * out[i - 1]) + out[i - 2]);
			        if (i % 128 < 2) {
				        edges = std::max(edges, curve);
			        }
			        else if (i % 4 < 2) {
				        steps = std::max(steps, curve);
			        }
		        }
		        expect(steps).to_be_greater_than(0.);
		        expect(edges).to_be_less_than(steps * 2.);
	        });

	    it(
	        "glides a string's taps to the same taps as it plays them steadily", _ {
		        // A glide with nowhere to go is the steady loop, to the bit
		        for (const bool wide : {false, true}) {
			        engine::StringState steady_state{};
			        engine::StringState glide_state{};
			        std::vector<float> steady_line(engine::kStringStorage, 0.f);
			        std::vector<float> glide_line(engine::kStringStorage, 0.f);
			        const engine::StringCoeffs coeffs = engine::string_coeffs(37.3f, 0.7f, 0.4f);
			        const engine::StringCoeffs same_taps = coeffs; // a glide from where it already is
			        alignas(16) std::array<float, engine::kMaxBlock> input{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> steady{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> glide{};
			        bool same = true;
			        for (int block = 0; block < 20; block++) {
				        for (int i = 0; i < 128; i++) {
					        input[i] = block < 2 ? std::sin(i * 0.37f) * 0.4f : 0.f;
				        }
				        float* s = steady_line.data() + engine::kStringFront;
				        float* g = glide_line.data() + engine::kStringFront;
				        if (wide) {
					        engine::render_string_wide<true, false, engine::Stiffness::NONE, false>(
					            steady.data(), 128, input.data(), coeffs, coeffs, s, steady_state, true);
					        engine::render_string_wide<true, false, engine::Stiffness::NONE, true>(
					            glide.data(), 128, input.data(), coeffs, same_taps, g, glide_state, true);
				        }
				        else {
					        engine::render_string_narrow(steady.data(), 128, input.data(), false, coeffs, coeffs, s,
					                                     steady_state, true);
					        engine::render_string_narrow(glide.data(), 128, input.data(), false, coeffs, same_taps, g,
					                                     glide_state, true);
				        }
				        same = same && steady == glide;
			        }
			        expect(same).to_be_true();
		        }
	        });

	    it(
	        "decays a string in about the time its damping asks, high and darkened by it too", _ {
		        // Damping 0.25, halfway up its menu, darkens it to half its undamped tone; high, the loop gain makes up
		        // what the loss filter takes from the fundamental
		        const double asked = expected_t60(0.25f);
		        for (const double hz : {220., 1760.}) {
			        Voice voice{Exciter::STRIKE, Resonator::STRING, hz, 0.25f, 0.f, 0.f};
			        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 0.6));
			        expect(t60(out, 0.1, 0.5)).to_be_between(asked * 0.75, asked * 1.25);
		        }
	        });

	    it(
	        "rings for a long time undamped", _ {
		        // Its fundamental at the longest T60 there is; what's measured is the whole sound, whose higher modes
		        // and harmonics die sooner (an undamped string's tone is short of bright, so it mellows)
		        const double longest = expected_t60(0.f);
		        for (const Resonator resonator :
		             {Resonator::STRING, Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        Voice voice{Exciter::STRIKE, resonator, 220., 0.f, 1.f, 0.f};
			        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 2.5));
			        expect(t60(out, 0.5, 2.4)).to_be_greater_than(longest * 0.75);
		        }
	        });

	    it(
	        "lets a quiet note ring out as long as a loud one", _ {
		        // Rung 25 dB down from where it was struck: the modes struck 60 dB down, past where a level fixed at
		        // −72 dBFS would have cut them; the string 36 dB down, as far as its 16 bits go
		        const double rung = expected_t60(0.25f) * 25. / 60.;
		        for (const auto [resonator, gain] :
		             {std::pair{Resonator::BAR, 0x1p20f}, std::pair{Resonator::STRING, 0x1p24f}}) {
			        Voice voice{Exciter::STRIKE, resonator, 220., 0.25f, 0.5f, 0.f};
			        voice.render(static_cast<int>(kSampleRate * rung), 128, gain);
			        expect(voice.state.resonator.quiet).to_be_false();
		        }
	        });

	    it(
	        "rings a held note on until it's far below its strike, however quietly struck and however short the blocks",
	        _ {
		        // Held (its gain on) and left to die away in the short blocks the Deluge can render: when it's skipped
		        // as quiet, its last 2048 samples must be at least 80 dB below its strike's peak. A low string in
		        // 32-sample blocks is where a block can fall between its passes, so a level read from that block alone
		        // reads far too low
		        struct Case {
			        Exciter exciter;
			        Resonator resonator;
			        double hz;
		        };
		        double nearest = 1e9; // the least, over every case, of how far below its strike it was cut
		        bool all_quiet = true;
		        for (const Case c :
		             {Case{Exciter::PLUCK, Resonator::STRING, 41.2}, Case{Exciter::PLUCK, Resonator::STRING, 65.4},
		              Case{Exciter::PLUCK, Resonator::STRING, 220.}, Case{Exciter::STRIKE, Resonator::BAR, 65.4},
		              Case{Exciter::STRIKE, Resonator::DRUM, 55.}}) {
			        for (const float gain : {0x1p26f, 0x1p20f}) {
				        Voice voice{c.exciter, c.resonator, c.hz, 0.25f, 0.5f};
				        std::vector<double> out;
				        constexpr int kBlock = 32;
				        const auto limit = static_cast<size_t>(kSampleRate * 30.);
				        while (out.size() < limit && (out.size() < 4096 || !voice.state.resonator.quiet)) {
					        const std::vector<double> block = voice.render(kBlock, kBlock, gain);
					        out.insert(out.end(), block.begin(), block.end());
				        }
				        all_quiet = all_quiet && voice.state.resonator.quiet;
				        double struck = 0.;
				        for (size_t i = 0; i < static_cast<size_t>(kSampleRate / 2); i++) {
					        struck = std::max(struck, std::abs(out[i]));
				        }
				        double last = 0.;
				        for (size_t i = out.size() - 2048; i < out.size(); i++) {
					        last = std::max(last, std::abs(out[i]));
				        }
				        nearest = std::min(nearest, 20. * std::log10(struck / std::max(last, 1e-30)));
			        }
		        }
		        expect(all_quiet).to_be_true();
		        expect(nearest).to_be_greater_than(80.);
	        });

	    it(
	        "keeps a low string alive across short blocks until its first delayed pulse", _ {
		        Voice voice{Exciter::STRIKE, Resonator::STRING, 21.6, 0.1f, 0.f};
		        voice.render(4096, 4);
		        expect(voice.state.resonator.quiet).to_be_false();
	        });

	    it(
	        "measures quiet time by samples rather than block count", _ {
		        // 90 dB down at a string's held level's 2.6 dB a period (part.cpp's kHoldDropPerPeriod): some 70,000
		        // samples at 21.6 Hz, within 1% whatever the blocks
		        bool same = true;
		        for (const int block : {4, 8, 32, 36, 37, 125, 128}) {
			        Voice voice{Exciter::PLUCK, Resonator::STRING, 21.6, 0.1f, 0.f};
			        voice.setup.gain = {0.f, 0.f};
			        voice.state.resonator.level = 1.f;
			        voice.state.resonator.struck = 1.f;
			        voice.render(65536, block, 0.f);
			        same = same && !voice.state.resonator.quiet;
			        voice.render(10240, block, 0.f);
			        same = same && voice.state.resonator.quiet;
		        }
		        expect(same).to_be_true();
	        });

	    it(
	        "darkens a string as it's damped", _ {
		        // Quiet, so it's at pitch, its harmonics where they're measured
		        Voice bright{Exciter::PLUCK, Resonator::STRING, 220., 0.f, 0.f, 1.f, 1.f};
		        // Halfway up the damping's menu: half the undamped tone
		        Voice dark{Exciter::PLUCK, Resonator::STRING, 220., 0.25f, 0.f, 1.f, 1.f};
		        const std::vector<double> b = bright.render(16384, 128, kQuietGain);
		        const std::vector<double> d = dark.render(16384, 128, kQuietGain);
		        const auto tail = [](const std::vector<double>& x) { return std::span{x}.subspan(8192); };
		        // The 16th harmonic: the tone's loss grows as ω², and the 8th is too close to the fundamental to hear
		        // the step down from the undamped tone
		        const double bright_ratio = level_at(tail(b), 220. * 16) / level_at(tail(b), 220.);
		        const double dark_ratio = level_at(tail(d), 220. * 16) / level_at(tail(d), 220.);
		        expect(dark_ratio).to_be_less_than(bright_ratio * 0.75);
	        });

	    it(
	        "gets the same string from its four-wide and eight-wide loops", _ {
		        engine::StringState narrow_state{};
		        engine::StringState wide_state{};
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
			        engine::render_string_narrow(narrow.data(), n, input.data(), false, coeffs, coeffs,
			                                     narrow_line.data() + engine::kStringFront, narrow_state, true);
			        engine::render_string_wide<true, false, engine::Stiffness::NONE, false>(
			            wide.data(), n, input.data(), coeffs, coeffs, wide_line.data() + engine::kStringFront,
			            wide_state, true);
			        same = same && std::equal(narrow.begin(), narrow.begin() + n, wide.begin());
		        }
		        expect(same).to_be_true();
	        });

	    it(
	        "keeps a string's partials harmonic unless it's stiff", _ {
		        for (const double hz : {110., 440., 1760.}) {
			        const std::array<double, 5> cents = partial_cents(hz, 0.f);
			        for (const double c : cents) {
				        expect(c).to_be_between(-0.3, 0.3);
			        }
		        }
	        });

	    it(
	        "stretches a stiff string's overtones sharp, more the higher they are, its fundamental at its note", _ {
		        // At 0.15: about 1.7, 4.3 and 7.5 cents for the 2nd, 3rd and 4th (kMaxStringStiffness), alike at
		        // every pitch from C3 up to about 1 kHz
		        for (const double hz : {131., 220., 440.}) {
			        const std::array<double, 5> cents = partial_cents(hz, 0.15f);
			        expect(cents[0]).to_be_between(-0.3, 0.3);
			        expect(cents[1]).to_be_between(1.4, 2.);
			        expect(cents[2]).to_be_between(3.7, 4.8);
			        expect(cents[3]).to_be_between(6.6, 8.3);
			        expect(cents[4]).to_be_greater_than(cents[3]);
		        }
	        });

	    it(
	        "bends a low stiff string's overtones from its lowest partials up to C3's, its lowest less", _ {
		        // Below C3 (kStiffestLoop) its first allpass's delay at 0 Hz, K, stays as C3's, and a second allpass
		        // takes the rest of the 2 an octave one would grow by. Its lowest partials bend less, but still more
		        // the higher they go, the fundamental at its note
		        const auto delay_k = [](float a) { return (1. - a) / (1. + a); };
		        const auto first = [&](double hz) {
			        return delay_k(engine::string_coeffs(kSampleRate / hz, 0.f, 1.f, 0.15f).allpass);
		        };
		        const auto both = [&](double hz) {
			        const engine::StringCoeffs coeffs = engine::string_coeffs(kSampleRate / hz, 0.f, 1.f, 0.15f);
			        return delay_k(coeffs.allpass) + (coeffs.allpass2 != 0.f ? delay_k(coeffs.allpass2) : 0.);
		        };
		        expect(first(130.81)).to_be_greater_than(1.);
		        expect(engine::string_coeffs(kSampleRate / 130.81, 0.f, 1.f, 0.15f).allpass2).to_equal(0.f);
		        for (const double hz : {110., 65.41, 32.7}) {
			        expect(first(hz)).to_be_between(first(130.81) * 0.999, first(130.81) * 1.001);
			        expect(both(hz) / both(hz * 2.)).to_be_between(1.95, 2.05);
		        }
		        expect(first(261.63) / first(523.25)).to_be_between(1.95, 2.05); // above C3, as before
		        const std::array<double, 5> c3_cents = partial_cents(130.81, 0.15f);
		        double previous_second = c3_cents[1];
		        for (const double hz : {110., 55.}) {
			        const std::array<double, 5> cents = partial_cents(hz, 0.15f);
			        expect(cents[0]).to_be_between(-0.3, 0.3);
			        expect(cents[1]).to_be_greater_than(0.);
			        expect(cents[1]).to_be_less_than(previous_second);
			        for (size_t i = 2; i < cents.size(); i++) {
				        expect(cents[i]).to_be_greater_than(cents[i - 1]);
			        }
			        previous_second = cents[1];
		        }
	        });

	    it(
	        "keeps a stiff string's top notes in tune, less stiff as the room for its allpass runs out", _ {
		        // At 0.15 it's down to a half-cent at 1760 Hz, and gone by 2.1 kHz; at the knob's top it reaches
		        // higher; stiffer still, it's held off kMinStringPeriod at the very top
		        const std::array<double, 5> high = partial_cents(1760., 0.15f);
		        expect(high[0]).to_be_between(-0.3, 0.3);
		        expect(high[1]).to_be_between(0.2, 1.);
		        expect(engine::string_coeffs(kSampleRate / 2200., 0.f, 1.f, 0.15f).allpass).to_equal(0.f);
		        for (const double hz : {2000., 3000.}) {
			        Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.f, 1.f};
			        expect(engine::string_coeffs(kSampleRate / hz, 0.f, 1.f, engine::kMaxStringStiffness).allpass)
			            .to_be_less_than(0.f);
			        const std::vector<double> out = voice.render(4096 + 32768, 128, kQuietGain);
			        const double found = partial_hz(std::span{out}.subspan(4096), hz, 20., 20.);
			        expect(1200. * std::log2(found / hz)).to_be_between(-0.3, 0.3);
		        }
		        for (const float period : {6.5f, 7.f, 9.f}) {
			        const engine::StringCoeffs coeffs = engine::string_coeffs(period, 0.f, 1.f, 1.f);
			        expect(coeffs.allpass).to_be_less_than(0.f);
			        expect(coeffs.period_samples >= static_cast<float>(engine::kMinStringPeriod)).to_be_true();
		        }
	        });

	    it(
	        "gets the same stiff string from its four-wide and eight-wide loops, and gliding nowhere", _ {
		        // A long loop, and a short one, its taps at 17; and low strings', below C3, through both allpasses
		        for (const float loop : {37.3f, 19.9f, 600.f, 1500.f}) {
			        const engine::StringCoeffs coeffs = engine::string_coeffs(loop, 0.7f, 0.4f, 0.4f);
			        const engine::StringCoeffs same_taps = coeffs; // a glide from where it already is
			        expect(coeffs.allpass).to_be_less_than(0.f);
			        if (loop > engine::kStiffestLoop) {
				        expect(coeffs.allpass2).to_be_less_than(0.f);
			        }
			        expect(coeffs.loop_samples).to_equal(loop);
			        expect(coeffs.period_samples).to_be_less_than(loop - 1.f);
			        engine::StringState narrow_state{};
			        engine::StringState wide_state{};
			        engine::StringState glide_state{};
			        std::vector<float> narrow_line(engine::kStringStorage, 0.f);
			        std::vector<float> wide_line(engine::kStringStorage, 0.f);
			        std::vector<float> glide_line(engine::kStringStorage, 0.f);
			        alignas(16) std::array<float, engine::kMaxBlock> input{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> narrow{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> wide{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> glide{};
			        bool same = true;
			        bool heard = false;
			        for (int block = 0; block < 40; block++) {
				        const int n = (block % 3 == 0) ? 125 : 128;
				        for (int i = 0; i < n; i++) {
					        input[i] = block < 2 ? std::sin(i * 0.37f) * 0.4f : 0.f;
				        }
				        render_stiff<false>(narrow.data(), n, input.data(), coeffs,
				                            narrow_line.data() + engine::kStringFront, narrow_state);
				        render_stiff<true>(wide.data(), n, input.data(), coeffs,
				                           wide_line.data() + engine::kStringFront, wide_state);
				        render_stiff<true>(glide.data(), n, input.data(), coeffs,
				                           glide_line.data() + engine::kStringFront, glide_state, true, &same_taps);
				        same = same && std::equal(narrow.begin(), narrow.begin() + n, wide.begin())
				               && std::equal(narrow.begin(), narrow.begin() + n, glide.begin());
				        heard =
				            heard || std::any_of(narrow.begin(), narrow.begin() + n, [](int32_t v) { return v != 0; });
			        }
			        expect(same).to_be_true();
			        expect(heard).to_be_true();
		        }
	        });

	    it(
	        "plays a glide the same four at a time as eight at a time", _ {
		        // A real glide: from and to on the same whole period, at different fractions. Blocks are whole eights,
		        // so neither loop overruns the block, and the lines match over the whole ring
		        for (const auto& [loop, stiffness] :
		             std::array<std::pair<float, float>, 3>{{{37.3f, 0.f}, {37.3f, 0.4f}, {600.f, 0.4f}}}) {
			        const engine::StringCoeffs to = engine::string_coeffs(loop, 0.7f, 0.4f, stiffness);
			        const float fraction = to.period_samples - static_cast<float>(to.period);
			        const float other = fraction > 0.5f ? fraction - 0.4f : fraction + 0.4f;
			        const engine::StringCoeffs from = engine::string_coeffs_on(
			            static_cast<float>(to.period) + other, to.period, 0.7f, 0.4f, loop, to.allpass, to.allpass2);
			        expect(std::equal(to.taps.begin(), to.taps.end(), from.taps.begin())).to_be_false();
			        const engine::Stiffness kind = engine::string_stiffness(to);
			        expect(kind).to_equal(stiffness == 0.f               ? engine::Stiffness::NONE
			                              : loop > engine::kStiffestLoop ? engine::Stiffness::TWO
			                                                             : engine::Stiffness::ONE);
			        for (const bool input_on : {false, true}) {
				        for (const bool add : {false, true}) {
					        for (const int n : {8, 16, 64, 128}) {
						        engine::StringState narrow_state{};
						        narrow_state.write = engine::kStringLength - 40; // so the blocks wrap the ring
						        engine::StringState wide_state = narrow_state;
						        std::vector<float> narrow_line(engine::kStringStorage, 0.f);
						        for (size_t i = 0; i < narrow_line.size(); i++) {
							        narrow_line[i] = std::sin(static_cast<float>(i) * 0.61f) * 0.3f;
						        }
						        std::vector<float> wide_line = narrow_line;
						        alignas(16) std::array<float, engine::kMaxBlock> input{};
						        alignas(16) std::array<int32_t, engine::kMaxBlock> narrow{};
						        alignas(16) std::array<int32_t, engine::kMaxBlock> wide{};
						        bool same = true;
						        bool heard = false;
						        for (int block = 0; block < 24; block++) {
							        for (int i = 0; i < n; i++) {
								        input[i] = std::sin(static_cast<float>((block * n) + i) * 0.37f) * 0.2f;
								        narrow[i] = wide[i] = (i * 7919) - (block * 104729);
							        }
							        // Back and forth, so each block glides
							        const engine::StringCoeffs& end = block % 2 == 0 ? to : from;
							        const engine::StringCoeffs& start = block % 2 == 0 ? from : to;
							        float* narrow_ring = narrow_line.data() + engine::kStringFront;
							        float* wide_ring = wide_line.data() + engine::kStringFront;
							        const float a = engine::render_string_narrow(
							            narrow.data(), n, input_on ? input.data() : nullptr, add, end, start,
							            narrow_ring, narrow_state, true);
							        float b = 0.f;
							        const auto wide_loop = [&]<bool kInput, bool kAdd>() {
								        switch (kind) {
								        case engine::Stiffness::NONE:
									        b = engine::render_string_wide<kInput, kAdd, engine::Stiffness::NONE, true>(
									            wide.data(), n, input.data(), end, start, wide_ring, wide_state, true);
									        break;
								        case engine::Stiffness::ONE:
									        b = engine::render_string_wide<kInput, kAdd, engine::Stiffness::ONE, true>(
									            wide.data(), n, input.data(), end, start, wide_ring, wide_state, true);
									        break;
								        case engine::Stiffness::TWO:
									        b = engine::render_string_wide<kInput, kAdd, engine::Stiffness::TWO, true>(
									            wide.data(), n, input.data(), end, start, wide_ring, wide_state, true);
									        break;
								        }
							        };
							        if (input_on) {
								        add ? wide_loop.template operator()<true, true>()
								            : wide_loop.template operator()<true, false>();
							        }
							        else {
								        add ? wide_loop.template operator()<false, true>()
								            : wide_loop.template operator()<false, false>();
							        }
							        same =
							            same && a == b && std::equal(narrow.begin(), narrow.begin() + n, wide.begin());
							        same = same && narrow_state.write == wide_state.write
							               && narrow_state.allpass == wide_state.allpass
							               && narrow_state.allpass2 == wide_state.allpass2;
							        same =
							            same && std::equal(narrow_ring, narrow_ring + engine::kStringLength, wide_ring);
							        heard = heard || a > 0.01f;
						        }
						        expect(same).to_be_true();
						        expect(heard).to_be_true();
					        }
				        }
			        }
		        }
	        });

	    it(
	        "plays a stiff string alike however its blocks are cut", _ {
		        // Each loop works out its last four or eight whole, past the block's end; the allpass's state has to
		        // be where the block ends, not past it (both allpasses', a low string's). Lanes fall differently, so to
		        // a rounding, not the bit
		        for (const float loop : {37.3f, 600.f}) {
			        for (const bool wide : {false, true}) {
				        const engine::StringCoeffs coeffs = engine::string_coeffs(loop, 0.2f, 0.6f, 0.3f);
				        const auto play = [&](std::span<const int> blocks) {
					        engine::StringState state{};
					        std::vector<float> line(engine::kStringStorage, 0.f);
					        alignas(16) std::array<float, engine::kMaxBlock> input{};
					        alignas(16) std::array<int32_t, engine::kMaxBlock> buffer{};
					        std::vector<double> out;
					        for (size_t b = 0; out.size() < 8192; b++) {
						        const int n = blocks[b % blocks.size()];
						        for (int i = 0; i < n; i++) {
							        const auto t = static_cast<int>(out.size()) + i;
							        input[i] = t < 64 ? std::sin(static_cast<float>(t) * 0.37f) * 0.4f : 0.f;
						        }
						        if (wide) {
							        render_stiff<true>(buffer.data(), n, input.data(), coeffs,
							                           line.data() + engine::kStringFront, state, false);
						        }
						        else {
							        render_stiff<false>(buffer.data(), n, input.data(), coeffs,
							                            line.data() + engine::kStringFront, state, false);
						        }
						        for (int i = 0; i < n; i++) {
							        out.push_back(buffer[i] * 0x1p-31);
						        }
					        }
					        out.resize(8192);
					        return out;
				        };
				        constexpr std::array<int, 1> kWhole{128};
				        constexpr std::array<int, 9> kCut{121, 1, 9, 125, 128, 37, 3, 61, 122};
				        const std::vector<double> whole = play(kWhole);
				        const std::vector<double> cut = play(kCut);
				        double worst = 0.;
				        for (size_t i = 0; i < whole.size(); i++) {
					        worst = std::max(worst, std::abs(whole[i] - cut[i]));
				        }
				        expect(peak(whole)).to_be_greater_than(0.01);
				        expect(worst).to_be_less_than(peak(whole) * 1e-5);
			        }
		        }
	        });

	    it(
	        "pulls a stiff string sharp as smoothly as a plain one, however its blocks are cut", _ {
		        // Its stretch from the energy its loop holds: a stiff string's dispersion reshapes its period, and its
		        // peak with it, but not that. Once it's past its strike, block by block, the stretch only falls
		        constexpr std::array<int, 9> kCut{121, 1, 9, 125, 128, 37, 3, 61, 122};
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK}) {
			        for (const double hz : {55., 110., 220.}) {
				        for (const float shape : {0.f, 0.6f, 1.f}) {
					        Voice voice{exciter, Resonator::STRING, hz, 0.12f, shape};
					        voice.setup.exciter_params.colour = 0.3f;
					        float last = 1.f;
					        double worst_rise = 0.;
					        int done = 0;
					        for (int b = 0; done < static_cast<int>(kSampleRate * 0.5); b++) {
						        const int n = kCut[b % kCut.size()];
						        voice.render(n, n, kTypicalGain);
						        done += n;
						        const float now = voice.state.resonator.stretch;
						        if (done > static_cast<int>(kSampleRate * 0.02)) {
							        worst_rise = std::max(worst_rise, static_cast<double>(now - last));
						        }
						        last = now;
					        }
					        // In cents
					        expect(worst_rise * 1731.2).to_be_less_than(0.02);
				        }
			        }
		        }
	        });

	    it(
	        "stops following a string's energy once its stretch has settled under a cent", _ {
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.f};
		        expect(settle(voice, kTypicalGain)).to_be_true();
		        // From then on its energy isn't summed: its stretch and its window stay 0
		        engine::testing::reset_coefficient_cache_stats();
		        bool settled = true;
		        for (int b = 0; b < 200; b++) {
			        voice.render(64, 64, kTypicalGain);
			        settled =
			            settled && voice.state.resonator.stretch == 0.f && voice.state.resonator.string.window == 0;
		        }
		        expect(settled).to_be_true();
		        // And it stays at its pitch, so its coefficients stay cached. The old code also left a stretch under a
		        // cent at pitch
		        expect(engine::testing::coefficient_cache_stats().string_recomputes).to_equal(0u);
	        });

	    it(
	        "follows it again when the string is struck again", _ {
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.f};
		        expect(settle(voice, kTypicalGain)).to_be_true();
		        voice.state.retrigger();
		        expect(stretches_within(voice, kTypicalGain, 10)).to_be_true();
	        });

	    it(
	        "follows a quiet string only while it's being plucked, and a hard one after it", _ {
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.f};
		        // Too quiet to be pulled a cent sharp: once the pluck's over, its energy isn't followed
		        float sharpest = 0.f;
		        for (int b = 0; b < 1000 && voice.state.exciter.position != engine::ExciterState::kOver; b++) {
			        voice.render(64, 64, kQuietGain);
			        sharpest = std::max(sharpest, voice.state.resonator.stretch);
		        }
		        expect(voice.state.exciter.position).to_equal(engine::ExciterState::kOver);
		        expect(sharpest).to_be_less_than(engine::kStretchFloor);
		        voice.render(64, 64, kQuietGain);
		        expect(voice.state.resonator.string.window).to_equal(0u);
		        // Plucked again, harder: it's followed from the pluck
		        voice.state.retrigger();
		        expect(stretches_within(voice, kTypicalGain, 10)).to_be_true();
	        });

	    it(
	        "rings a very stiff string stably, and dies away as its damping asks", _ {
		        for (const double hz :
		             {kSampleRate / engine::kMaxStringPeriod, 55., 220., 1760., kSampleRate / 6.5, kSampleRate / 7.}) {
			        Voice voice{Exciter::STRIKE, Resonator::STRING, hz, 0.f, 1.f};
			        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 2.));
			        expect(std::all_of(out.begin(), out.end(), [](double v) { return std::isfinite(v); })).to_be_true();
			        expect(peak(out)).to_be_less_than(1.);
			        expect(peak(out)).to_be_greater_than(0.001);
		        }
		        const double asked = expected_t60(0.25f);
		        for (const double hz : {220., 1760.}) {
			        Voice voice{Exciter::STRIKE, Resonator::STRING, hz, 0.25f, stiff_shape(0.15f), 0.f};
			        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 0.6));
			        expect(t60(out, 0.1, 0.5)).to_be_between(asked * 0.75, asked * 1.25);
		        }
	        });

	    it(
	        "rings stably at its lowest note", _ {
		        // Undamped, two seconds: round the ring hundreds of times
		        Voice voice{Exciter::STRIKE, Resonator::STRING, kSampleRate / engine::kMaxStringPeriod, 0.f, 0.f};
		        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 2.));
		        expect(std::all_of(out.begin(), out.end(), [](double v) { return std::isfinite(v); })).to_be_true();
		        expect(peak(out)).to_be_less_than(1.);
		        expect(peak(out)).to_be_greater_than(0.01);

		        // At the longest period, lane 0's farthest tap reads the sample just past where the eight-wide loop's
		        // overrun (7, after a block of 8k + 1) has written: only its weight being exactly 0 keeps that out
		        // (state.h's kMaxStringPeriod). The period's clamped there, so a lower note gets the same taps
		        for (const float asked :
		             {static_cast<float>(engine::kMaxStringPeriod), engine::kMaxStringPeriod + 5.3f}) {
			        for (const float damping : {0.f, 0.5f, 1.f}) {
				        for (const float tone : {0.f, 0.5f, 1.f}) {
					        expect(engine::string_coeffs(asked, damping, tone).taps[3]).to_equal(0.f);
				        }
			        }
		        }

		        // The four-wide and eight-wide loops, the period at its longest and just under, in blocks that leave
		        // the eight-wide loop's longest overrun, 7 (n mod 8 of 1), and overruns of 6, 5, 3 and 0: the writes
		        // and taps wrap at both of the ring's ends. The cycle of blocks is 607 samples long, prime to the
		        // ring's length, so each of its ~145 passes starts somewhere new on the ring (not every offset)
		        for (const float period :
		             {static_cast<float>(engine::kMaxStringPeriod), engine::kMaxStringPeriod - 0.5f}) {
			        engine::StringState narrow_state{};
			        engine::StringState wide_state{};
			        std::vector<float> narrow_line(engine::kStringStorage, 0.f);
			        std::vector<float> wide_line(engine::kStringStorage, 0.f);
			        const engine::StringCoeffs coeffs = engine::string_coeffs(period, 0.f, 0.5f);
			        alignas(16) std::array<float, engine::kMaxBlock> input{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> narrow{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> wide{};
			        constexpr std::array<int, 9> kBlocks{121, 1, 9, 125, 128, 37, 3, 61, 122};
			        bool same = true;
			        bool stable = true;
			        int done = 0;
			        for (int block = 0; done < static_cast<int>(kSampleRate * 2.); block++) {
				        const int n = kBlocks[block % kBlocks.size()];
				        for (int i = 0; i < n; i++) {
					        input[i] = done + i < 64 ? std::sin((done + i) * 0.37f) * 0.4f : 0.f;
				        }
				        const float a =
				            engine::render_string_narrow(narrow.data(), n, input.data(), false, coeffs, coeffs,
				                                         narrow_line.data() + engine::kStringFront, narrow_state, true);
				        const float b = engine::render_string_wide<true, false, engine::Stiffness::NONE, false>(
				            wide.data(), n, input.data(), coeffs, coeffs, wide_line.data() + engine::kStringFront,
				            wide_state, true);
				        // (Not their peaks or lines: each overruns the block, to 4 or 8, and the next writes over
				        // that)
				        same = same && std::equal(narrow.begin(), narrow.begin() + n, wide.begin());
				        stable = stable && std::isfinite(a) && a <= 1.f && std::isfinite(b) && b <= 1.f;
				        same = same && narrow_state.write == wide_state.write;
				        stable = stable && narrow_state.write < engine::kStringLength;
				        done += n;
			        }
			        for (const std::vector<float>* line : {&narrow_line, &wide_line}) {
				        stable = stable && std::all_of(line->begin(), line->end(), [](float v) {
					                 return std::isfinite(v) && std::abs(v) <= 1.f;
				                 });
			        }
			        expect(same).to_be_true();
			        expect(stable).to_be_true();
		        }
	        });

	    it(
	        "fits a string's line in exactly two allocator blocks", _ {
		        // The request and the allocator's 4-byte header and footer: two 4096-byte blocks, nothing left over
		        expect(engine::kStringLineRequest + 8).to_equal(size_t{8192});
		        // The line's floats, after up to 12 bytes to bring it to 16-byte alignment
		        expect(engine::kStringStorage * sizeof(float) + 12 <= engine::kStringLineRequest).to_be_true();
		        expect(engine::kStringLineAlign).to_equal(size_t{16});
		        expect(engine::kStringLength % 8).to_equal(size_t{0});
		        // And the ring wraps by compare, from either side of its ends
		        expect(engine::ring_wrap(engine::kStringLength - 1)).to_equal(engine::kStringLength - 1);
		        expect(engine::ring_wrap(engine::kStringLength)).to_equal(0u);
		        expect(engine::ring_wrap((2 * engine::kStringLength) - 1)).to_equal(engine::kStringLength - 1);
		        expect(engine::ring_back(0, 1)).to_equal(engine::kStringLength - 1);
		        expect(engine::ring_back(5, 5)).to_equal(0u);
		        expect(engine::ring_back(5, engine::kStringLength)).to_equal(5u);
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
	        "tunes a bell from a minor-third church bell's modes to a major-third one's", _ {
		        // The minor thirteenth, 3.2, retuned to a major one
		        Voice bell{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> b = bell.render(16384);
		        expect(level_at(b, 220. * 3.2) / level_at(b, 220. * 10. / 3.)).to_be_greater_than(10.);
		        Voice major{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> m = major.render(16384);
		        expect(level_at(m, 220. * 10. / 3.) / level_at(m, 220. * 3.2)).to_be_greater_than(10.);
	        });

	    it(
	        "tunes a drum from a membrane's modes to a timpani's", _ {
		        // Driven by noise, which leaves it at its pitch: a strike or pluck stretches it sharp (kPitchDrop)
		        Voice membrane{Exciter::NOISE, Resonator::DRUM, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> d = membrane.render(16384);
		        // The membrane's steep tilt (damping slope 8: its second mode dies about 6 times as fast as its first)
		        // leaves that mode about 8 times what's between the modes over the window, not 10
		        expect(level_at(d, 220. * 1.594) / level_at(d, 330.)).to_be_greater_than(5.);
		        Voice timpani{Exciter::NOISE, Resonator::DRUM, 220., 0.1f, 1.f, 1.f};
		        const std::vector<double> t = timpani.render(16384);
		        expect(level_at(t, 330.) / level_at(t, 220. * 1.594)).to_be_greater_than(10.);
	        });

	    it(
	        "takes out a bell's modes that have a node where it's struck", _ {
		        Voice off{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        const std::vector<double> o = off.render(16384);
		        Voice middle{Exciter::STRIKE, Resonator::BELL, 220., 0.1f, 0.f, 1.f};
		        middle.setup.exciter_params.shape = 1.f; // position 0.5: the mode at ratio 2 has a node there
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
						        voice.setup.exciter_params.shape = shape;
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
	        "lets a drum's upper modes die away far sooner than its fundamental", _ {
		        // A mode's decay per sample is −log r, and minus_a2 = −r². The timpani's top mode is at 3.29, so its
		        // slope of 1.5 has it die away 4.4 times as fast
		        constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
		        for (const float structure : {0.f, 1.f}) {
			        const engine::ModalCoeffs coeffs =
			            engine::modal_coeffs<false>(Resonator::DRUM, increment, 0.5f, structure, 0.f, 0.f);
			        std::array<float, 8> minus_r2{};
			        Argon<float> low = coeffs.minus_a2[0];
			        Argon<float> high = coeffs.minus_a2[1];
			        low.StoreTo(&minus_r2[0]);
			        high.StoreTo(&minus_r2[4]);
			        const double fundamental = -std::log(-static_cast<double>(minus_r2[0]));
			        const double top = -std::log(-static_cast<double>(minus_r2[7]));
			        expect(top / fundamental).to_be_greater_than(4.);
		        }
	        });

	    it(
	        "lets a church bell's upper modes die away soon, and a major bell's ring on", _ {
		        // Each end's slope: how much faster a mode decays per unit of its ratio above the fundamental, from two
		        // modes' decays (−log r, minus_a2 = −r²). The church bell's fundamental is its second mode, under its
		        // hum
		        constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
		        const auto slope = [&](float structure, size_t fundamental, size_t upper, double ratio) {
			        const engine::ModalCoeffs coeffs =
			            engine::modal_coeffs<false>(Resonator::BELL, increment, 0.5f, structure, 0.f, 0.f);
			        std::array<float, 8> minus_r2{};
			        Argon<float> low = coeffs.minus_a2[0];
			        Argon<float> high = coeffs.minus_a2[1];
			        low.StoreTo(&minus_r2[0]);
			        high.StoreTo(&minus_r2[4]);
			        const double base = -std::log(-static_cast<double>(minus_r2[fundamental]));
			        const double top = -std::log(-static_cast<double>(minus_r2[upper]));
			        return ((top / base) - 1.) / (ratio - 1.);
		        };
		        expect(slope(0.f, 1, 6, 3.2)).to_be_greater_than(1.);
		        expect(slope(1.f, 1, 7, 8.2)).to_be_between(0.25, 0.35);
	        });

	    it(
	        "bends every mode at once, evenly in pitch, to its family's other end", _ {
		        const auto ratios_at = [](Resonator family, float structure) {
			        const std::array<Argon<float>, 2> r = engine::modal_internal::modal_ratios(family, structure);
			        std::array<float, 8> out{};
			        Argon<float> low = r[0];
			        Argon<float> high = r[1];
			        low.StoreTo(&out[0]);
			        high.StoreTo(&out[4]);
			        return out;
		        };
		        bool even = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        const std::array<float, 8> from = ratios_at(family, 0.f);
			        const std::array<float, 8> half = ratios_at(family, 0.5f);
			        const std::array<float, 8> to = ratios_at(family, 1.f);
			        for (size_t m = 0; m < 8; m++) {
				        // Structure 0 is the family's table, as it is
				        even = even && from[m] == engine::modal_internal::family_of(family).ratios[m];
				        // Halfway in structure is halfway in pitch, within a cent
				        const double middle = std::sqrt(static_cast<double>(from[m]) * static_cast<double>(to[m]));
				        even = even && std::abs(1200. * std::log2(static_cast<double>(half[m]) / middle)) < 1.;
			        }
		        }
		        expect(even).to_be_true();
		        // The ends it's bent to: a marimba's 1 : 4 : 10, and a timpani's (1,1) mode at 1.5
		        const std::array<float, 8> marimba = ratios_at(Resonator::BAR, 1.f);
		        expect(static_cast<double>(marimba[1])).to_be_between(3.99, 4.01);
		        expect(static_cast<double>(marimba[2])).to_be_between(9.9, 10.1);
		        const std::array<float, 8> timpani = ratios_at(Resonator::DRUM, 1.f);
		        expect(static_cast<double>(timpani[0])).to_equal(1.);
		        expect(static_cast<double>(timpani[1])).to_be_between(1.499, 1.501);
		        // And they never pass each other
		        bool ordered = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (int32_t step = 0; step <= 20; step++) {
				        const std::array<float, 8> r = ratios_at(family, static_cast<float>(step) / 20.f);
				        for (size_t m = 1; m < 8; m++) {
					        ordered = ordered && r[m] > r[m - 1];
				        }
			        }
		        }
		        expect(ordered).to_be_true();
	        });

	    it(
	        "lets every mode die away at every structure", _ {
		        // a2 = r², under 1 for a mode that decays (0 for one too high to hear)
		        constexpr auto increment = static_cast<uint32_t>(110. / 44100. * 4294967296.);
		        bool decays = true;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const float damping : {1e-12f, 0.5f, 1.f}) {
				        for (int32_t step = 0; step <= 20; step++) {
					        const engine::ModalCoeffs coeffs = engine::modal_coeffs<false>(
					            family, increment, damping, static_cast<float>(step) / 20.f, 0.f, 0.f);
					        std::array<float, 8> minus_r2{};
					        Argon<float> low = coeffs.minus_a2[0];
					        Argon<float> high = coeffs.minus_a2[1];
					        low.StoreTo(&minus_r2[0]);
					        high.StoreTo(&minus_r2[4]);
					        for (const float m : minus_r2) {
						        decays = decays && m > -1.f && m <= 0.f;
					        }
				        }
			        }
		        }
		        expect(decays).to_be_true();
	        });

	    it(
	        "strikes its modes at about the level of its exciter, as the string is", _ {
		        // A gain small enough that nothing clips: a full-scale waveform at it would peak at it
		        constexpr float gain = 0x1p22f;
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const Exciter exciter : {Exciter::PLUCK, Exciter::STRIKE, Exciter::NOISE}) {
				        for (const double hz : {110., 440.}) {
					        Voice voice{exciter, family, hz, 0.5f, 0.f};
					        const double loudest = peak(voice.render(44100, 128, gain)) / (gain * 0x1p-31);
					        expect(loudest).to_be_between(0.02, 3.);
				        }
			        }
		        }
	        });

	    it(
	        "stretches a struck drum sharp as it's struck and lets it sag back to its pitch as it dies away", _ {
		        const uint32_t base = increment_of(220.);
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK}) {
			        Voice voice{exciter, Resonator::DRUM, 220., 0.3f, 0.f};
			        std::vector<uint32_t> used; // each block's, read as the next starts
			        voice.render(44100, 128, kTypicalGain, false, [&](Voice& v, int done) {
				        if (done > 0) {
					        used.push_back(v.state.coefficients.payload.modal.increment);
				        }
			        });
			        // Its energy is measured as each block ends, so it's sharpest a block or two after the strike. How
			        // far depends on how much went in: a strike at timbre 0 is the reference (kPitchDrop), a pluck at
			        // this pitch puts in less
			        const auto sharpest = std::max_element(used.begin(), used.begin() + 4);
			        expect(static_cast<double>(*sharpest) / base)
			            .to_be_greater_than(exciter == Exciter::STRIKE ? 1.05 : 1.01);
			        expect(static_cast<double>(used.back()) / base).to_be_less_than(1.001);
			        bool sagging = true; // never back up once it's at its sharpest
			        for (auto b = static_cast<size_t>(sharpest - used.begin()) + 1; b < used.size(); b++) {
				        sagging = sagging && used[b] <= used[b - 1];
			        }
			        expect(sagging).to_be_true();
		        }
	        });

	    it(
	        "lets a struck drum's pitch fall smoothly once it's struck, not hold and then drop", _ {
		        // Every block after the strike or pluck is over, while it's more than a cent sharp: lower than the one
		        // before
		        const std::array<std::pair<Exciter, float>, 3> hits{
		            {{Exciter::STRIKE, 0.f}, {Exciter::STRIKE, 1.f}, {Exciter::PLUCK, 0.f}}};
		        for (const auto [exciter, hardness] : hits) {
			        Voice voice{exciter, Resonator::DRUM, 130.81, 0.3f, 0.f, hardness};
			        std::vector<float> stretches; // each block's, once the hit's over
			        voice.render(22016, 128, kTypicalGain, false, [&](Voice& v, int done) {
				        if (done > 0 && v.state.exciter.position == engine::ExciterState::kOver) {
					        stretches.push_back(v.state.resonator.stretch);
				        }
			        });
			        bool falling = true;
			        for (size_t b = 1; b < stretches.size(); b++) {
				        if (stretches[b - 1] >= 0.000578f) {
					        falling = falling && stretches[b] < stretches[b - 1];
				        }
			        }
			        expect(falling).to_be_true();
			        expect(stretches.size()).to_be_greater_than(100u);
		        }
	        });

	    it(
	        "bends a drum further the more it's struck with, however it gets there", _ {
		        // Its sharpest over the strike's first blocks
		        const auto sharpest = [](float hardness, float gain, double hz) {
			        Voice voice{Exciter::STRIKE, Resonator::DRUM, hz, 0.3f, 0.f, hardness};
			        float most = 0.f;
			        voice.render(128 * 8, 128, gain, false,
			                     [&](Voice& v, int) { most = std::max(most, v.state.resonator.stretch); });
			        return static_cast<double>(most);
		        };
		        // Louder (osc volume, say) or harder (velocity to hardness): each bends it further
		        expect(sharpest(0.f, kTypicalGain * 2.f, 130.81))
		            .to_be_greater_than(1.3 * sharpest(0.f, kTypicalGain, 130.81));
		        expect(sharpest(1.f, kTypicalGain, 130.81))
		            .to_be_greater_than(1.3 * sharpest(-1.f, kTypicalGain, 130.81));
		        // But never past twice its depth, however hard
		        expect(sharpest(1.f, kTypicalGain * 64.f, 130.81)).to_be_less_than(2.0001 * 0.12);
		        // And the same strike bends it about as far whatever the note
		        const double low = sharpest(0.f, kTypicalGain, 65.41);
		        const double high = sharpest(0.f, kTypicalGain, 261.63);
		        expect(high / low).to_be_between(0.7, 1.4);
	        });

	    it(
	        "keeps a bar, a bell and a noise-driven drum at their pitch", _ {
		        const std::array<std::pair<Exciter, Resonator>, 3> sounds{{{Exciter::STRIKE, Resonator::BAR},
		                                                                   {Exciter::STRIKE, Resonator::BELL},
		                                                                   {Exciter::NOISE, Resonator::DRUM}}};
		        for (const auto [exciter, family] : sounds) {
			        Voice voice{exciter, family, 220., 0.3f, 0.f};
			        std::vector<uint32_t> used; // each block's, read as the next starts
			        voice.render(8192, 128, 0x1p22f, false, [&](Voice& v, int done) {
				        if (done > 0) {
					        used.push_back(v.state.coefficients.payload.modal.increment);
				        }
			        });
			        expect(std::all_of(used.begin(), used.end(), [&](uint32_t i) {
				        return i == used.front();
			        })).to_be_true();
		        }
	        });

	    it(
	        "strikes its modes louder the harder it strikes, as it does the string", _ {
		        constexpr float gain = 0x1p22f; // small enough that nothing clips
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const double hz : {55., 220., 880.}) {
				        Voice soft{Exciter::STRIKE, family, hz, 0.5f, 0.f, -1.f};
				        Voice hard{Exciter::STRIKE, family, hz, 0.5f, 0.f, 1.f};
				        const double soft_peak = peak(soft.render(44100, 128, gain));
				        const double hard_peak = peak(hard.render(44100, 128, gain));
				        expect(hard_peak / soft_peak).to_be_greater_than(2.);
			        }
		        }
	        });

	    it(
	        "soft-clips an exciter's output to its ceiling, hardly touching what's well under it", _ {
		        constexpr float ceiling = 0.5f;
		        alignas(16) std::array<float, 64> x{};
		        for (size_t i = 0; i < x.size(); i++) {
			        x[i] = (static_cast<float>(i) - 32.f) * (4.f * ceiling / 32.f); // −4 to +4 times the ceiling
		        }
		        std::array<float, 64> y = x;
		        engine::saturate(y.data(), static_cast<int32_t>(y.size()), ceiling);
		        for (size_t i = 0; i < x.size(); i++) {
			        expect(std::abs(static_cast<double>(y[i]))).to_be_less_than(ceiling * 1.0001);
			        if (std::abs(x[i]) <= 0.3f * ceiling) {
				        expect(std::abs(static_cast<double>(y[i] - x[i]))).to_be_less_than(0.01 * ceiling);
			        }
			        if (i > 0) {
				        expect(static_cast<double>(y[i])).to_be_greater_than(static_cast<double>(y[i - 1]) - 1e-7);
			        }
		        }
	        });

	    it(
	        "saturates a hard strike so a string peaks at about its exciter's gain, not twice it", _ {
		        constexpr float gain = 0x1p22f;
		        for (const double hz : {65.41, 261.63, 1046.5}) {
			        Voice voice{Exciter::STRIKE, Resonator::STRING, hz, 0.5f, 0.f, 1.f};
			        const double loudest = peak(voice.render(22050, 128, gain)) / (gain * 0x1p-31);
			        if constexpr (engine::kSaturateExciters) {
				        expect(loudest).to_be_less_than(engine::kExciterCeiling * 1.05);
			        }
			        else {
				        expect(loudest).to_be_greater_than(1.5);
			        }
		        }
	        });

	    it(
	        "works out the same mode weights when only they're redone as when everything is", _ {
		        constexpr auto increment = static_cast<uint32_t>(220. / 44100. * 4294967296.);
		        for (const Resonator family : {Resonator::BAR, Resonator::BELL, Resonator::DRUM}) {
			        for (const float position : {0.f, 0.2f, 0.5f}) {
				        const engine::ModalCoeffs all =
				            engine::modal_coeffs<true>(family, increment, 0.5f, 0.5f, position, 4.f);
				        const std::array<Argon<float>, 2> weights =
				            engine::modal_internal::modal_input_coeffs(family, increment, 0.5f, position, 4.f);
				        for (size_t h = 0; h < 2; h++) {
					        std::array<float, 4> expected{};
					        std::array<float, 4> got{};
					        Argon<float> a = all.b[h];
					        Argon<float> b = weights[h];
					        a.StoreTo(expected.data());
					        b.StoreTo(got.data());
					        for (size_t i = 0; i < 4; i++) {
						        expect(got[i]).to_equal(expected[i]);
					        }
				        }
			        }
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
	        "keeps noise, dust and pluck output continuous across block sizes", _ {
		        const std::array<engine::ExciterCoeffs, 3> exciters{{
		            {.type = Exciter::NOISE,
		             .length = 0,
		             .step = 0.f,
		             .threshold = 0xFFFFFFFFu,
		             .pole = 0.73f,
		             .level = 1.f},
		            {.type = Exciter::NOISE,
		             .length = 0,
		             .step = 0.f,
		             .threshold = 0x60000000u,
		             .pole = 0.73f,
		             .level = 1.f},
		            {.type = Exciter::PLUCK,
		             .length = 4096,
		             .step = 1.f / 4096.f,
		             .threshold = 0xFFFFFFFFu,
		             .pole = 0.73f,
		             .level = 1.f},
		        }};
		        constexpr int kSamples = 1024;
		        bool same = true;
		        for (const auto& exciter : exciters) {
			        const ExciterRender reference = render_exciter_blocks(exciter, kSamples, 128);
			        for (const int block : {4, 8, 32, 36, 37, 125, 128}) {
				        const ExciterRender rendered = render_exciter_blocks(exciter, kSamples, block);
				        same = same && rendered.state.noise == reference.state.noise;
				        same = same && rendered.state.noise_index == reference.state.noise_index;
				        same = same && rendered.state.position == reference.state.position;
				        same = same && std::abs(rendered.state.lowpass - reference.state.lowpass) < 1e-6f;
				        for (int i = 0; i < kSamples; i++) {
					        same = same && std::abs(rendered.output[i] - reference.output[i]) < 1e-6f;
				        }
				        for (int i = 0; i < 128; i++) {
					        same = same && std::abs(rendered.next[i] - reference.next[i]) < 1e-6f;
				        }
			        }
		        }
		        Voice voice{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f};
		        engine::Scratch scratch{};
		        scratch.excitation.fill(123.f);
		        alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
		        engine::render_part(
		            {&voice.setup, nullptr},
		            std::span{reinterpret_cast<deluge::dsp::q31*>(output.data()), static_cast<size_t>(37)},
		            engine::Output::REPLACE, scratch);
		        for (int i = 37; i < 40; i++) {
			        same = same && scratch.excitation[i] == 0.f;
		        }
		        expect(same).to_be_true();
	        });

	    it(
	        "does not consume a strike for a string without storage and preserves mix mode", _ {
		        Voice missing{Exciter::STRIKE, Resonator::STRING, 220., 0.1f, 0.f};
		        missing.setup.line = nullptr;
		        const auto noise = missing.state.exciter.noise;
		        alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
		        output.fill(1234);
		        auto out = std::span{reinterpret_cast<deluge::dsp::q31*>(output.data()), static_cast<size_t>(128)};
		        engine::Scratch scratch{};
		        engine::render_part({&missing.setup, nullptr}, out, engine::Output::ADD, scratch);
		        bool untouched = missing.state.exciter.position == 0 && missing.state.exciter.noise == noise;
		        untouched = untouched && std::all_of(output.begin(), output.begin() + 128, [](int32_t sample) {
			                    return sample == 1234;
		                    });
		        output.fill(1234);
		        engine::render_part({&missing.setup, nullptr}, out, engine::Output::REPLACE, scratch);
		        untouched = untouched && missing.state.exciter.position == 0;
		        untouched = untouched && std::all_of(output.begin(), output.begin() + 128, [](int32_t sample) {
			                    return sample == 0;
		                    });
		        expect(untouched).to_be_true();
	        });

	    it(
	        "cached coefficient renders match forced recomputation after bends and renewed excitation", _ {
		        Voice stringCached{Exciter::STRIKE, Resonator::STRING, 220., 0.1f, 0.f};
		        stringCached.setup.exciter_params.shape = 0.5f;
		        Voice stringRecomputed{stringCached};
		        const auto bend = [](Voice& voice, int done) {
			        if (done >= 512) {
				        voice.setup.increment = increment_of(110.);
			        }
		        };
		        const auto stringOutput = stringCached.render(2048, 32, 0x1p30f, false, bend);
		        const auto stringReference = stringRecomputed.render(2048, 32, 0x1p30f, true, bend);
		        bool same = stringOutput == stringReference && same_rendered_state(stringCached, stringRecomputed);

		        Voice modalCached{Exciter::STRIKE, Resonator::BAR, 220., 0.2f, 0.4f};
		        Voice modalRecomputed{modalCached};
		        const auto familyAndRenewal = [](Voice& voice, int done) {
			        if (done >= 128 && done < 256) {
				        voice.state.exciter.position = engine::ExciterState::kOver;
			        }
			        if (done == 256) {
				        voice.setup.resonator = Resonator::BELL;
				        voice.setup.increment = increment_of(180.);
				        voice.setup.resonator_params.colour = 0.6f;
				        voice.setup.resonator_params.shape = 0.8f;
			        }
			        if (done == 512) {
				        voice.state.exciter.position = 0;
			        }
		        };
		        const auto modalOutput = modalCached.render(1024, 32, 0x1p30f, false, familyAndRenewal);
		        const auto modalReference = modalRecomputed.render(1024, 32, 0x1p30f, true, familyAndRenewal);
		        same = same && modalOutput == modalReference && same_rendered_state(modalCached, modalRecomputed);

		        Voice inputCached{Exciter::NOISE, Resonator::BAR, 220., 0.2f, 0.4f};
		        Voice inputRecomputed{inputCached};
		        const auto inputChanges = [](Voice& voice, int done) {
			        if (done == 128) {
				        voice.setup.exciter_params.shape = 0.6f;
			        }
			        if (done == 256) {
				        voice.setup.exciter_params.colour = 0.5f;
			        }
		        };
		        const auto inputOutput = inputCached.render(512, 32, 0x1p30f, false, inputChanges);
		        const auto inputReference = inputRecomputed.render(512, 32, 0x1p30f, true, inputChanges);
		        same = same && inputOutput == inputReference && same_rendered_state(inputCached, inputRecomputed);
		        expect(same).to_be_true();
	        });

	    it(
	        "reuses static coefficients and skips modal input setup on tails", _ {
		        engine::testing::reset_coefficient_cache_stats();
		        Voice string{Exciter::NOISE, Resonator::STRING, 220., 0.1f, 0.f};
		        string.render(256, 32);
		        auto stats = engine::testing::coefficient_cache_stats();
		        bool same = stats.string_recomputes == 1 && stats.string_hits == 7;

		        engine::testing::reset_coefficient_cache_stats();
		        Voice modal{Exciter::NOISE, Resonator::BAR, 220., 0.1f, 0.5f};
		        modal.render(256, 32);
		        stats = engine::testing::coefficient_cache_stats();
		        same = same && stats.modal_recurrence_recomputes == 1 && stats.modal_recurrence_hits == 7
		               && stats.modal_weight_recomputes == 1 && stats.modal_weight_hits == 7
		               && stats.modal_ratio_recomputes == 1;

		        Voice tail{Exciter::STRIKE, Resonator::BAR, 220., 0.1f, 0.5f};
		        tail.render(128, 128);
		        tail.state.exciter.position = engine::ExciterState::kOver;
		        engine::testing::reset_coefficient_cache_stats();
		        tail.render(256, 32);
		        stats = engine::testing::coefficient_cache_stats();
		        same = same && stats.modal_weight_recomputes == 0 && stats.modal_weight_hits == 0;
		        expect(same).to_be_true();
	        });

	    it(
	        "invalidates exact string, modal recurrence and modal input keys independently", _ {
		        engine::testing::reset_coefficient_cache_stats();
		        Voice string{Exciter::NOISE, Resonator::STRING, 220., 0.1f, 0.f};
		        string.render(96, 32);
		        string.setup.resonator_params.colour = 0.4f;
		        string.render(32, 32);
		        string.setup.resonator_params.shape = 0.7f;
		        string.render(32, 32);
		        string.setup.increment = increment_of(110.);
		        string.render(32, 32);
		        auto stats = engine::testing::coefficient_cache_stats();
		        bool same = stats.string_recomputes == 4 && stats.string_hits == 2;

		        engine::testing::reset_coefficient_cache_stats();
		        Voice modal{Exciter::NOISE, Resonator::BAR, 220., 0.1f, 0.5f};
		        modal.render(32, 32);
		        modal.setup.exciter_params.shape = 0.6f;
		        modal.render(32, 32);
		        modal.setup.exciter_params.colour = 0.5f;
		        modal.render(32, 32);
		        modal.setup.resonator_params.colour = 0.4f;
		        modal.render(32, 32);
		        modal.setup.resonator_params.shape = 0.7f;
		        modal.render(32, 32);
		        modal.setup.increment = increment_of(330.);
		        modal.render(32, 32);
		        modal.setup.resonator = Resonator::BELL;
		        modal.render(32, 32);
		        stats = engine::testing::coefficient_cache_stats();
		        // The ratios only for the first block, the structure and the family: not the damping or the pitch
		        same = same && stats.modal_recurrence_recomputes == 5 && stats.modal_recurrence_hits == 2
		               && stats.modal_weight_recomputes == 7 && stats.modal_ratio_recomputes == 3;
		        expect(same).to_be_true();
	        });

	    it(
	        "prints relative host cache timings when requested", _ {
		        if (std::getenv("DELUGE_PHYSICAL_BENCH") == nullptr) {
			        return;
		        }
		        // PhysicalVoiceMemory::Part on the 32-bit firmware: the two sources, two line pointers, two line
		        // allocations, its own allocation and two bools, rounded up to 16
		        constexpr size_t kPartStateBytes32 =
		            ((2 * sizeof(engine::SourceState) + 2 * 4 + 2 * 4 + 4 + 2 + 15) / 16) * 16;
		        constexpr size_t kTwoStringVoiceBytes32 =
		            kPartStateBytes32 + 15 + (2 * engine::kStringStorage * sizeof(float));
		        std::printf("physical-cache-size source=%zu cache=%zu part32=%zu two-string-voice32=%zu voices16=%zu\n",
		                    sizeof(engine::SourceState), sizeof(engine::CoefficientCache), kPartStateBytes32,
		                    kTwoStringVoiceBytes32, 16 * kTwoStringVoiceBytes32);

		        constexpr std::array<int, 4> kBlocks{16, 32, 64, 128};
		        for (const Resonator resonator : {Resonator::STRING, Resonator::BAR}) {
			        const char* family = resonator == Resonator::STRING ? "string" : "modal";
			        for (const int block : kBlocks) {
				        for (const bool modulated : {false, true}) {
					        Voice onsetCached{Exciter::NOISE, resonator, 220., 0.1f, 0.5f};
					        Voice onsetForced{onsetCached};
					        const RenderTiming onsetHit = measure_onset(onsetCached, block, false, modulated);
					        const RenderTiming onsetMiss = measure_onset(onsetForced, block, true, modulated);

					        Voice steadyCached{Exciter::NOISE, resonator, 220., 0.1f, 0.5f};
					        engine::Scratch scratch{};
					        alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
					        for (int warm = 0; warm < 16; warm++) {
						        set_bench_controls(steadyCached, warm, modulated);
						        render_timed(steadyCached, scratch, output, block, false);
					        }
					        Voice steadyForced{steadyCached};
					        const RenderTiming steadyHit = measure_steady(steadyCached, block, false, modulated);
					        const RenderTiming steadyMiss = measure_steady(steadyForced, block, true, modulated);
					        std::printf("physical-cache %s block=%d controls=%s onset_ns/sample=%.1f/%.1f "
					                    "onset_worst_ns=%.0f/%.0f "
					                    "steady_ns/sample=%.1f/%.1f steady_worst_ns=%.0f/%.0f\n",
					                    family, block, modulated ? "modulated" : "static",
					                    onsetHit.nanosecondsPerSample, onsetMiss.nanosecondsPerSample,
					                    onsetHit.worstBlockNanoseconds, onsetMiss.worstBlockNanoseconds,
					                    steadyHit.nanosecondsPerSample, steadyMiss.nanosecondsPerSample,
					                    steadyHit.worstBlockNanoseconds, steadyMiss.worstBlockNanoseconds);
				        }
			        }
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
			        // Fully damped, three of its T60s: long gone, a bell's hum, which rings on longest, too
			        voice.render(static_cast<int>(kSampleRate * 3. * expected_t60(1.f)));
			        expect(voice.state.resonator.quiet).to_be_true();
			        expect(peak(voice.render(1024))).to_equal(0.);
			        voice.state.retrigger();
			        expect(peak(voice.render(1024))).to_be_greater_than(0.01);
		        }
	        });

	    it(
	        "combs a string's excitation, history and all, from a line full of junk", _ {
		        // The cleared history crosses the ring's end, then the history itself does, between the impulse and
		        // its echo
		        constexpr uint32_t kDelay = 100;
		        // The comb's output over eight blocks from @p start, on a line filled with @p fill. The line is
		        // attached as the firmware attaches one: clean 0, the comb unprimed
		        const auto comb = [](uint32_t start, float fill) {
			        engine::StringState state{};
			        state.clean = 0;
			        std::vector<float> storage(engine::kStringStorage, fill);
			        float* line = storage.data() + engine::kStringFront;
			        state.write = start;
			        std::vector<float> got;
			        alignas(16) std::array<float, engine::kMaxBlock> block{};
			        for (int b = 0; b < 8; b++) { // blocks of 37: the impulse's echo lands two blocks on
				        std::fill(block.begin(), block.end(), 0.f);
				        if (b == 0) {
					        block[5] = 1.f;
				        }
				        engine::comb_excitation(block.data(), 37, kDelay, 0.70710678f, line, state);
				        got.insert(got.end(), block.begin(), block.begin() + 37);
				        state.write = engine::ring_wrap(state.write + 37); // as a string loop moves it on
			        }
			        return got;
		        };
		        for (const uint32_t start : {static_cast<uint32_t>(engine::kStringLength - 300),
		                                     static_cast<uint32_t>(engine::kStringLength - engine::kCombOffset - 50)}) {
			        const std::vector<float> got = comb(start, 123.f); // junk: an old note's samples
			        // A zeroed line gives the same, to the bit
			        expect(comb(start, 0.f) == got).to_be_true();
			        double worst = 0.;
			        for (size_t i = 0; i < got.size(); i++) {
				        const double want = i == 5 ? 0.70710678 : i == 5 + kDelay ? -0.70710678 : 0.;
				        worst = std::max(worst, std::abs(got[i] - want));
			        }
			        expect(worst).to_be_less_than(1e-6);
		        }
	        });

	    it(
	        "never lets a string hear an old note in a reused line", _ {
		        // Its pitch dropping as it starts, so its taps reach further back each block than it's yet written,
		        // round the ring's end too: from 3, the first block's taps read the copies before the ring's start.
		        // And to its lowest note, where the taps reach within 6 of the ring, past the eight-wide loop's overrun
		        for (const double top : {1500., engine::kMaxStringPeriod + 100.}) {
			        for (const int block : {128, 37}) {
				        for (const uint32_t start : {0u, 3u, static_cast<uint32_t>(engine::kStringLength - 50)}) {
					        const auto [same, loudest] = reused_line_unheard(0.f, top, block, start);
					        expect(same).to_be_true();
					        expect(loudest).to_be_greater_than(0.01);
				        }
			        }
		        }
		        // Slowly, a couple of samples a block, so its taps glide from block to block onto each whole in turn
		        for (const int block : {128, 37}) {
			        const auto [same, loudest] = reused_line_unheard(0.f, 1500., block, 3u, 560);
			        expect(same).to_be_true();
			        expect(loudest).to_be_greater_than(0.01);
		        }
	        });

	    it(
	        "never lets a string's comb hear an old note in a reused line", _ {
		        // As above, struck in the middle: the comb's history is kept kCombOffset ahead of where the string
		        // writes, in what it hasn't written. Dropping to a period it has room for, and past it, where the comb
		        // stops; its history's window across the ring's end too
		        for (const double top : {1200., 1500.}) {
			        for (const int block : {128, 37}) {
				        for (const uint32_t start :
				             {0u, static_cast<uint32_t>(engine::kStringLength - engine::kCombOffset - 60)}) {
					        const auto [same, loudest] = reused_line_unheard(1.f, top, block, start);
					        expect(same).to_be_true();
					        expect(loudest).to_be_greater_than(0.01);
				        }
			        }
		        }
	        });

	    it(
	        "clears a reused line once as its taps reach further, and keeps count of how far back it's clean", _ {
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.f};
		        std::ranges::fill(voice.line, 123.f); // an old note's
		        expect(voice.state.resonator.string.clean).to_equal(0u);
		        float* const line = voice.line.data() + engine::kStringFront;
		        // The ring sample @p back behind where the string writes next
		        const auto at = [&](uint32_t back) -> float& {
			        return line[engine::ring_back(voice.state.resonator.string.write, back)];
		        };

		        // Its first block clears out to its reach, a period + 3 back, as it starts; its samples move that on
		        voice.render(37, 37);
		        const uint32_t reach = voice.state.coefficients.payload.string.coeffs.period + 3;
		        expect(voice.state.resonator.string.clean).to_equal(reach + 37);
		        expect(at(reach + 37)).to_equal(0.f);
		        expect(at(reach + 38)).to_equal(123.f);

		        // The next, at the same period, clears nothing: not even what it cleared but hasn't written yet
		        at(reach) = 7.f;
		        voice.render(37, 37);
		        expect(at(reach + 37)).to_equal(7.f);
		        expect(voice.state.resonator.string.clean).to_equal(reach + 74);

		        // Reaching further, only what's past what's clean
		        engine::clear_unwritten(line, voice.state.resonator.string, reach + 100);
		        expect(at(reach + 37)).to_equal(7.f);
		        expect(at(reach + 74)).to_equal(0.f);
		        expect(at(reach + 75)).to_equal(0.f);
		        expect(at(reach + 100)).to_equal(0.f);
		        expect(at(reach + 101)).to_equal(123.f);
		        expect(voice.state.resonator.string.clean).to_equal(reach + 100);

		        // Clean all round once it's written all the way round; a note on leaves that, the line ringing on
		        voice.render(static_cast<int>(engine::kStringLength), 128);
		        expect(voice.state.resonator.string.clean).to_equal(static_cast<uint32_t>(engine::kStringLength));
		        voice.state.retrigger();
		        voice.render(1000, 128);
		        expect(voice.state.resonator.string.clean).to_equal(static_cast<uint32_t>(engine::kStringLength));
	        });

	    it(
	        "takes the even harmonics out of a string plucked in the middle", _ {
		        // 220.5 Hz: a period of exactly 200 samples, so the comb's delay is 100
		        Voice off{Exciter::STRIKE, Resonator::STRING, 220.5, 0.3f, 0.f, 1.f};
		        const std::vector<double> o = off.render(16384);
		        Voice middle{Exciter::STRIKE, Resonator::STRING, 220.5, 0.3f, 0.f, 1.f};
		        middle.setup.exciter_params.shape = 1.f;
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
					        Voice off{exciter, Resonator::STRING, hz, 0.3f, 0.f, 1.f};
					        const std::vector<double> o = off.render(32768, block);
					        Voice middle{exciter, Resonator::STRING, hz, 0.3f, 0.f, 1.f};
					        middle.setup.exciter_params.shape = 1.f;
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
		        const engine::StringCoeffs past = engine::string_coeffs(engine::kCombMaxPeriod + 1.f, 0.f, 1.f);
		        expect(engine::comb_delay(0.5f, past)).to_equal(0u);
		        const engine::StringCoeffs edge =
		            engine::string_coeffs(static_cast<float>(engine::kCombMaxPeriod), 0.f, 1.f);
		        expect(engine::comb_delay(0.5f, edge)).to_equal(engine::kCombMaxPeriod / 2);
		        expect(engine::kCombMaxPeriod / 2 <= engine::kCombMaxDelay).to_be_true();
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
		        for (const int block : {128, 125, 37}) {
			        Voice a{Exciter::NOISE, Resonator::STRING, 36., 0.05f, 0.f};
			        Voice b{Exciter::NOISE, Resonator::STRING, 36., 0.05f, 0.f};
			        for (Voice* voice : {&a, &b}) {
				        voice->setup.exciter_params.shape = 1.f;
				        voice->render(block * 40, block);
			        }
			        // Every sample the comb wrote that the string hasn't yet, ring copies and all: up to its last
			        // block's end, rounded up to 4, kCombOffset ahead
			        const uint32_t write = b.state.resonator.string.write;
			        const auto kept = static_cast<uint32_t>(engine::kCombOffset + ((block + 3) & ~3) - block);
			        for (size_t i = 0; i < engine::kStringStorage; i++) {
				        const uint32_t slot = engine::ring_back(engine::ring_wrap(i), engine::kStringFront);
				        if (engine::ring_back(slot, write) < kept) {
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
				        Voice off{exciter, Resonator::STRING, 220.5, 0.5f, 0.f, timbre};
				        const double reference = rms(off.render(8192));
				        for (const float shape : {0.02f, 0.1f, 0.5f, 1.f}) {
					        Voice voice{exciter, Resonator::STRING, 220.5, 0.5f, 0.f, timbre};
					        voice.setup.exciter_params.shape = shape;
					        expect(rms(voice.render(8192)) / reference).to_be_between(0.5, 2.);
				        }
			        }
		        }
	        });

	    it(
	        "strikes or plucks a ringing string along its length as it would a silent one", _ {
		        // A quiet string's linear (loud, it's pulled sharp): struck again while ringing, it plays what it would
		        // have rung on with, plus what the same strike plays on a silent line, but for rounding. Unless the
		        // comb reads the old note's samples, which fill the line where its history's to go, as the strike's:
		        // before it, it's silence
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK}) {
			        Voice ringing{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.f, 1.f};
			        ringing.setup.exciter_params.shape = 1.f; // combed, so its own history's in the line too
			        ringing.render(8192, 128, kQuietGain);
			        Voice rung{ringing};
			        Voice struck{ringing};
			        Voice fresh{exciter, Resonator::STRING, 220., 0.1f, 0.f, 1.f};
			        for (Voice* voice : {&struck, &fresh}) {
				        voice->setup.exciter = exciter;
				        voice->setup.exciter_params.shape = 1.f;
			        }
			        struck.state.retrigger();
			        struck.state.exciter = fresh.state.exciter;
			        const std::vector<double> l = rung.render(4096, 128, 0.f);
			        const std::vector<double> s = struck.render(4096, 128, kQuietGain);
			        const std::vector<double> f = fresh.render(4096, 128, kQuietGain);
			        double worst = 0.;
			        for (size_t i = 0; i < f.size(); i++) {
				        worst = std::max(worst, std::abs(s[i] - l[i] - f[i]));
			        }
			        expect(peak(f)).to_be_greater_than(1e-4);
			        expect(worst).to_be_less_than(1e-8); // rounding: a few 1e-10
		        }
	        });

	    it(
	        "changes position mid-pluck without reading history it never wrote", _ {
		        // As above, with the position moved from near the end to the middle 32 samples in, while the pluck or
		        // noise is still coming in: the comb's delay grows from 28 to 100, reaching further back than it did,
		        // past the excitation's start into the silence before it, never the old note
		        for (const Exciter exciter : {Exciter::PLUCK, Exciter::NOISE}) {
			        Voice ringing{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.f, 1.f};
			        ringing.render(8192, 128, kQuietGain);
			        Voice rung{ringing};
			        Voice struck{ringing};
			        // A pluck two periods long; noise at its densest
			        Voice fresh{exciter, Resonator::STRING, 220., 0.1f, 0.f, exciter == Exciter::PLUCK ? -1.f : 1.f};
			        for (Voice* voice : {&struck, &fresh}) {
				        voice->setup.exciter = exciter;
				        voice->setup.exciter_params = fresh.setup.exciter_params;
				        voice->setup.exciter_params.shape = 0.2f;
			        }
			        struck.state.retrigger();
			        struck.state.exciter = fresh.state.exciter;
			        std::vector<double> l = rung.render(32, 32, 0.f);
			        std::vector<double> s = struck.render(32, 32, kQuietGain / 4);
			        std::vector<double> f = fresh.render(32, 32, kQuietGain / 4);
			        for (Voice* voice : {&struck, &fresh}) {
				        voice->setup.exciter_params.shape = 1.f;
			        }
			        std::ranges::copy(rung.render(2048, 128, 0.f), std::back_inserter(l));
			        std::ranges::copy(struck.render(2048, 128, kQuietGain / 4), std::back_inserter(s));
			        std::ranges::copy(fresh.render(2048, 128, kQuietGain / 4), std::back_inserter(f));
			        double worst = 0.;
			        for (size_t i = 0; i < f.size(); i++) {
				        worst = std::max(worst, std::abs(s[i] - l[i] - f[i]));
			        }
			        expect(peak(f)).to_be_greater_than(1e-4);
			        expect(peak(s)).to_be_less_than(1.);
			        expect(worst).to_be_less_than(1e-8); // rounding: a few 1e-10
		        }
	        });

	    it(
	        "carries a string on ringing with its exciter's gain at 0", _ {
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 220., 0.1f, 0.f};
		        voice.render(4096);
		        const double ringing = rms(voice.render(4096, 128, 0.f));
		        expect(ringing).to_be_greater_than(0.01);
	        });
    });

CPPSPEC_SPEC(physical)
