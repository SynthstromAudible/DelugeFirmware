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
/// @brief The physical engine's string (src/dsp/fixed/osc/physical): tuned and decaying as asked, its overtones
/// stretched, gliding, combed where it's struck, and deaf to whatever a reused line held before.

#include "cppspec.hpp"
#include "physical_support.h"
#include <iterator>
#include <utility>

namespace {

using namespace physical_spec_support;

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

/// How far, in cents, @p x's fundamental is from @p hz
double cents_off(std::span<const double> x, double hz) {
	return 1200. * std::log2(partial_hz(x, hz, 40., 40.) / hz);
}

/// A string's eight-wide loop, excited by @p input, written over @p out: the loop itself adds, so @p out is cleared
/// first, as far as the loop writes
float wide_over(int32_t* out, int n, const float* input, const engine::StringCoeffs& to,
                const engine::StringCoeffs& from, float* line, engine::StringState& state) {
	std::fill_n(out, (n + 7) & ~7, 0);
	return engine::render_string_wide<false>(out, n, kFullLevel, input, 1.f, to, from, line, state);
}

/// The same through the four-wide loop
float narrow_over(int32_t* out, int n, const float* input, const engine::StringCoeffs& to,
                  const engine::StringCoeffs& from, float* line, engine::StringState& state) {
	std::fill_n(out, (n + 7) & ~7, 0);
	return engine::render_string_narrow<false>(out, n, kFullLevel, input, 1.f, to, from, line, state);
}

/// Whether the @p n samples of @p a and @p b are the same to a rounding, a millionth of full scale. The wide loop adds
/// its allpass's feedback to its taps' sum in another order, and works its last q back from what it wrote, so it's the
/// narrow one's equal to that, not to the bit
bool alike(const int32_t* a, const int32_t* b, int n) {
	for (int i = 0; i < n; i++) {
		if (std::abs((a[i] * 0x1p-31) - (b[i] * 0x1p-31)) > 1e-6) {
			return false;
		}
	}
	return true;
}

/// How far, in cents, a quiet plucked string at @p hz has its partials 1 to 5 from the harmonics of @p hz (the 1st's
/// from @p hz itself)
std::array<double, 5> partial_cents(double hz, float shape = 0.f) {
	Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.f, shape};
	const std::vector<double> out = voice.render(4096 + 32768, 128, kQuietGain);
	const std::span tail = std::span{out}.subspan(4096);
	std::array<double, 5> cents{};
	for (size_t k = 1; k <= 5; k++) {
		const double harmonic = hz * static_cast<double>(k);
		cents[k - 1] = 1200. * std::log2(partial_hz(tail, harmonic, 20., 80.) / harmonic);
	}
	return cents;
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

describe physical_string(
    "Physical engine: string", $ {
	    it(
	        "tunes a plucked string to its note, fractional periods included", _ {
		        // Quiet: loud, it's pulled sharp (below). Its allpass's delay is taken off its taps' period, and its
		        // top notes, from 4.8 kHz up, have none (string.h's kMinStiffLoop)
		        for (const double hz : {55., 110., 220., 261.63, 440., 1046.5, 1760., 3000., 4500., 5500.}) {
			        Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.1f, 0.f};
			        const std::vector<double> out = voice.render(4096 + 16384, 128, kQuietGain);
			        expect(cents_off(std::span{out}.subspan(4096), hz)).to_be_between(-0.5, 0.5);
		        }
	        });

	    it(
	        "pulls a loud string sharp, settling back to pitch as it rings out", _ {
		        // Four times the default osc volume's level: a hard pluck. kStringPitchDrop sharp at the default's
		        // level, past it here but never twice it; and at pitch again once it's quiet. Noise, driving it evenly,
		        // leaves it at pitch
		        const auto cents_from = [](const std::vector<double>& out, double seconds, int samples) {
			        const auto start = static_cast<size_t>(seconds * kSampleRate);
			        return cents_off(std::span{out}.subspan(start, samples), 220.);
		        };
		        const auto cents_of = [](double drops) {
			        return 1200. * std::log2(1. + (drops * engine::kStringPitchDrop));
		        };
		        for (const Exciter exciter : {Exciter::PLUCK, Exciter::STRIKE}) {
			        Voice voice{exciter, Resonator::STRING, 220., 0.1f, 0.f};
			        const std::vector<double> out =
			            voice.render(static_cast<int>(kSampleRate * 2.), 128, kTypicalGain * 4);
			        expect(cents_from(out, 0.01, 2048)).to_be_between(cents_of(1.), cents_of(2.) + 1.);
			        expect(cents_from(out, 1.6, 8192)).to_be_between(-2., 2.);
		        }
		        // (Noise's own strongest partial wanders by 10 cents or so, so over many notes)
		        constexpr int kNotes = 24;
		        double cents = 0.;
		        for (int note = 0; note < kNotes; note++) {
			        Voice noise{Exciter::NOISE, Resonator::STRING, 220., 0.1f, 0.f};
			        noise.state = engine::SourceState::starting(1 + (16 * note));
			        noise.state.retrigger();
			        const std::vector<double> out =
			            noise.render(static_cast<int>(kSampleRate * 0.5), 128, kTypicalGain * 4);
			        cents += cents_from(out, 0.2, 8192) / kNotes;
		        }
		        expect(cents).to_be_between(-5., 5.);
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
	        "plays its four taps through its allpass, or alone on a loop too short for one", _ {
		        // u, the taps' sum, goes through q = u − a·q₋₄, y = a·q + q₋₄, and the input's added. Not stiff at all,
		        // a's 0: four samples' delay. Under kMinStiffLoop samples, the line's u and the input alone, whatever
		        // the allpass was left holding. The input's less its running average, one for each of four samples
		        struct Case {
			        float loop;
			        float stiffness;
			        bool allpass;
		        };
		        for (const Case c :
		             {Case{37.3f, engine::kLoosestString, true}, Case{600.4f, 0.4f, true}, Case{37.3f, 0.f, true},
		              Case{10.2f, engine::kLoosestString, true},
		              Case{engine::kMinStiffLoop, engine::kLoosestString, true},
		              Case{9.2f, engine::kLoosestString, false}, Case{6.3f, engine::kLoosestString, false}}) {
			        const engine::StringCoeffs coeffs = engine::string_coeffs(c.loop, 0.7f, 0.4f, c.stiffness);
			        expect(coeffs.loop_samples).to_equal(c.loop);
			        expect(coeffs.period >= engine::kMinStringPeriod).to_be_true();
			        if (c.allpass) {
				        expect(coeffs.allpass <= 0.f && coeffs.allpass > -1.f).to_be_true();
				        expect(coeffs.period_samples <= c.loop - 4.f).to_be_true();
			        }
			        else {
				        expect(coeffs.allpass).to_equal(1.f);
				        expect(coeffs.period_samples).to_equal(c.loop);
			        }
			        const double a = coeffs.allpass;
			        engine::StringState state{};
			        std::array<double, 4> q{};
			        std::array<double, 4> average{};
			        const double towards = engine::average_step(coeffs);
			        if (!c.allpass) {
				        state.allpass = {0.25f, -0.25f, 0.5f, -0.5f};
			        }
			        std::vector<float> line(engine::kStringStorage, 0.f);
			        std::vector<double> plain;
			        const auto back = [&](size_t by) { return by > plain.size() ? 0. : plain[plain.size() - by]; };
			        alignas(16) std::array<float, engine::kMaxBlock> input{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> out{};
			        double worst = 0.;
			        double loudest = 0.;
			        for (int block = 0; block < 12; block++) {
				        for (int i = 0; i < 128; i++) {
					        input[i] = block < 2 ? std::sin(static_cast<float>((block * 128) + i) * 0.37f) * 0.4f : 0.f;
				        }
				        float* ring = line.data() + engine::kStringFront;
				        if (coeffs.period >= engine::kMinWideStringPeriod) {
					        wide_over(out.data(), 128, input.data(), coeffs, coeffs, ring, state);
				        }
				        else {
					        narrow_over(out.data(), 128, input.data(), coeffs, coeffs, ring, state);
				        }
				        for (int i = 0; i < 128; i++) {
					        double u = 0.;
					        for (size_t k = 0; k < 4; k++) {
						        u += coeffs.taps[k] * back(coeffs.period - 1 + k);
					        }
					        double y = u;
					        if (c.allpass) {
						        const double now = u - (a * q[0]);
						        y = (a * now) + q[0];
						        q = {q[1], q[2], q[3], now};
					        }
					        const double x = input[i] - average[i % 4];
					        average[i % 4] += towards * x;
					        plain.push_back(y + x);
					        worst = std::max(worst, std::abs((out[i] * 0x1p-31) - plain.back()));
					        loudest = std::max(loudest, std::abs(plain.back()));
				        }
			        }
			        expect(loudest).to_be_greater_than(0.1);
			        expect(worst).to_be_less_than(2e-6);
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
	        "keeps a low string alive across short blocks until its first delayed pulse", _ {
		        Voice voice{Exciter::STRIKE, Resonator::STRING, 21.6, 0.1f, 0.f};
		        voice.render(4096, 4);
		        expect(voice.state.resonator.quiet).to_be_false();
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
	        "gets the same string from its four-wide and eight-wide loops, and gliding nowhere", _ {
		        // A long loop, and a short one, its taps at 15; low ones too
		        for (const float loop : {37.3f, 19.9f, 600.f, 1500.f}) {
			        const engine::StringCoeffs coeffs = engine::string_coeffs(loop, 0.7f, 0.4f);
			        const engine::StringCoeffs same_taps = coeffs; // a glide from where it already is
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
			        bool same_gliding = true;
			        bool heard = false;
			        for (int block = 0; block < 40; block++) {
				        const int n = (block % 3 == 0) ? 125 : 128; // the odd length leaves each a tail to overrun
				        for (int i = 0; i < n; i++) {
					        input[i] = block < 2 ? std::sin(i * 0.37f) * 0.4f : 0.f;
				        }
				        narrow_over(narrow.data(), n, input.data(), coeffs, coeffs,
				                    narrow_line.data() + engine::kStringFront, narrow_state);
				        wide_over(wide.data(), n, input.data(), coeffs, coeffs, wide_line.data() + engine::kStringFront,
				                  wide_state);
				        wide_over(glide.data(), n, input.data(), coeffs, same_taps,
				                  glide_line.data() + engine::kStringFront, glide_state);
				        same = same && alike(narrow.data(), wide.data(), n);
				        same_gliding = same_gliding && std::equal(wide.begin(), wide.begin() + n, glide.begin());
				        heard = heard || std::any_of(narrow.begin(), narrow.begin() + n, [](int32_t v) {
					                return std::abs(v) > (1 << 24);
				                });
			        }
			        expect(same).to_be_true();
			        expect(same_gliding).to_be_true();
			        expect(heard).to_be_true();
		        }
	        });

	    it(
	        "stretches a string's overtones sharp, more the higher they are, its fundamental at its note", _ {
		        // About 0.6, 1.5, 3 and 4 cents for the 2nd to the 5th, alike at every pitch up to 440 Hz or so
		        // (string.h's kLoosestString)
		        for (const double hz : {55., 131., 220., 440.}) {
			        const std::array<double, 5> cents = partial_cents(hz);
			        expect(cents[0]).to_be_between(-0.3, 0.3);
			        expect(cents[1]).to_be_between(0.3, 1.2);
			        expect(cents[2]).to_be_between(1., 2.7);
			        expect(cents[3]).to_be_between(2., 4.5);
			        expect(cents[4]).to_be_between(3., 7.);
		        }
		        // Higher, still in order
		        const std::array<double, 5> high = partial_cents(880.);
		        expect(high[0]).to_be_between(-0.3, 0.3);
		        expect(high[1]).to_be_greater_than(0.3);
		        expect(high[2]).to_be_greater_than(high[1]);
		        expect(high[3]).to_be_greater_than(high[2]);
	        });

	    it(
	        "stretches a string's overtones further as its shape goes up, its fundamental still at its note", _ {
		        // At the top about 25, 52, 75 and 95 cents for the 2nd to the 5th (string.h's kStiffestString)
		        for (const double hz : {55., 131., 220., 440.}) {
			        const std::array<double, 5> least = partial_cents(hz);
			        const std::array<double, 5> middle = partial_cents(hz, 0.5f);
			        const std::array<double, 5> most = partial_cents(hz, 1.f);
			        expect(most[0]).to_be_between(-0.3, 0.3);
			        expect(most[1]).to_be_between(23., 27.5);
			        expect(most[2]).to_be_between(49., 56.);
			        expect(most[3]).to_be_between(72., 81.);
			        for (size_t k = 1; k < 5; k++) {
				        expect(middle[k]).to_be_greater_than(least[k] * 1.5);
				        expect(most[k]).to_be_greater_than(middle[k] * 1.3);
			        }
		        }
	        });

	    it(
	        "moves its stiffness from block to block, no faster than all the way in 150 ms, and settles where it's set",
	        _ {
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 110., 0.f, 0.f};
		        voice.render(64, 64);
		        const auto& cached = voice.state.coefficients.payload.string;
		        expect(cached.stiffness).to_equal(engine::kLoosestString);
		        voice.setup.resonator_params.shape = 1.f;
		        voice.render(64, 64);
		        expect(cached.stiffness).to_be_between(engine::kLoosestString, 0.104f);
		        voice.render(6656, 64);
		        expect(cached.stiffness).to_equal(engine::string_stiffness(1.f));
	        });

	    it(
	        "never runs away, however fast and far its pitch or its shape moves", _ {
		        // Undamped, so nothing but the loop itself holds it (string.h's string_moving_gain()). Without that, a
		        // good few of these are tens of dB up by the end
		        double worst = 0.;
		        for (const int block : {16, 32, 64, 128}) {
			        for (const double hz : {41.2, 82.4, 110., 220., 440., 880.}) {
				        // The last a square wave as fast as it can go: the other way every block
				        for (const double rate : {8., 20., 50., 80., 130., kSampleRate / (2. * block)}) {
					        for (const double semitones : {0., 0.5, 2., 7., 12., 19.}) { // 0: its shape instead
						        for (const int kind :
						             {0, 1, 2}) { // a sine, then a square on a loose and on a stiff string
							        const bool square = kind > 0;
							        const float shape = kind == 2 ? 1.f : 0.f;
							        Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.f, shape};
							        voice.render(8192, block, kQuietGain);
							        const double before = rms(voice.render(4096, block, kQuietGain));
							        const auto move = [&](Voice& moved, int done) {
								        const double wave = std::sin((kTau * rate * done / kSampleRate) + 0.1);
								        const double at = square ? (wave < 0. ? -1. : 1.) : wave;
								        moved.setup.increment = increment_of(hz * std::exp2(semitones * at / 24.));
								        moved.setup.resonator_params.shape =
								            semitones == 0. ? static_cast<float>(0.5 + (0.5 * at)) : shape;
							        };
							        const std::vector<double> out = voice.render(65536, block, kQuietGain, false, move);
							        worst = std::max(worst, rms(std::span{out}.last(4096)) / before);
						        }
					        }
				        }
			        }
		        }
		        expect(worst).to_be_less_than(1.);
	        });

	    it(
	        "never runs away with its blocks all different lengths", _ {
		        double worst = 0.;
		        for (const double hz : {41.2, 82.4, 110., 220., 440.}) {
			        for (const double rate : {20., 50., 130.}) {
				        Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.f, 0.f};
				        voice.render(8192, 64, kQuietGain);
				        const double before = rms(voice.render(4096, 64, kQuietGain));
				        uint32_t random = 1;
				        for (int done = 0; done < 65536;) {
					        random = (random * 1664525u) + 1013904223u;
					        const int block = 4 * (1 + static_cast<int>((random >> 16) % 32));
					        const double wave = std::sin(kTau * rate * done / kSampleRate);
					        voice.setup.increment = increment_of(hz * std::exp2(wave / 12.));
					        voice.render(block, block, kQuietGain);
					        done += block;
				        }
				        worst = std::max(worst, rms(voice.render(4096, 64, kQuietGain)) / before);
			        }
		        }
		        expect(worst).to_be_less_than(1.);
	        });

	    it(
	        "rings on when its note leaps", _ {
		        // An octave or two either way, once. It loses about 6 dB at most in what the leap leaves out or puts in
		        // twice and in how much faster a higher note dies, and its line's own cut (string_moving_gain()) adds
		        // little
		        for (const int block : {32, 64, 128}) {
			        for (const double hz : {110., 220., 440.}) {
				        for (const double semitones : {-24., -12., -5., 5., 12.}) {
					        Voice voice{Exciter::PLUCK, Resonator::STRING, hz, 0.f, 0.f};
					        voice.render(8192, block, kQuietGain);
					        const double before = rms(voice.render(4096, block, kQuietGain));
					        voice.setup.increment = increment_of(hz * std::exp2(semitones / 12.));
					        voice.render(4096, block, kQuietGain);
					        expect(rms(voice.render(4096, block, kQuietGain)) / before)
					            .to_be_greater_than(0.35); // −9 dB
				        }
			        }
		        }
	        });

	    it(
	        "glides through its shape's whole range on its lowest notes, never stepping", _ {
		        Voice voice{Exciter::PLUCK, Resonator::STRING, 22.5, 0.f, 0.f};
		        voice.render(512, 128, kQuietGain);
		        voice.setup.resonator_params.shape = 1.f;
		        const auto& cached = voice.state.coefficients.payload.string;
		        float most = 0.f;
		        for (int b = 0; b < 56; b++) {
			        const float from = cached.coeffs.period_samples;
			        voice.render(128, 128, kQuietGain);
			        most = std::max(most, std::abs(cached.coeffs.period_samples - from));
		        }
		        expect(cached.stiffness).to_equal(engine::kStiffestString);
		        expect(most).to_be_between(2.f, 4.f); // part.cpp's kMaxGlideWholes
	        });

	    it(
	        "keeps its level through a vibrato", _ {
		        Voice still{Exciter::PLUCK, Resonator::STRING, 220., 0.f, 0.f};
		        still.render(8192, 64, kQuietGain);
		        Voice moved{still};
		        const auto vibrato = [](Voice& voice, int done) {
			        voice.setup.increment =
			            increment_of(220. * std::exp2(std::sin(kTau * 5. * done / kSampleRate) / 24.));
		        };
		        const std::vector<double> a = still.render(88200, 64, kQuietGain);
		        const std::vector<double> b = moved.render(88200, 64, kQuietGain, false, vibrato);
		        const double ratio = rms(std::span{b}.last(8820)) / rms(std::span{a}.last(8820));
		        expect(ratio).to_be_between(0.94, 1.06); // half a dB
	        });

	    it(
	        "slides through where its allpass comes and goes without a jump in level", _ {
		        // Up from 4 kHz to 5.7 and back, a cent or two a block, across kMinStiffLoop (4.8 kHz): the taps can't
		        // glide from one loop's to the other's there (part.cpp's plan_glide())
		        Voice held{Exciter::PLUCK, Resonator::STRING, 4000., 0.f, 0.f};
		        Voice slid{held};
		        const auto slide = [](Voice& voice, int done) {
			        const double at = done / 128. / 200.; // up over 200 blocks, down over 200
			        voice.setup.increment = increment_of(4000. * std::exp2(0.5 * std::min(at, 2. - at)));
		        };
		        const std::vector<double> still = held.render(128 * 400, 128, kQuietGain);
		        const std::vector<double> out = slid.render(128 * 400, 128, kQuietGain, false, slide);
		        expect(std::all_of(out.begin(), out.end(), [](double v) { return std::isfinite(v); })).to_be_true();
		        expect(peak(out)).to_be_less_than(peak(still) * 1.2);
		        // Still ringing past where it goes
		        expect(peak(std::span{out}.subspan(128 * 150, 4096))).to_be_greater_than(0.);
	        });

	    it(
	        "plays a glide the same four at a time as eight at a time", _ {
		        // A real glide: from and to on the same whole period, at different fractions. Blocks are whole eights,
		        // so neither loop overruns the block, and the lines match over the whole ring
		        for (const float loop : {37.3f, 600.f}) {
			        const engine::StringCoeffs to = engine::string_coeffs(loop, 0.7f, 0.4f);
			        const float fraction = to.period_samples - static_cast<float>(to.period);
			        const float other = fraction > 0.5f ? fraction - 0.4f : fraction + 0.4f;
			        const engine::StringCoeffs from =
			            engine::string_coeffs_on(static_cast<float>(to.period) + other, to.period, 0.7f, 0.4f, loop,
			                                     to.over_loop, engine::sin_pi_times(to.over_loop), to.allpass);
			        expect(std::equal(to.taps.begin(), to.taps.end(), from.taps.begin())).to_be_false();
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
						        double worst = 0.; // how far apart they get, to a rounding (alike())
						        bool heard = false;
						        for (int block = 0; block < 24; block++) {
							        for (int i = 0; i < n; i++) {
								        input[i] = input_on
								                       ? std::sin(static_cast<float>((block * n) + i) * 0.37f) * 0.2f
								                       : 0.f;
								        // Something there already to add to, or nothing
								        narrow[i] = wide[i] = add ? (i * 7919) - (block * 104729) : 0;
							        }
							        // Back and forth, so each block glides
							        const engine::StringCoeffs& end = block % 2 == 0 ? to : from;
							        const engine::StringCoeffs& start = block % 2 == 0 ? from : to;
							        float* narrow_ring = narrow_line.data() + engine::kStringFront;
							        float* wide_ring = wide_line.data() + engine::kStringFront;
							        const float a =
							            engine::render_string_narrow<false>(narrow.data(), n, kFullLevel, input.data(),
							                                                1.f, end, start, narrow_ring, narrow_state);
							        const float b =
							            engine::render_string_wide<false>(wide.data(), n, kFullLevel, input.data(), 1.f,
							                                              end, start, wide_ring, wide_state);
							        const auto apart = [&](float u, float v) {
								        worst = std::max(worst, std::abs(static_cast<double>(u) - v));
							        };
							        apart(a, b);
							        for (int i = 0; i < n; i++) {
								        apart(narrow[i] * 0x1p-31f, wide[i] * 0x1p-31f);
							        }
							        for (size_t i = 0; i < engine::kStringLength; i++) {
								        apart(narrow_ring[i], wide_ring[i]);
							        }
							        for (size_t i = 0; i < 4; i++) {
								        apart(narrow_state.allpass[i], wide_state.allpass[i]);
							        }
							        expect(narrow_state.write).to_equal(wide_state.write);
							        heard = heard || a > 0.01f;
						        }
						        expect(worst).to_be_less_than(2e-6);
						        expect(heard).to_be_true();
					        }
				        }
			        }
		        }
	        });

	    it(
	        "rings on its own just as it would with silence coming in", _ {
		        const engine::StringCoeffs coeffs = engine::string_coeffs(100.3f, 0.7f, 0.4f);
		        for (const int n : {8, 13, 20, 64, 101, 128}) {
			        engine::StringState ringing_state{};
			        engine::StringState fed_state{};
			        std::vector<float> ringing_line(engine::kStringStorage, 0.f);
			        const auto play = [&](engine::StringState& state, std::vector<float>& line, const float* input,
			                              bool ringing, int32_t* out) {
				        float* const start = line.data() + engine::kStringFront;
				        return ringing ? engine::render_string_ringing(out, n, kFullLevel, coeffs, start, state)
				                       : engine::render_string_wide<false>(out, n, kFullLevel, input, 1.f, coeffs,
				                                                           coeffs, start, state);
			        };
			        // Something to ring
			        alignas(16) std::array<float, engine::kMaxBlock> input{};
			        alignas(16) std::array<int32_t, engine::kMaxBlock> a{};
			        for (int block = 0; block < 24; block++) {
				        for (int i = 0; i < n; i++) {
					        input[i] = std::sin(static_cast<float>((block * n) + i) * 0.37f) * 0.2f;
				        }
				        play(ringing_state, ringing_line, input.data(), false, a.data());
			        }
			        ringing_state.average.fill(0.f);
			        fed_state = ringing_state;
			        std::vector<float> fed_line = ringing_line;
			        input.fill(0.f);
			        bool heard = false;
			        for (int block = 0; block < 24; block++) {
				        a.fill(0);
				        alignas(16) std::array<int32_t, engine::kMaxBlock> b{};
				        const float loudest = play(ringing_state, ringing_line, nullptr, true, a.data());
				        const float fed_loudest = play(fed_state, fed_line, input.data(), false, b.data());
				        expect(alike(a.data(), b.data(), n)).to_be_true();
				        expect(std::abs(loudest - fed_loudest)).to_be_less_than(1e-6);
				        expect(ringing_state.write).to_equal(fed_state.write);
				        heard = heard || loudest > 0.01f;
			        }
			        expect(heard).to_be_true();
		        }
	        });

	    it(
	        "scales its input by its gain as if it came in scaled", _ {
		        constexpr float kGain = 0.37f;
		        const engine::StringCoeffs coeffs = engine::string_coeffs(100.3f, 0.7f, 0.4f);
		        const auto matches = [&](const auto& gained, const auto& plain) {
			        // Blocks that end part way through a loop too, which work back what they keep from their input
			        for (const int n : {8, 13, 20, 64, 101}) {
				        engine::StringState gained_state{};
				        engine::StringState plain_state{};
				        std::vector<float> gained_line(engine::kStringStorage, 0.f);
				        std::vector<float> plain_line(engine::kStringStorage, 0.f);
				        bool heard = false;
				        for (int block = 0; block < 24; block++) {
					        alignas(16) std::array<float, engine::kMaxBlock> input{};
					        alignas(16) std::array<float, engine::kMaxBlock> scaled{};
					        alignas(16) std::array<int32_t, engine::kMaxBlock> a{};
					        alignas(16) std::array<int32_t, engine::kMaxBlock> b{};
					        for (int i = 0; i < n; i++) {
						        input[i] = std::sin(static_cast<float>((block * n) + i) * 0.37f) * 0.2f;
						        scaled[i] = input[i] * kGain;
					        }
					        const float loudest = gained(a.data(), n, kFullLevel, input.data(), kGain, coeffs, coeffs,
					                                     gained_line.data() + engine::kStringFront, gained_state);
					        plain(b.data(), n, kFullLevel, scaled.data(), 1.f, coeffs, coeffs,
					              plain_line.data() + engine::kStringFront, plain_state);
					        expect(alike(a.data(), b.data(), n)).to_be_true();
					        heard = heard || loudest > 0.01f;
				        }
				        expect(heard).to_be_true();
			        }
		        };
		        matches(engine::render_string_wide<true>, engine::render_string_wide<false>);
		        matches(engine::render_string_narrow<true>, engine::render_string_narrow<false>);
	        });

	    it(
	        "drives a string as hard in any blocks", _ {
		        // What takes the DC off its input goes a sample at a time, not a block
		        for (const double hz : {82., 440., 1500.}) {
			        std::vector<double> levels;
			        for (const int block : {8, 20, 48, 128}) {
				        Voice voice{Exciter::PITCHED_NOISE, Resonator::STRING, hz, 0.2f, 0.f, -1.f};
				        const std::vector<double> out = voice.render(44100, block, kTypicalGain);
				        double power = 0.;
				        for (const double x : std::span{out}.subspan(22050)) {
					        power += x * x;
				        }
				        levels.push_back(10. * std::log10(power));
			        }
			        const auto [least, most] = std::ranges::minmax_element(levels);
			        expect(*most - *least).to_be_less_than(0.1);
		        }
	        });

	    it(
	        "plays a string alike however its blocks are cut", _ {
		        // Each loop works out its last four or eight whole, past the block's end; the allpass's state has to
		        // be where the block ends, not past it. To a rounding (alike())
		        for (const float loop : {37.3f, 12.6f, 9.2f, 600.f}) {
			        for (const bool wide : {false, true}) {
				        const engine::StringCoeffs coeffs = engine::string_coeffs(loop, 0.2f, 0.6f);
				        if (wide && coeffs.period < engine::kMinWideStringPeriod) {
					        continue;
				        }
				        const auto play = [&](std::span<const int> blocks) {
					        engine::StringState state{};
					        std::vector<float> line(engine::kStringStorage, 0.f);
					        alignas(16) std::array<float, engine::kMaxBlock> input{};
					        alignas(16) std::array<int32_t, engine::kMaxBlock> buffer{};
					        std::vector<double> out;
					        for (size_t b = 0; out.size() < 8192; b++) {
						        const int n = blocks[b % blocks.size()];
						        input.fill(0.f); // past the block too, as part.cpp pads it
						        for (int i = 0; i < n; i++) {
							        const auto t = static_cast<int>(out.size()) + i;
							        input[i] = t < 64 ? std::sin(static_cast<float>(t) * 0.37f) * 0.4f : 0.f;
						        }
						        const auto render = wide ? wide_over : narrow_over;
						        render(buffer.data(), n, input.data(), coeffs, coeffs,
						               line.data() + engine::kStringFront, state);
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
	        "lets a string's pull fall smoothly, however its blocks are cut", _ {
		        // Its stretch from the energy its loop holds: its allpass reshapes its period, and its peak with it,
		        // but not that. Once it's past its strike, block by block, the stretch only falls
		        constexpr std::array<int, 9> kCut{121, 1, 9, 125, 128, 37, 3, 61, 122};
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK}) {
			        for (const double hz : {55., 110., 220.}) {
				        Voice voice{exciter, Resonator::STRING, hz, 0.12f, 0.f};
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
	        "rings stably at every pitch, undamped", _ {
		        for (const double hz : {kSampleRate / engine::kMaxStringPeriod, 55., 220., 1760., 3000., 4500.,
		                                kSampleRate / 7., kSampleRate / 6.5}) {
			        Voice voice{Exciter::STRIKE, Resonator::STRING, hz, 0.f, 0.f};
			        const std::vector<double> out = voice.render(static_cast<int>(kSampleRate * 2.));
			        expect(std::all_of(out.begin(), out.end(), [](double v) { return std::isfinite(v); })).to_be_true();
			        expect(peak(out)).to_be_less_than(1.);
			        expect(peak(out)).to_be_greater_than(0.001);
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

		        // Its taps stay clear of what the eight-wide loop's overrun (7, after a block of 8k + 1) has written:
		        // lane 0's farthest, period + 2 back, is under the ring's length less 7 (state.h's kMaxStringPeriod).
		        // The period's clamped, so a lower note gets the same taps
		        for (const float asked :
		             {static_cast<float>(engine::kMaxStringPeriod), engine::kMaxStringPeriod + 5.3f}) {
			        const engine::StringCoeffs coeffs = engine::string_coeffs(asked, 0.5f, 0.5f);
			        expect(coeffs.loop_samples).to_equal(static_cast<float>(engine::kMaxStringPeriod));
			        expect(coeffs.period + 2 < engine::kStringLength - 7).to_be_true();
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
				        input.fill(0.f); // past the block too, as part.cpp pads it
				        for (int i = 0; i < n; i++) {
					        input[i] = done + i < 64 ? std::sin((done + i) * 0.37f) * 0.4f : 0.f;
				        }
				        const float a = narrow_over(narrow.data(), n, input.data(), coeffs, coeffs,
				                                    narrow_line.data() + engine::kStringFront, narrow_state);
				        const float b = wide_over(wide.data(), n, input.data(), coeffs, coeffs,
				                                  wide_line.data() + engine::kStringFront, wide_state);
				        // (Not their peaks or lines: each overruns the block, to 4 or 8, and the next writes over
				        // that)
				        same = same && alike(narrow.data(), wide.data(), n);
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
				        engine::comb_excitation(block.data(), 1.f, block.data(), 37, kDelay, line, state);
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
				        const double want = i == 5 ? 1. : i == 5 + kDelay ? -1. : 0.;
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
		        // It goes by the taps' whole period, some samples short of the loop's: a low string's allpass takes
		        // those
		        const auto loop_of = [](uint32_t taps) {
			        auto loop = static_cast<float>(taps);
			        while (engine::string_coeffs(loop, 0.f, 1.f).period < taps) {
				        loop += 1.f;
			        }
			        return engine::string_coeffs(loop, 0.f, 1.f);
		        };
		        expect(engine::comb_delay(0.5f, engine::string_coeffs(1500.f, 0.f, 1.f))).to_equal(0u);
		        expect(engine::comb_delay(0.5f, loop_of(engine::kCombMaxPeriod + 1))).to_equal(0u);
		        // At the last with room, the middle's a little past the most the delay goes to
		        expect(engine::comb_delay(0.5f, loop_of(engine::kCombMaxPeriod))).to_equal(engine::kCombMaxDelay);
		        const engine::StringCoeffs middle = engine::string_coeffs(200.f, 0.f, 1.f);
		        expect(engine::comb_delay(0.f, middle)).to_equal(0u);
		        expect(engine::comb_delay(0.5f, middle)).to_equal(100u);
	        });

	    it(
	        "keeps a string's taps off its comb's history when its note drops below where the comb has room", _ {
		        // Combed at 36 Hz (a period of 1225), then let ring at 25 Hz (1764): the comb's history is still in the
		        // line, ahead of where the string writes, until the string writes over it. Changed in one of two
		        // otherwise identical strings, it mustn't be heard. Blocks one over a multiple of 8 leave the comb's
		        // last the longest tail, 7; a tone short of bright weights the taps beside the period, so a hold 2
		        // short is heard
		        for (const int block : {128, 125, 121, 37, 33, 17, 9}) {
			        Voice a{Exciter::NOISE, Resonator::STRING, 36., 0.05f, 0.f};
			        Voice b{Exciter::NOISE, Resonator::STRING, 36., 0.05f, 0.f};
			        for (Voice* voice : {&a, &b}) {
				        voice->setup.exciter_params.shape = 1.f;
				        voice->bowed_at(0x1p30f).render(block * 40, block);
			        }
			        // Every sample the comb wrote that the string hasn't yet, ring copies and all: up to its last
			        // block's end, rounded up to 8, kCombOffset ahead
			        const uint32_t write = b.state.resonator.string.write;
			        const auto kept = static_cast<uint32_t>(engine::kCombOffset + ((block + 7) & ~7) - block);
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
			        expect(cents_off(later, 25.)).to_be_between(-5., 5.);
		        }
	        });

	    it(
	        "keeps a string about as loud wherever it's struck or plucked, the knob's first step too", _ {
		        for (const Exciter exciter : {Exciter::STRIKE, Exciter::PLUCK, Exciter::NOISE}) {
			        for (const float hardness : {-1.f, 1.f}) {
				        // Noise's timbre above 0 holds it: its plain noise is at 0. At −1 its bursts are too few for a
				        // render this short, which can have none: thinned at −0.5
				        const float timbre = exciter == Exciter::NOISE ? std::min(0.5f * hardness, 0.f) : hardness;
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
			        if (exciter == Exciter::NOISE) {
				        // Loose already, as the noise would loosen the string that's struck and not the one that rings
				        ringing.bowed_at(kQuietGain / 4).render(9216, 128, 0.f);
			        }
			        Voice rung{ringing};
			        Voice struck{ringing};
			        // A pluck two periods long; noise at its densest
			        Voice fresh{exciter, Resonator::STRING, 220., 0.1f, 0.f, exciter == Exciter::PLUCK ? -1.f : 0.f};
			        for (Voice* voice : {&struck, &fresh}) {
				        voice->setup.exciter = exciter;
				        voice->setup.exciter_params = fresh.setup.exciter_params;
				        voice->setup.exciter_params.shape = 0.2f;
			        }
			        struck.state.retrigger();
			        struck.state.exciter = fresh.state.exciter;
			        if (exciter == Exciter::NOISE) {
				        struck.bowed_at(kQuietGain / 4);
				        fresh.bowed_at(kQuietGain / 4);
			        }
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

CPPSPEC_SPEC(physical_string)
