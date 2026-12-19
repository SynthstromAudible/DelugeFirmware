#include "dsp/fixed/osc/sid/oscillator.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

// The SID oscillators (src/dsp/fixed/osc/sid) against a model of the chip written here from reSID's formulas, in
// continuous time: each oscillator's phase at any moment, a sync's restart and a ring's flip exactly where they fall.
//  - Unsmoothed, read at each sample, it's what the oscillators play without band limiting, to the bit (but a sync's
//    restart, which the engine places in float: a step of the 12 bits at most)
//  - Smoothed by a triangle two samples wide it's what a polyBLEP makes of each jump. Band limited, they must be close
//    to that; without, they mustn't (so the check can tell)

namespace {

namespace sid = deluge::dsp::fixed::sid;
using sid::Chip;
using sid::Wave;

constexpr double kTwo32 = 4294967296.0;

/// One oscillator, as the model and the engine both take it
struct Osc {
	Wave wave = Wave::SAW;
	Chip chip = Chip::MOS6581;
	uint32_t increment = 0;
	uint32_t pulse_width = 2048;
	bool ring = false;
	uint32_t start = 0; ///< Its phase at the held sample, before the first
	bool heard = true;
};

/// A pair, oscillator 1 maybe synced to oscillator 0
struct Pair {
	Osc osc[2];
	bool sync = false;
	bool present[2] = {true, false};
};

// ---- The model ----

/// @p wave's 12 bits at a phase (as a 24-bit accumulator's value), from reSID's WaveformGenerator
uint32_t chip_output(const Osc& osc, uint32_t accumulator, bool ring_bit, uint32_t noise) {
	const sid::CombinedWaves& waves = sid::combined_waves(osc.chip);
	const uint32_t msb = (ring_bit ? accumulator ^ 0x800000 : accumulator) & 0x800000;
	const uint32_t triangle = ((msb != 0 ? ~accumulator : accumulator) >> 11) & 0xFFF;
	const uint32_t saw = accumulator >> 12;
	const uint32_t pulse = saw >= osc.pulse_width ? 0xFFF : 0;
	switch (osc.wave) {
	case Wave::TRIANGLE:
		return triangle;
	case Wave::SAW:
		return saw;
	case Wave::PULSE:
		return pulse;
	case Wave::NOISE:
		return ((noise & 0x400000) >> 11) | ((noise & 0x100000) >> 10) | ((noise & 0x010000) >> 7)
		       | ((noise & 0x002000) >> 5) | ((noise & 0x000800) >> 4) | ((noise & 0x000080) >> 1)
		       | ((noise & 0x000010) << 1) | ((noise & 0x000004) << 2);
	case Wave::SAW_TRIANGLE:
		return waves.saw_triangle.at(saw) << 4;
	case Wave::PULSE_TRIANGLE:
		return (waves.pulse_triangle.at(triangle >> 1) << 4) & pulse;
	case Wave::PULSE_SAW:
		return (waves.pulse_saw.at(saw) << 4) & pulse;
	case Wave::PULSE_SAW_TRIANGLE:
		return (waves.pulse_saw_triangle.at(saw) << 4) & pulse;
	}
	return 0;
}

/// Oscillator 0's phase at time @p t (in samples: the held sample is at 0), in cycles, unwrapped
double first_cycles(const Pair& pair, double t) {
	return (pair.osc[0].start / kTwo32) + (t * pair.osc[0].increment / kTwo32);
}

/// Oscillator 1's phase at time @p t, in cycles from 0 to 1: restarted at the last rise of oscillator 0's top bit
/// (its phase passing k + ½) since the start, if synced
double second_phase(const Pair& pair, double t) {
	const double own = (pair.osc[1].start / kTwo32) + (t * pair.osc[1].increment / kTwo32);
	if (pair.sync && pair.present[0] && pair.osc[0].increment != 0) {
		const double master = first_cycles(pair, t);
		const double last_rise = std::floor(master - 0.5) + 0.5; // the last k + ½ at or before it
		const double at = (last_rise - first_cycles(pair, 0.)) * kTwo32 / pair.osc[0].increment;
		if (at > 0.) {
			const double run = (t - at) * pair.osc[1].increment / kTwo32;
			return run - std::floor(run);
		}
	}
	return own - std::floor(own);
}

double phase_of(const Pair& pair, int s, double t) {
	if (s == 0) {
		const double cycles = first_cycles(pair, t);
		return cycles - std::floor(cycles);
	}
	return second_phase(pair, t);
}

/// Oscillator @p s's output at time @p t, less its mean, in units of half the 12 bits' range (a saw is ±1)
double model(const Pair& pair, int s, double t, uint32_t noise = 0) {
	const Osc& osc = pair.osc[s];
	const auto accumulator = static_cast<uint32_t>(phase_of(pair, s, t) * 16777216.0) & 0xFFFFFF;
	bool ring_bit = false;
	if (osc.ring && pair.present[1 - s]) {
		ring_bit = phase_of(pair, 1 - s, t) >= 0.5;
	}
	const double value = chip_output(osc, accumulator, ring_bit, noise);
	return (value - sid::wave_mean(osc.wave, osc.chip, osc.pulse_width)) / 2048.;
}

/// The model smoothed by a triangle two samples wide, centred on @p t: what a polyBLEP makes of its jumps
double smoothed(const Pair& pair, int s, double t) {
	constexpr int kSteps = 400;
	double sum = 0.;
	double weights = 0.;
	for (int k = -kSteps + 1; k < kSteps; k++) {
		const double tau = static_cast<double>(k) / kSteps;
		const double weight = 1. - std::abs(tau);
		sum += weight * model(pair, s, t + tau);
		weights += weight;
	}
	return sum / weights;
}

/// The model averaged over the sample before @p t: what a combined wave's band limiting makes of it
double averaged(const Pair& pair, int s, double t) {
	constexpr int kSteps = 2000;
	double sum = 0.;
	for (int k = 0; k < kSteps; k++) {
		sum += model(pair, s, t - ((k + 0.5) / kSteps));
	}
	return sum / kSteps;
}

// ---- The engine ----

/// What render() gives: each oscillator's output on its own, and the mix
struct Rendered {
	std::vector<double> mix;
};

/// The engine's output for @p samples samples, in blocks of @p block, at a gain where the result's ±1 is a saw's
/// full scale
Rendered render(const Pair& pair, int samples, bool band_limit, int block = 128) {
	constexpr float kGain = 0x1p24f;
	std::array<sid::OscillatorState, 2> states{sid::OscillatorState::starting_at(pair.osc[0].start),
	                                           sid::OscillatorState::starting_at(pair.osc[1].start)};
	std::array<sid::OscillatorSetup, 2> setups{};
	std::array<const sid::OscillatorSetup*, 2> pointers{};
	for (int s = 0; s < 2; s++) {
		const Osc& osc = pair.osc[s];
		setups[s] = {.wave = osc.wave,
		             .chip = osc.chip,
		             .increment = osc.increment,
		             .pulse_width = osc.pulse_width,
		             .ring = osc.ring,
		             .band_limit = band_limit,
		             .gain_start = osc.heard ? kGain : 0.f,
		             .gain_end = osc.heard ? kGain : 0.f,
		             .state = &states[s]};
		pointers[s] = pair.present[s] ? &setups[s] : nullptr;
	}
	static sid::Scratch scratch;
	// Room past the end for a last vector written whole
	std::vector<int32_t> out(samples + 3);
	for (int done = 0; done < samples;) {
		const int n = std::min(block, samples - done);
		sid::render_pair(pointers, pair.sync, std::span<int32_t>{out.data() + done, static_cast<size_t>(n)},
		                 sid::Output::REPLACE, scratch);
		done += n;
	}
	Rendered rendered;
	for (int i = 0; i < samples; i++) {
		rendered.mix.push_back(out[i] / static_cast<double>(kGain));
	}
	return rendered;
}

/// The model of the pair's heard oscillators at each output sample (output sample j is the oscillators' sample at
/// time j: one late), band limited (smoothed, or for a combined wave averaged) or not. Sample 0 is the held sample,
/// which starts at 0, so it's left out of checks
std::vector<double> modelled(const Pair& pair, int samples, bool band_limited) {
	std::vector<double> out;
	for (int j = 0; j < samples; j++) {
		double sum = 0.;
		for (int s = 0; s < 2; s++) {
			if (pair.present[s] && pair.osc[s].heard) {
				if (!band_limited) {
					sum += model(pair, s, j);
				}
				else if (sid::is_combined(pair.osc[s].wave)) {
					sum += averaged(pair, s, j);
				}
				else {
					sum += smoothed(pair, s, j);
				}
			}
		}
		out.push_back(sum);
	}
	return out;
}

/// The worst difference from sample @p from on
double worst(const std::vector<double>& a, const std::vector<double>& b, int from = 2) {
	double result = 0.;
	for (size_t j = from; j < a.size(); j++) {
		result = std::max(result, std::abs(a[j] - b[j]));
	}
	return result;
}

uint32_t increment_for(double cycles_per_sample) {
	return static_cast<uint32_t>(cycles_per_sample * kTwo32);
}

Pair single(Wave wave, double cycles_per_sample, Chip chip = Chip::MOS6581, uint32_t pulse_width = 2048) {
	Pair pair;
	pair.osc[0] = {.wave = wave,
	               .chip = chip,
	               .increment = increment_for(cycles_per_sample),
	               .pulse_width = pulse_width,
	               .start = 0x12345678};
	return pair;
}

constexpr std::array kAllWaves{
    Wave::TRIANGLE,          Wave::SAW, Wave::PULSE, Wave::SAW_TRIANGLE, Wave::PULSE_TRIANGLE, Wave::PULSE_SAW,
    Wave::PULSE_SAW_TRIANGLE};

/// The reference noise register: stepped once each time the accumulator's bit 19 rises, as reSID's clock() does, for
/// a phase that moves by @p increment a sample
std::vector<double> noise_reference(uint32_t start, uint32_t increment, int samples) {
	// The bit rises at phases k·2^28 + 2^27: count them on the unwrapped phase
	const auto rises_up_to = [](int64_t phase) {
		const int64_t shifted = phase - 0x08000000;
		return shifted >= 0 ? shifted / 0x10000000 : -((-shifted + 0x0FFFFFFF) / 0x10000000);
	};
	uint32_t noise = sid::OscillatorState::kNoiseSeed;
	int64_t phase = start;
	std::vector<double> out{0.};
	const Osc osc{.wave = Wave::NOISE};
	for (int j = 1; j < samples; j++) {
		const int64_t next = phase + increment;
		for (int64_t step = rises_up_to(phase); step < rises_up_to(next); step++) {
			const uint32_t bit0 = ((noise >> 22) ^ (noise >> 17)) & 1;
			noise = ((noise << 1) & 0x7FFFFF) | bit0;
		}
		phase = next;
		out.push_back((chip_output(osc, 0, false, noise) - 2040.) / 2048.);
	}
	return out;
}

} // namespace

describe sid_oscillator(
    "SID oscillators", $ {
	    it(
	        "play every wave as the chip's 12 bits less their mean, without band limiting", _ {
		        for (const Chip chip : {Chip::MOS6581, Chip::MOS8580}) {
			        for (const Wave wave : kAllWaves) {
				        for (const uint32_t pulse_width : {0u, 700u, 2048u, 3900u}) {
					        const Pair pair = single(wave, 0.0137, chip, pulse_width);
					        expect(worst(render(pair, 600, false).mix, modelled(pair, 600, false)))
					            .to_be_less_than(1e-6);
				        }
			        }
		        }
	        });

	    it(
	        "step the noise register as the chip does, several times a sample at high notes", _ {
		        for (const double cycles : {0.0003, 0.01, 0.2, 0.49}) {
			        Pair pair = single(Wave::NOISE, cycles);
			        const auto reference = noise_reference(pair.osc[0].start, pair.osc[0].increment, 3000);
			        expect(worst(render(pair, 3000, true).mix, reference)).to_be_less_than(1e-6);
		        }
	        });

	    it(
	        "take each wave's DC off at any pulse width", _ {
		        for (const Chip chip : {Chip::MOS6581, Chip::MOS8580}) {
			        for (const Wave wave : kAllWaves) {
				        for (const uint32_t pulse_width : {0u, 1u, 63u, 64u, 1000u, 2048u, 4095u}) {
					        // Whole cycles, each reading every one of the 4096 positions once: the combined waves are
					        // spiky
					        const Pair pair = single(wave, 1. / 4096., chip, pulse_width);
					        const auto out = render(pair, 8 * 4096 + 1, false).mix;
					        double sum = 0.;
					        for (size_t j = 1; j < out.size(); j++) {
						        sum += out[j];
					        }
					        expect(std::abs(sum / (out.size() - 1))).to_be_less_than(1e-3);
				        }
			        }
		        }
	        });

	    it(
	        "hard sync oscillator 1 to oscillator 0's top bit", _ {
		        for (const Wave wave : {Wave::SAW, Wave::PULSE, Wave::TRIANGLE, Wave::PULSE_SAW}) {
			        Pair pair;
			        pair.present[1] = true;
			        pair.sync = true;
			        pair.osc[0] = {
			            .wave = Wave::SAW, .increment = increment_for(0.0071), .start = 0x9ABCDEF0, .heard = false};
			        pair.osc[1] = {
			            .wave = wave, .increment = increment_for(0.0213), .pulse_width = 1500, .start = 0x0F000000};
			        // A restart's place is worked out in float, so the 12 bits can be a step out just after one
			        expect(worst(render(pair, 2000, false).mix, modelled(pair, 2000, false)))
			            .to_be_less_than(1.5 / 2048.);
		        }
	        });

	    it(
	        "ring modulate either oscillator's triangle by the other's top bit, silent or not", _ {
		        for (const Wave wave : {Wave::TRIANGLE, Wave::PULSE_TRIANGLE}) {
			        for (const bool modulator_heard : {false, true}) {
				        Pair pair;
				        pair.present[1] = true;
				        pair.osc[0] = {
				            .wave = wave, .increment = increment_for(0.0113), .pulse_width = 900, .ring = true};
				        pair.osc[1] = {.wave = Wave::SAW,
				                       .increment = increment_for(0.0291),
				                       .start = 0x40000000,
				                       .heard = modulator_heard};
				        expect(worst(render(pair, 1500, false).mix, modelled(pair, 1500, false))).to_be_less_than(1e-6);
				        std::swap(pair.osc[0], pair.osc[1]); // and oscillator 1 by oscillator 0
				        expect(worst(render(pair, 1500, false).mix, modelled(pair, 1500, false))).to_be_less_than(1e-6);
			        }
		        }
		        // The other waves don't read the triangle, so ring modulation leaves them be
		        Pair saw = single(Wave::PULSE_SAW, 0.0113);
		        saw.present[1] = true;
		        saw.osc[1] = {.wave = Wave::SAW, .increment = increment_for(0.0291), .heard = false};
		        const auto plain = render(saw, 800, true).mix;
		        saw.osc[0].ring = true;
		        expect(worst(render(saw, 800, true).mix, plain, 0)).to_equal(0.0);
	        });

	    it(
	        "band limit each jump: the wrap, the pulse, a sync's restart, a ring's flip", _ {
		        std::vector<Pair> pairs;
		        pairs.push_back(single(Wave::SAW, 0.0311));
		        pairs.push_back(single(Wave::PULSE, 0.0311, Chip::MOS6581, 1100));
		        Pair synced;
		        synced.present[1] = true;
		        synced.sync = true;
		        synced.osc[0] = {.wave = Wave::SAW, .increment = increment_for(0.0123), .heard = false};
		        synced.osc[1] = {.wave = Wave::SAW, .increment = increment_for(0.0377), .start = 0x30000000};
		        pairs.push_back(synced);
		        synced.osc[1].wave = Wave::PULSE;
		        pairs.push_back(synced);
		        Pair ringing;
		        ringing.present[1] = true;
		        ringing.osc[0] = {.wave = Wave::TRIANGLE, .increment = increment_for(0.0071), .ring = true};
		        ringing.osc[1] = {.wave = Wave::SAW, .increment = increment_for(0.0219), .heard = false};
		        pairs.push_back(ringing);
		        for (const Pair& pair : pairs) {
			        const auto reference = modelled(pair, 700, true);
			        // Away from its jumps, smoothing a wave changes it by up to the triangle kernel's reach over the
			        // wave's own turns and 12-bit steps: well under this
			        expect(worst(render(pair, 700, true).mix, reference)).to_be_less_than(0.05);
			        // While the plain jumps are whole steps
			        expect(worst(render(pair, 700, false).mix, reference)).to_be_greater_than(0.3);
		        }
	        });

	    it(
	        "average the combined waves over each sample's stretch, so their tables' fine detail can't click", _ {
		        std::vector<Pair> pairs;
		        for (const Chip chip : {Chip::MOS6581, Chip::MOS8580}) {
			        for (const Wave wave :
			             {Wave::SAW_TRIANGLE, Wave::PULSE_TRIANGLE, Wave::PULSE_SAW, Wave::PULSE_SAW_TRIANGLE}) {
				        pairs.push_back(single(wave, 0.0311, chip, 2600));
				        pairs.push_back(single(wave, 0.0029, chip, 700));  // a stretch of a few entries
				        pairs.push_back(single(wave, 0.00007, chip, 700)); // under an entry
				        Pair synced;
				        synced.present[1] = true;
				        synced.sync = true;
				        synced.osc[0] = {.wave = Wave::SAW, .increment = increment_for(0.0123), .heard = false};
				        synced.osc[1] = {
				            .wave = wave, .chip = chip, .increment = increment_for(0.0377), .pulse_width = 1300};
				        pairs.push_back(synced);
			        }
			        Pair ringing;
			        ringing.present[1] = true;
			        ringing.osc[0] = {.wave = Wave::PULSE_TRIANGLE,
			                          .chip = chip,
			                          .increment = increment_for(0.0171),
			                          .pulse_width = 900,
			                          .ring = true};
			        ringing.osc[1] = {.wave = Wave::SAW, .increment = increment_for(0.0419), .heard = false};
			        pairs.push_back(ringing);
		        }
		        for (const Pair& pair : pairs) {
			        // The model's average is a sum of 2000 points, which over a stretch of 127 entries is a few
			        // hundredths of an entry out at each of their steps: the engine's is exact
			        expect(worst(render(pair, 700, true).mix, modelled(pair, 700, true))).to_be_less_than(3e-3);
		        }
		        // While read at a point, the 8580's pulse+saw (a dip one entry wide in its high part) clicks now and
		        // then
		        const Pair spiky = single(Wave::PULSE_SAW, 0.0311, Chip::MOS8580, 2600);
		        expect(worst(render(spiky, 700, false).mix, modelled(spiky, 700, true))).to_be_greater_than(0.3);
	        });

	    it(
	        "come out the same however a run is split into blocks", _ {
		        Pair pair;
		        pair.present[1] = true;
		        pair.sync = true;
		        pair.osc[0] = {.wave = Wave::PULSE_TRIANGLE,
		                       .increment = increment_for(0.0123),
		                       .pulse_width = 1000,
		                       .ring = true};
		        pair.osc[1] = {.wave = Wave::SAW, .increment = increment_for(0.0377)};
		        const auto whole = render(pair, 1000, true, 128).mix;
		        for (const int block : {1, 7, 64, 100}) {
			        expect(worst(render(pair, 1000, true, block).mix, whole, 0)).to_equal(0.0);
		        }
		        // And a block longer than kMaxBlock is split inside
		        expect(worst(render(pair, 1000, true, 1000).mix, whole, 0)).to_equal(0.0);
	        });

	    it(
	        "add to the output or overwrite it, and write nothing but zeros with nothing heard", _ {
		        std::array<sid::OscillatorState, 2> states{};
		        const sid::OscillatorSetup setup{.wave = Wave::SAW,
		                                         .chip = Chip::MOS6581,
		                                         .increment = increment_for(0.01),
		                                         .pulse_width = 2048,
		                                         .ring = false,
		                                         .band_limit = true,
		                                         .gain_start = 0x1p20f,
		                                         .gain_end = 0x1p20f,
		                                         .state = &states[0]};
		        static sid::Scratch scratch;
		        // A length that's a multiple of 4, and one that isn't: each with room past it for a last vector
		        for (const size_t length : {64u, 61u}) {
			        states[0] = {};
			        std::vector<int32_t> replaced(length + 3, 12345);
			        sid::render_pair({&setup, nullptr}, false, std::span{replaced.data(), length}, sid::Output::REPLACE,
			                         scratch);
			        states[0] = {};
			        std::vector<int32_t> added(length + 3, 12345);
			        sid::render_pair({&setup, nullptr}, false, std::span{added.data(), length}, sid::Output::ADD,
			                         scratch);
			        bool all_added = true;
			        for (size_t i = 0; i < length; i++) {
				        all_added = all_added && added[i] == replaced[i] + 12345;
			        }
			        expect(all_added).to_be_true();
		        }

		        sid::OscillatorSetup silent = setup;
		        silent.gain_start = silent.gain_end = 0.f;
		        std::vector<int32_t> cleared(64, 12345);
		        sid::render_pair({&silent, nullptr}, false, cleared, sid::Output::REPLACE, scratch);
		        expect(std::ranges::all_of(cleared, [](int32_t v) { return v == 0; })).to_be_true();
	        });
    });

CPPSPEC_SPEC(sid_oscillator)
