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
/// @brief The physical engine's exciters (src/dsp/fixed/osc/physical): strikes and plucks as long as they're meant
/// to be, noise and dust, a periodic waveform and a pulse train at the note's pitch, and the saturation that keeps a
/// hard strike in bounds.

#include "cppspec.hpp"
#include "physical_support.h"
#include <algorithm>
#include <array>
#include <limits>

namespace {

using namespace physical_spec_support;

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
		engine::render_exciter<false>(coeffs, 0.75f, n, result.state, output.data());
		std::copy_n(output.begin(), n, result.output.begin() + done);
	}
	engine::render_exciter<false>(coeffs, 0.75f, 128, result.state, output.data());
	std::copy_n(output.begin(), 128, result.next.begin());
	return result;
}

/// The engine's timbre for @p u, the pitched exciters' single bar from 0 to 1: t = 2u − 1
float timbre_of(float u) {
	return (2.f * u) - 1.f;
}

/// @p samples of a periodic exciter at @p hz and timbre @p u with no resonator, at the Voice's default gain
std::vector<double> periodic(double hz, float u, float colour, int samples, int block = 128) {
	Voice voice{Exciter::PITCHED_NOISE, Resonator::OFF, hz, 0.f, 0.f, timbre_of(u), colour};
	return voice.render(samples, block);
}

/// @p samples of a pulse train at @p hz and timbre @p u with no resonator, at the Voice's default gain
std::vector<double> pulses(double hz, float u, float colour, int samples, int block = 128) {
	Voice voice{Exciter::PULSED, Resonator::OFF, hz, 0.f, 0.f, timbre_of(u), colour};
	return voice.render(samples, block);
}

/// The largest difference between any two of @p runs at any sample
double largest_difference(const std::vector<std::vector<double>>& runs) {
	double largest = 0.;
	for (size_t a = 0; a < runs.size(); a++) {
		for (size_t b = a + 1; b < runs.size(); b++) {
			for (size_t i = 0; i < runs[a].size(); i++) {
				largest = std::max(largest, std::abs(runs[a][i] - runs[b][i]));
			}
		}
	}
	return largest;
}

/// Whether every sample of @p x is finite
bool all_finite(std::span<const double> x) {
	return std::ranges::all_of(x, [](double v) { return std::isfinite(v); });
}

/// How far, in cents (in half cents from −10 to 10), @p x's first four harmonics are loudest from @p hz's
double pitch_error_cents(std::span<const double> x, double hz) {
	double loudest = 0.;
	double at = 1.;
	for (int half_cents = -20; half_cents <= 20; half_cents++) {
		const double cents = 0.5 * half_cents;
		const double f = hz * std::exp2(cents / 1200.);
		double sum = 0.;
		for (int h = 1; h <= 4; h++) {
			sum += level_at(x, h * f);
		}
		if (sum > loudest) {
			loudest = sum;
			at = cents;
		}
	}
	return at;
}

/// The largest difference between two samples next to each other
double largest_step(std::span<const double> x) {
	double largest = 0.;
	for (size_t i = 1; i < x.size(); i++) {
		largest = std::max(largest, std::abs(x[i] - x[i - 1]));
	}
	return largest;
}

/// The power-weighted mean harmonic of @p x, from harmonics 1 to @p harmonics of @p hz
double centroid(std::span<const double> x, double hz, int harmonics) {
	double weighted = 0.;
	double total = 0.;
	for (int h = 1; h <= harmonics; h++) {
		const double level = level_at(x, h * hz);
		weighted += h * level * level;
		total += level * level;
	}
	return weighted / total;
}

/// The normalised autocorrelation of @p x at @p lag
double autocorrelation(std::span<const double> x, size_t lag) {
	double product = 0.;
	double early = 0.;
	double late = 0.;
	for (size_t i = 0; i + lag < x.size(); i++) {
		product += x[i] * x[i + lag];
		early += x[i] * x[i];
		late += x[i + lag] * x[i + lag];
	}
	return product / std::sqrt(early * late);
}

/// An FNV-1a hash of @p x as Q31 samples, to pin an output bit for bit
uint64_t hash_of(std::span<const double> x) {
	uint64_t hash = 0xCBF29CE484222325u;
	for (const double v : x) {
		const auto sample = static_cast<uint32_t>(static_cast<int32_t>(std::lround(v * 0x1p31)));
		for (int byte = 0; byte < 4; byte++) {
			hash = (hash ^ ((sample >> (8 * byte)) & 0xFFu)) * 0x100000001B3u;
		}
	}
	return hash;
}

/// The power of @p x at @p hz, by Goertzel over the whole of it
double power_at(std::span<const double> x, double hz) {
	const double coefficient = 2. * std::cos(kTau * hz / kSampleRate);
	double s1 = 0.;
	double s2 = 0.;
	for (const double v : x) {
		const double s0 = v + (coefficient * s1) - s2;
		s2 = s1;
		s1 = s0;
	}
	return (s1 * s1) + (s2 * s2) - (coefficient * s1 * s2);
}

} // namespace

describe physical_exciter(
    "Physical engine: exciters", $ {
	    it(
	        "soft-clips an exciter's output to its ceiling, hardly touching what's well under it", _ {
		        constexpr float ceiling = 0.5f;
		        alignas(16) std::array<float, 64> x{};
		        for (size_t i = 0; i < x.size(); i++) {
			        x[i] = (static_cast<float>(i) - 32.f) * (4.f * ceiling / 32.f); // −4 to +4 times the ceiling
		        }
		        std::array<float, 64> y = x;
		        for (float& sample : y) {
			        sample *= engine::exciter_internal::SoftClip{ceiling}.over; // what it takes in
		        }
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
	        "strikes and plucks for as long as they're meant to, then has nothing more", _ {
		        engine::ExciterState state = engine::SourceState::starting(3).exciter;
		        alignas(16) std::array<float, engine::kMaxBlock> out{};
		        const engine::ExciterCoeffs strike{.type = Exciter::STRIKE,
		                                           .length = 200,
		                                           .step = 1.f / 200.f,
		                                           .threshold = 0,
		                                           .pole = 0.f,
		                                           .level = 1.f};
		        expect(engine::render_exciter<false>(strike, 1.f, 128, state, out.data())).to_be_true();
		        expect(engine::render_exciter<false>(strike, 1.f, 128, state, out.data())).to_be_true();
		        expect(engine::render_exciter<false>(strike, 1.f, 128, state, out.data())).to_be_false();
		        // Noise goes on
		        const engine::ExciterCoeffs noise{
		            .type = Exciter::NOISE, .length = 0, .step = 0.f, .threshold = 0, .pole = 0.5f, .level = 1.f};
		        for (int block = 0; block < 10; block++) {
			        expect(engine::render_exciter<false>(noise, 1.f, 128, state, out.data())).to_be_true();
		        }
	        });

	    it(
	        "keeps noise, dust and a pluck the same in blocks of whole eights, and unbroken in any others", _ {
		        constexpr float kPole = 0.73f;
		        constexpr uint32_t kDust = 0x7F000000u; // lets under 1 in 100 through
		        constexpr int kSamples = 992;
		        const std::array<engine::ExciterCoeffs, 3> exciters{{
		            {.type = Exciter::NOISE, .length = 0, .step = 0.f, .threshold = 0, .pole = kPole, .level = 1.f},
		            {.type = Exciter::NOISE, .length = 0, .step = 0.f, .threshold = kDust, .pole = kPole, .level = 1.f},
		            {.type = Exciter::PLUCK,
		             .length = 1000,
		             .step = 1.f / 1000.f,
		             .threshold = 0,
		             .pole = kPole,
		             .level = 1.f},
		        }};
		        // What a sample can add to the lowpass: (1 − pole) times render_exciter_blocks()'s gain
		        constexpr float kStep = (1.f - kPole) * 0.75f;
		        bool same = true;
		        bool unbroken = true;
		        for (const auto& exciter : exciters) {
			        const ExciterRender reference = render_exciter_blocks(exciter, kSamples, 128);
			        // Whole eights: the same noise, to a rounding
			        for (const int block : {8, 32, 64}) {
				        const ExciterRender rendered = render_exciter_blocks(exciter, kSamples, block);
				        same = same && rendered.state.noise == reference.state.noise;
				        same = same && rendered.state.position == reference.state.position;
				        same = same && std::abs(rendered.state.lowpass - reference.state.lowpass) < 1e-6f;
				        for (int i = 0; i < kSamples; i++) {
					        same = same && std::abs(rendered.output[i] - reference.output[i]) < 1e-6f;
				        }
				        for (int i = 0; i < 128; i++) {
					        same = same && std::abs(rendered.next[i] - reference.next[i]) < 1e-6f;
				        }
			        }
			        // Any others: other noise, but each sample still the lowpass's last output times its pole plus
			        // what one sample of that noise can add, across every block's end. For a pluck that's as much as
			        // is left of its fade. For dust it's a whole click or nothing
			        double reference_power = 0.;
			        for (int i = 0; i < kSamples; i++) {
				        reference_power += static_cast<double>(reference.output[i]) * reference.output[i];
			        }
			        for (const int block : {4, 36, 37, 125, 128}) {
				        const ExciterRender rendered = render_exciter_blocks(exciter, kSamples, block);
				        unbroken = unbroken && rendered.state.position == reference.state.position;
				        double power = 0.;
				        for (int i = 1; i < kSamples; i++) {
					        const float added = std::abs(rendered.output[i] - (kPole * rendered.output[i - 1]));
					        const float fade =
					            exciter.type == Exciter::PLUCK ? 1.f - (static_cast<float>(i) * exciter.step) : 1.f;
					        unbroken = unbroken && added <= (kStep * fade) + 1e-5f;
					        if (exciter.threshold != 0) {
						        const float click = kStep * (static_cast<float>(exciter.threshold) / 2147483648.f);
						        unbroken = unbroken && (added < 1e-5f || added >= click - 1e-5f);
					        }
					        power += static_cast<double>(rendered.output[i]) * rendered.output[i];
				        }
				        // And about as loud
				        unbroken = unbroken && power > reference_power * 0.5 && power < reference_power * 2.;
			        }
		        }
		        expect(unbroken).to_be_true();
		        Voice voice{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f};
		        engine::Scratch scratch{};
		        scratch.blocks[0].fill(123.f);
		        alignas(16) std::array<int32_t, engine::kMaxBlock> output{};
		        engine::render_part(
		            {&voice.setup, nullptr}, engine::Routing::PAIRS,
		            std::span{reinterpret_cast<deluge::dsp::q31*>(output.data()), static_cast<size_t>(37)},
		            engine::Output::REPLACE, scratch);
		        for (int i = 37; i < 40; i++) {
			        same = same && scratch.blocks[0][i] == 0.f;
		        }
		        expect(same).to_be_true();
	        });

	    it(
	        "seeds a source's sign flips apart from every source's noise", _ {
		        // A part's sources start at seed and seed + 8 (physical_memory.cpp), and parts take seeds 16 apart. The
		        // flips and the noise step their generators alike, so a shared seed would make them one sequence
		        std::vector<uint32_t> noise;
		        std::vector<uint32_t> flips;
		        for (uint32_t seed = 0; seed < 16 * 64; seed += 8) {
			        const engine::SourceState state = engine::SourceState::starting(seed);
			        noise.insert(noise.end(), state.exciter.noise.begin(), state.exciter.noise.end());
			        flips.push_back(state.exciter.pitched.random);
		        }
		        for (const uint32_t flip : flips) {
			        expect(std::ranges::count(noise, flip)).to_equal(0);
			        expect(std::ranges::count(flips, flip)).to_equal(1);
		        }
	        });

	    it(
	        "treats periodic and pulse exciters as sustained", _ {
		        expect(engine::sustained(Exciter::NOISE)).to_be_true();
		        expect(engine::sustained(Exciter::PITCHED_NOISE)).to_be_true();
		        expect(engine::sustained(Exciter::PULSED)).to_be_true();
		        expect(engine::sustained(Exciter::PLUCK)).to_be_false();
		        expect(engine::sustained(Exciter::STRIKE)).to_be_false();
	        });

	    it(
	        "keeps a periodic or pulse exciter going for the whole note", _ {
		        for (const Exciter type : {Exciter::PITCHED_NOISE, Exciter::PULSED}) {
			        Voice voice{type, Resonator::OFF, 220., 0.f, 0.f};
			        const std::vector<double> out = voice.render(88200);
			        expect(rms(std::span{out}.last(4410))).to_be_greater_than(1e-3);
		        }
	        });

	    it(
	        "thins noise to scattered bursts at the bottom of its timbre", _ {
		        Voice dust{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f, -1.f, 1.f};
		        const std::vector<double> out = dust.render(static_cast<int>(kSampleRate));
		        const auto active = std::count_if(out.begin(), out.end(), [](double v) { return std::abs(v) > 0.01; });
		        // About 11 bursts a second, one for every 4096 samples, each about 85 samples long: about a fiftieth of
		        // the samples
		        expect(static_cast<double>(active)).to_be_between(85., 2000.);
	        });

	    it(
	        "repeats a periodic exciter exactly however the blocks are cut", _ {
		        for (const float u : {0.f, 0.3f, 1.f}) {
			        std::vector<std::vector<double>> runs;
			        for (const int block : {128, 17, 3}) {
				        runs.push_back(periodic(220., u, 0.f, 8820, block));
			        }
			        expect(rms(std::span{runs[0]})).to_be_greater_than(1e-3);
			        expect(largest_difference(runs)).to_be_less_than(1e-5);
		        }
	        });

	    it(
	        "picks a different waveform at each note-on", _ {
		        Voice voice{Exciter::PITCHED_NOISE, Resonator::OFF, 220., 0.f, 0.f};
		        const std::vector<double> first = voice.render(4410);
		        voice.state.retrigger();
		        const std::vector<double> second = voice.render(4410);
		        double largest = 0.;
		        // From 256 on, past what the colour lowpass carries over from before the note-on
		        for (size_t i = 256; i < first.size(); i++) {
			        largest = std::max(largest, std::abs(second[i] - first[i]));
		        }
		        expect(rms(std::span{first})).to_be_greater_than(1e-3);
		        expect(largest).to_be_greater_than(0.1 * peak(first));
	        });

	    it(
	        "plays the same waveform from the same note-on", _ {
		        // Its offset and multiplier come from the source's own generator, so two sources started alike match
		        Voice a{Exciter::PITCHED_NOISE, Resonator::OFF, 220., 0.f, 0.f};
		        Voice b{Exciter::PITCHED_NOISE, Resonator::OFF, 220., 0.f, 0.f};
		        for (int note = 0; note < 3; note++) {
			        a.state.retrigger();
			        b.state.retrigger();
			        const std::vector<double> first = a.render(2205);
			        const std::vector<double> second = b.render(2205);
			        expect(first == second).to_be_true();
		        }
	        });

	    it(
	        "plays a periodic exciter at the note's pitch", _ {
		        for (const double hz : {82.4, 440., 1234.5}) {
			        const std::vector<double> out = periodic(hz, 0.5f, 0.f, static_cast<int>(kSampleRate));
			        expect(pitch_error_cents(out, hz)).to_equal(0.);
		        }
	        });

	    it(
	        "crossfades its steps smoothly across its timbre", _ {
		        // 0.05 s at 220 Hz: 11 whole cycles, so its 100 harmonics up to 22 kHz are each on a DFT bin. u in
		        // 64ths: b moves 5/64 a step, from 2 to 7. Each note's waveform is its own draw, some of them less
		        // even than others, so it's the typical one of several notes that's held to the tight limits
		        constexpr size_t kNotes = 9;
		        std::array<double, kNotes> jumps{};
		        std::array<double, kNotes> falls{};
		        std::array<double, kNotes> rises{};
		        for (size_t note = 0; note < kNotes; note++) {
			        double last_level = 0.;
			        double last_centroid = 0.;
			        for (int k = 0; k <= 64; k++) {
				        Voice voice{Exciter::PITCHED_NOISE,
				                    Resonator::OFF,
				                    220.,
				                    0.f,
				                    0.f,
				                    timbre_of(static_cast<float>(k) / 64.f),
				                    1.f};
				        for (size_t earlier = 0; earlier < note; earlier++) {
					        voice.state.retrigger();
				        }
				        const std::vector<double> out = voice.render(2205);
				        const double level = rms(out);
				        const double mean_harmonic = centroid(out, 220., 100);
				        if (k > 0) {
					        const double rise = (mean_harmonic - last_centroid) / last_centroid;
					        jumps[note] = std::max(jumps[note], std::abs(20. * std::log10(level / last_level)));
					        falls[note] = std::max(falls[note], -rise);
					        rises[note] = std::max(rises[note], rise);
				        }
				        last_level = level;
				        last_centroid = mean_harmonic;
			        }
		        }
		        std::ranges::sort(jumps);
		        std::ranges::sort(falls);
		        std::ranges::sort(rises);
		        expect(jumps[kNotes / 2]).to_be_less_than(1.);
		        // Its mean harmonic rises with u, give or take 2 % of it
		        expect(falls[kNotes / 2]).to_be_less_than(0.02);
		        expect(rises[kNotes / 2]).to_be_less_than(0.15);
		        // and never all at once on any note, as it would if it stepped from one step count to the next: each
		        // step count doubles the harmonics it has
		        expect(rises.back()).to_be_less_than(0.4);
	        });

	    it(
	        "uses the whole range of steps on a high note", _ {
		        // 1760 Hz has 4 to 16 steps: its 12 harmonics up to 21 kHz, in 0.2 s, 352 whole cycles
		        const double buzzy = centroid(periodic(1760., 0.f, 1.f, 8820), 1760., 12);
		        const double rich = centroid(periodic(1760., 1.f, 1.f, 8820), 1760., 12);
		        expect(rich).to_be_greater_than(2. * buzzy);
	        });

	    it(
	        "keeps a periodic exciter about as loud across colour", _ {
		        // Each note-on draws its own waveform, whose harmonics come out more or less loud, so the level at a
		        // colour is a mean over eight of them
		        for (const float u : {0.f, 0.5f, 1.f}) {
			        std::vector<double> levels;
			        for (const float colour : {-1.f, 0.f, 1.f}) {
				        Voice voice{Exciter::PITCHED_NOISE, Resonator::OFF, 220., 0.f, 0.f, timbre_of(u), colour};
				        double power = 0.;
				        for (int note = 0; note < 8; note++) {
					        voice.state.retrigger();
					        const std::vector<double> out = voice.render(11025);
					        const double level = rms(std::span{out}.subspan(1000));
					        power += level * level;
				        }
				        levels.push_back(std::sqrt(power / 8.));
			        }
			        const auto [quietest, loudest] = std::minmax_element(levels.begin(), levels.end());
			        expect(20. * std::log10(*loudest / *quietest)).to_be_less_than(3.);
		        }
	        });

	    it(
	        "hardly saturates a periodic exciter", _ {
		        for (const float u : {0.f, 0.5f, 1.f}) {
			        for (const float colour : {-1.f, 0.f, 1.f}) {
				        const std::vector<double> out = periodic(220., u, colour, 22050);
				        // Half the ceiling at the Voice's gain, which is half of full scale
				        const auto over =
				            std::count_if(out.begin(), out.end(), [](double v) { return std::abs(v) > 0.25; });
				        expect(static_cast<double>(over)).to_be_less_than(0.01 * static_cast<double>(out.size()));
			        }
		        }
	        });

	    it(
	        "glides across a step cap without a jump", _ {
		        constexpr int kSamples = 22050;
		        // 220 to 440 Hz passes 344.5 Hz, where the most steps a period may have drops from 128 to 64. At u = 1
		        // it has the most
		        Voice gliding{Exciter::PITCHED_NOISE, Resonator::OFF, 220., 0.f, 0.f, timbre_of(1.f), 1.f};
		        const std::vector<double> glide =
		            gliding.render(kSamples, 128, 0x1p30f, false, [](Voice& voice, int done) {
			            voice.setup.increment = increment_of(220. + (220. * done / kSamples));
		            });
		        const std::vector<double> held = periodic(440., 1.f, 1.f, kSamples);
		        expect(largest_step(glide)).to_be_less_than(1.5 * largest_step(held));
	        });

	    it(
	        "stays bounded on a very high periodic note", _ {
		        for (const float u : {0.f, 0.5f, 1.f}) {
			        const std::vector<double> out = periodic(15000., u, 0.f, 22050);
			        expect(all_finite(out)).to_be_true();
			        expect(peak(out)).to_be_less_than(0.6 + 1e-9);
		        }
	        });

	    it(
	        "repeats a pulse train exactly however the blocks are cut", _ {
		        // Above u = 0 some signs are flipped, drawn in order as the pulses pass
		        for (const float u : {0.f, 0.5f, 1.f}) {
			        std::vector<std::vector<double>> runs;
			        for (const int block : {128, 17, 3}) {
				        runs.push_back(pulses(220., u, 0.f, 8820, block));
			        }
			        expect(rms(std::span{runs[0]})).to_be_greater_than(1e-3);
			        expect(largest_difference(runs)).to_be_less_than(1e-5);
		        }
	        });

	    it(
	        "plays a pulse train at the note's pitch", _ {
		        for (const double hz : {82.4, 440., 1234.5}) {
			        const std::vector<double> out = pulses(hz, 0.f, 0.f, static_cast<int>(kSampleRate));
			        expect(pitch_error_cents(out, hz)).to_equal(0.);
		        }
	        });

	    it(
	        "takes the pulse train's DC off", _ {
		        // Above u = 0 the signs are random, so it's the mean on average that's taken off
		        for (const float u : {0.f, 0.5f, 1.f}) {
			        const std::vector<double> out = pulses(220., u, 1.f, static_cast<int>(kSampleRate));
			        double sum = 0.;
			        for (const double v : out) {
				        sum += v;
			        }
			        const double mean = sum / static_cast<double>(out.size());
			        expect(peak(out)).to_be_greater_than(1e-3);
			        expect(std::abs(mean)).to_be_less_than(1e-3 * peak(out));
		        }
	        });

	    it(
	        "turns a pulse train to velvet noise as timbre rises", _ {
		        // 441 Hz: a period of exactly 100 samples
		        const std::vector<double> steady = pulses(441., 0.f, 1.f, 22050);
		        const std::vector<double> velvet = pulses(441., 1.f, 1.f, 22050);
		        expect(autocorrelation(std::span{steady}.subspan(1000), 100)).to_be_greater_than(0.95);
		        expect(autocorrelation(std::span{velvet}.subspan(1000), 100)).to_be_less_than(0.3);
	        });

	    it(
	        "keeps a pulse train about as loud across colour", _ {
		        for (const float u : {0.f, 1.f}) {
			        std::vector<double> levels;
			        for (const float colour : {-1.f, 0.f, 1.f}) {
				        const std::vector<double> out = pulses(220., u, colour, 22050);
				        levels.push_back(rms(std::span{out}.subspan(1000)));
			        }
			        const auto [quietest, loudest] = std::minmax_element(levels.begin(), levels.end());
			        expect(20. * std::log10(*loudest / *quietest)).to_be_less_than(3.);
		        }
	        });

	    it(
	        "hardly saturates a pulse train", _ {
		        for (const float u : {0.f, 1.f}) {
			        for (const float colour : {-1.f, 0.f, 1.f}) {
				        const std::vector<double> out = pulses(220., u, colour, 22050);
				        // Half the ceiling at the Voice's gain, which is half of full scale
				        const auto over =
				            std::count_if(out.begin(), out.end(), [](double v) { return std::abs(v) > 0.25; });
				        expect(static_cast<double>(over)).to_be_less_than(0.01 * static_cast<double>(out.size()));
			        }
		        }
	        });

	    it(
	        "opens a note with a whole pulse", _ {
		        for (const float u : {0.f, 0.5f}) {
			        const std::vector<double> out = pulses(41., u, 1.f, static_cast<int>(kSampleRate));
			        const auto onset = std::max_element(out.begin(), out.begin() + 4,
			                                            [](double a, double b) { return std::abs(a) < std::abs(b); });
			        expect(std::abs(*onset)).to_be_greater_than(0.5 * peak(out));
			        // With no flips, upward
			        if (u == 0.f) {
				        expect(*onset).to_be_greater_than(0.);
			        }
		        }
	        });

	    it(
	        "stops a pulse train getting louder below 55 Hz", _ {
		        // Its level for its rate is held at 55 Hz's, so a lower note's pulses are no taller
		        const double at_55 = peak(pulses(55., 0.f, 1.f, static_cast<int>(kSampleRate)));
		        expect(at_55).to_be_greater_than(1e-3);
		        for (const double hz : {20., 8.2}) {
			        const std::vector<double> out = pulses(hz, 0.f, 1.f, static_cast<int>(kSampleRate));
			        expect(peak(out)).to_be_less_than(1.05 * at_55);
		        }
	        });

	    it(
	        "stays bounded on a very high pulse note", _ {
		        for (const float u : {0.f, 0.5f, 1.f}) {
			        const std::vector<double> out = pulses(15000., u, 0.f, 22050);
			        expect(all_finite(out)).to_be_true();
			        expect(peak(out)).to_be_less_than(0.6 + 1e-9);
		        }
	        });

	    it(
	        "holds a timbre that's out of range to its ends, and takes a NaN as a timbre it has", _ {
		        const float nan = std::numeric_limits<float>::quiet_NaN();
		        const auto same = [&](Exciter exciter, float timbre, float as) {
			        Voice given{exciter, Resonator::OFF, 220., 0.f, 0.f, timbre, 0.f};
			        Voice held{exciter, Resonator::OFF, 220., 0.f, 0.f, as, 0.f};
			        expect(given.render(1024) == held.render(1024)).to_be_true();
		        };
		        for (const Exciter exciter : {Exciter::NOISE, Exciter::PITCHED_NOISE, Exciter::PULSED}) {
			        same(exciter, -3.f, -1.f);
			        same(exciter, 3.f, 1.f);
			        same(exciter, nan, exciter == Exciter::NOISE ? 0.f : -1.f);
		        }
	        });

	    it(
	        "pins noise in bursts and at timbre 0, and a pluck", _ {
		        // Hashes of 8820 samples, in blocks of 128, so a change to what they sound like doesn't go unseen: new
		        // ones are fine if it's meant. All with no resonator, at 220 Hz, colour 0
		        struct Pinned {
			        Exciter type;
			        float timbre;
			        uint64_t hash;
		        };
		        constexpr std::array<Pinned, 6> kPinned{{
		            {Exciter::NOISE, -1.f, 0x55A0FCA3F8FC0765u},
		            {Exciter::NOISE, -0.5f, 0x6279C16EF19ECFE5u},
		            {Exciter::NOISE, 0.f, 0x887CCFC563D27C2Bu},
		            {Exciter::PLUCK, -1.f, 0x891F4772E7D6E7FAu},
		            {Exciter::PLUCK, 0.f, 0x5EEAF3E27632F0A0u},
		            {Exciter::PLUCK, 1.f, 0xDFED6F732669207Au},
		        }};
		        for (const Pinned& pinned : kPinned) {
			        Voice voice{pinned.type, Resonator::OFF, 220., 0.f, 0.f, pinned.timbre, 0.f};
			        const std::vector<double> out = voice.render(8820);
			        expect(hash_of(out)).to_equal(pinned.hash);
		        }
	        });

	    it(
	        "makes plain noise just as it would noise held for no time", _ {
		        for (const uint32_t threshold : {0u, 0x60000000u}) {
			        engine::ExciterState plain = engine::SourceState::starting(3).exciter;
			        engine::ExciterState held = plain;
			        bool same = true;
			        for (const int32_t n : {128, 37, 8, 1, 9, 16, 60}) {
				        alignas(16) std::array<float, engine::kMaxBlock> a{};
				        alignas(16) std::array<float, engine::kMaxBlock> b{};
				        engine::exciter_internal::plain_noise(n, plain, a.data(), threshold);
				        engine::exciter_internal::held_noise(n, held, b.data(), threshold, 0, 0, false);
				        same = same && std::equal(a.begin(), a.begin() + n, b.begin()) && plain.held == held.held
				               && std::ranges::equal(plain.noise, held.noise);
			        }
			        expect(same).to_be_true();
		        }
	        });

	    it(
	        "holds noise for about a period of the note at the top of its timbre", _ {
		        // Held for a period, it's steps at the note's rate, whose spectrum dips at every harmonic, the
		        // fundamental most: its power there is well under that halfway to its neighbours, where plain noise is
		        // about even. The holds' lengths vary, so the dip isn't a null. Averaged over quarter seconds
		        const auto fundamental_share = [](float timbre, int block = 128) {
			        constexpr int kStretch = 11025;
			        constexpr int kStretches = 32;
			        Voice voice{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f, timbre, 1.f};
			        const std::vector<double> out = voice.render(kStretch * kStretches, block);
			        double on = 0.;
			        double between = 0.;
			        for (int s = 0; s < kStretches; s++) {
				        const std::span<const double> stretch{out.data() + (s * kStretch), kStretch};
				        on += power_at(stretch, 220.);
				        between += 0.5 * (power_at(stretch, 110.) + power_at(stretch, 330.));
			        }
			        return on / between;
		        };
		        const double plain = fundamental_share(0.f);
		        expect(plain).to_be_greater_than(0.3);
		        // In any blocks: the noise loop runs whole eights, on past a block's end
		        for (const int block : {128, 20, 12, 7}) {
			        const double held = fundamental_share(1.f, block);
			        expect(held).to_be_less_than(0.5 * plain);
			        expect(held).to_be_greater_than(0.001 * plain);
		        }
	        });

	    it(
	        "holds noise for the same time in any blocks, and for varying times when its holds are jittered", _ {
		        constexpr double kPeriod = 44100. / 220.; // 200.45 samples
		        const auto kHold = static_cast<uint32_t>(4294967296. / kPeriod);
		        // Each hold's length, but for the first and the last, which the render cuts short
		        const auto holds = [](uint32_t hold, uint32_t jitter, int block) {
			        constexpr int kSamples = 40000;
			        engine::ExciterCoeffs coeffs{
			            .type = Exciter::NOISE, .length = 0, .step = 0.f, .threshold = 0, .pole = 0.f, .level = 1.f};
			        coeffs.hold = hold;
			        coeffs.hold_jitter = jitter;
			        const ExciterRender rendered = render_exciter_blocks(coeffs, kSamples, block);
			        std::vector<int> lengths;
			        int length = 0;
			        bool begun = false;
			        for (int i = 1; i < kSamples; i++) {
				        length++;
				        if (rendered.output[i] != rendered.output[i - 1]) {
					        if (begun) {
						        lengths.push_back(length);
					        }
					        begun = true;
					        length = 0;
				        }
			        }
			        return lengths;
		        };
		        for (const int block : {128, 20, 12, 7}) {
			        // No jitter: every hold the period, to a sample
			        const std::vector<int> even = holds(kHold, 0, block);
			        expect(*std::ranges::min_element(even)).to_equal(200);
			        expect(*std::ranges::max_element(even)).to_equal(201);
			        // A tenth of the step either way: from 1/1.1 to 1/0.9 of the period, and still the period on
			        // average
			        const std::vector<int> jittered = holds(kHold, kHold / 10, block);
			        const int shortest = *std::ranges::min_element(jittered);
			        const int longest = *std::ranges::max_element(jittered);
			        expect(shortest).to_be_greater_than(180);
			        expect(longest).to_be_less_than(225);
			        expect(longest - shortest).to_be_greater_than(25);
			        double sum = 0.;
			        for (const int length : jittered) {
				        sum += length;
			        }
			        expect(std::abs((sum / static_cast<double>(jittered.size())) - kPeriod)).to_be_less_than(4.);
		        }
	        });

	    it(
	        "keeps held noise about as loud as plain noise", _ {
		        for (const float colour : {-1.f, 0.f, 1.f}) {
			        const auto level = [colour](float timbre) {
				        Voice voice{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f, timbre, colour};
				        return rms(voice.render(88200));
			        };
			        const double plain = level(0.f);
			        for (const float timbre : {0.25f, 0.5f, 0.75f, 1.f}) {
				        expect(std::abs(20. * std::log10(level(timbre) / plain))).to_be_less_than(3.);
			        }
		        }
	        });

	    it(
	        "keeps thinned noise as loud as plain noise", _ {
		        for (const float colour : {-1.f, 0.f, 1.f}) {
			        // At the typical gain: at the Voice's own, half scale, a burst's peaks could clip at full scale
			        const auto level = [colour](float timbre) {
				        Voice voice{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f, timbre, colour};
				        return rms(voice.render(8 * 44100, 128, kTypicalGain));
			        };
			        const double plain = level(0.f);
			        for (const float timbre : {-0.25f, -0.5f}) {
				        expect(std::abs(20. * std::log10(level(timbre) / plain))).to_be_less_than(1.5);
			        }
			        // Down to the bottom, where the thinning takes 31 dB and there are few bursts to measure
			        for (const float timbre : {-0.75f, -1.f}) {
				        expect(std::abs(20. * std::log10(level(timbre) / plain))).to_be_less_than(3.);
			        }
		        }
	        });

	    it(
	        "widens the sparsest noise's clicks into bursts of noise, which needn't be as tall", _ {
		        // What other exciters may reach, at the typical gain
		        constexpr double kCeiling = 0x1p26 / 0x1p31;
		        const auto bottom = [](float colour) {
			        Voice voice{Exciter::NOISE, Resonator::OFF, 220., 0.f, 0.f, -1.f, colour};
			        return voice.render(8 * 44100, 128, kTypicalGain);
		        };
		        // As lone clicks, as loud, they'd be up to 4.6 times the ceiling
		        for (const float colour : {-1.f, 0.f, 1.f}) {
			        double peak = 0.;
			        for (const double v : bottom(colour)) {
				        peak = std::max(peak, std::abs(v));
			        }
			        expect(peak).to_be_less_than(2. * kCeiling);
		        }
		        // At the brightest colour the lowpass hardly smears them. About as many bursts as there'd be clicks,
		        // one in 4096 samples, each about 85 samples long (two that land together count as one)
		        const std::vector<double> out = bottom(1.f);
		        int bursts = 0;
		        int sounding = 0;
		        bool within = false;
		        for (const double v : out) {
			        const bool sounds = std::abs(v) > 0.05 * kCeiling;
			        bursts += (sounds && !within) ? 1 : 0;
			        sounding += sounds ? 1 : 0;
			        within = sounds;
		        }
		        expect(bursts).to_be_greater_than(50);
		        expect(bursts).to_be_less_than(130);
		        const double length = static_cast<double>(sounding) / bursts;
		        expect(length).to_be_greater_than(80.);
		        expect(length).to_be_less_than(95.);
	        });
    });

CPPSPEC_SPEC(physical_exciter)
