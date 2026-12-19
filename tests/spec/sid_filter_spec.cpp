#include "dsp/filter/sid_filter.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// The SID's filter (dsp/filter/sid_filter.h): the chips' cutoff curves as reSID has them, the knob running the cutoff
// register evenly, each output's response, the resonance's range, Morph's mixes, and the render loops (stable at every
// setting, stereo as mono per channel).

namespace {

using deluge::dsp::filter::SidFilter;
using Chip = SidFilter::Chip;

constexpr double kTau = 6.283185307179586;
constexpr double kSampleRate = 44100.;

/// The LPF frequency param's final value at knob position @p knob (0 to 50, fractions allowed): 4,000,000 at 25, an
/// octave every 50 / 11.2 of the knob (getExp())
q31_t frequencyAtKnob(double knob) {
	return static_cast<q31_t>(4000000. * std::exp2((knob - 25.) / 50. * 11.2));
}
/// The knob position for cutoff register @p fc
double knobForRegister(double fc) {
	return fc / 2047. * 50.;
}

/// Morph at the mix @p index of 7 (LP, LP+BP, BP, BP+HP, HP, HP+LP, all), as the param comes in: 0 to 2^29, which
/// Filter::configure() takes to 2^31
q31_t morphAt(int index) {
	return static_cast<q31_t>(static_cast<double>(1 << 29) * index / 6.);
}

/// The resonance param at the chip's res @p amount (0 to 1: res 0 to 15)
q31_t resonanceAt(double amount) {
	return static_cast<q31_t>(amount * static_cast<double>(1 << 29));
}

SidFilter configured(Chip chip, double knob, double resonance, int mix) {
	SidFilter filter;
	filter.reset(false);
	// No crossfade from dry, as in a FilterSet, which zeroes it
	filter.dryFade = 0.f;
	filter.configure(frequencyAtKnob(knob), resonanceAt(resonance),
	                 chip == Chip::MOS8580 ? FilterMode::SID_8580 : FilterMode::SID_6581, morphAt(mix), 0);
	return filter;
}

/// A full-level SID oscillator's peak, going into the filter, as a fraction of full scale
constexpr double kOscillatorPeak = 0.0162;

/// A sine's steady-state gain through @p filter, in dB (the filter's output gain, 1.5, included). Quiet by default, a
/// thousandth of one oscillator's level, where even closed down the 6581 is as good as linear
double gainDb(SidFilter filter, double hz, double level = kOscillatorPeak / 1024.) {
	const double amplitude = level * 2147483647.;
	std::vector<q31_t> block(128);
	double sumSquares = 0;
	int n = 0;
	for (int i = 0; i < 88192; i += 128) {
		for (int k = 0; k < 128; k++) {
			block[k] = static_cast<q31_t>(amplitude * std::sin(kTau * hz * (i + k) / kSampleRate));
		}
		filter.filterMono(block.data(), block.data() + block.size());
		if (i >= 44032) {
			for (q31_t y : block) {
				sumSquares += static_cast<double>(y) * y;
				n++;
			}
		}
	}
	return 20. * std::log10(std::sqrt(sumSquares / n) / (amplitude / std::sqrt(2.)));
}

constexpr double kOutputDb = 3.5218; // 20 log10(1.5)

/// A sine at @p hz (whole Hz) and @p level (of full scale) through @p filter, settled: its 2nd and 3rd harmonics'
/// levels against its fundamental's, in dB
struct Harmonics {
	double second;
	double third;
};
Harmonics harmonicsOf(SidFilter filter, double hz, double level) {
	const double amplitude = level * 2147483647.;
	std::vector<q31_t> block(128);
	std::vector<double> out;
	for (int i = 0; i < 88192; i += 128) {
		for (int k = 0; k < 128; k++) {
			block[k] = static_cast<q31_t>(amplitude * std::sin(kTau * hz * (i + k) / kSampleRate));
		}
		filter.filterMono(block.data(), block.data() + block.size());
		if (i >= 44032) {
			out.insert(out.end(), block.begin(), block.end());
		}
	}
	auto magnitude = [&](double f) {
		double re = 0;
		double im = 0;
		for (size_t n = 0; n < out.size(); n++) {
			re += out[n] * std::cos(kTau * f * n / kSampleRate);
			im += out[n] * std::sin(kTau * f * n / kSampleRate);
		}
		return std::hypot(re, im);
	};
	out.resize(44100); // a second exactly: whole cycles of whole-Hz sines, so nothing leaks between them
	const double fundamental = magnitude(hz);
	return {20. * std::log10(magnitude(2. * hz) / fundamental), 20. * std::log10(magnitude(3. * hz) / fundamental)};
}

describe sid_filter(
    "SID filter", $ {
	    it(
	        "turns the cutoff register into each chip's cutoff: the 6581's reSIDfp's, falling back every 128th step",
	        _ {
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 0.f)).to_be_between(289.9f, 290.1f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 352.f)).to_be_between(289.9f, 290.1f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 511.f)).to_be_between(2451.f, 2453.f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 512.f)).to_be_between(1903.f, 1905.f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 1023.f)).to_be_between(11294.f, 11296.f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 1024.f)).to_be_between(10146.f, 10148.f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 2047.f)).to_be_between(23399.f, 23401.f);
		        // Straight between its points
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 600.f)).to_be_between(3468.f, 3471.f);
		        expect(SidFilter::cutoffHz(Chip::MOS8580, 0.f)).to_be_between(-0.1f, 0.1f);
		        expect(SidFilter::cutoffHz(Chip::MOS8580, 1024.f)).to_be_between(6499.f, 6501.f);
		        expect(SidFilter::cutoffHz(Chip::MOS8580, 2047.f)).to_be_between(12499.f, 12501.f);
		        // Between the points, rising: but for the 6581 falling back at every 128th step
		        float last6581 = 0.f;
		        float last8580 = -1.f;
		        for (int fc = 0; fc <= 2047; fc++) {
			        const float a = SidFilter::cutoffHz(Chip::MOS6581, static_cast<float>(fc));
			        const float b = SidFilter::cutoffHz(Chip::MOS8580, static_cast<float>(fc));
			        if (fc % 128 != 0) {
				        expect(a).to_be_greater_than(last6581 - 0.01f);
			        }
			        expect(b).to_be_greater_than(last8580);
			        last6581 = a;
			        last8580 = b;
		        }
	        });

	    it(
	        "runs the cutoff register evenly across the knob, stopping at its ends beyond it", _ {
		        expect(SidFilter::cutoffRegister(frequencyAtKnob(0.))).to_be_between(0.f, 0.5f);
		        expect(SidFilter::cutoffRegister(frequencyAtKnob(25.))).to_be_between(1023.f, 1024.f);
		        expect(SidFilter::cutoffRegister(frequencyAtKnob(50.))).to_be_between(2046.5f, 2047.f);
		        expect(SidFilter::cutoffRegister(frequencyAtKnob(10.))).to_be_between(409.f, 410.f);
		        expect(SidFilter::cutoffRegister(frequencyAtKnob(-10.))).to_equal(0.f);
		        expect(SidFilter::cutoffRegister(frequencyAtKnob(60.))).to_equal(2047.f);
		        expect(SidFilter::cutoffRegister(0)).to_equal(0.f);
	        });

	    it(
	        "is a 12 dB lowpass at no resonance: flat below its cutoff, 3 dB down at it, 12 dB an octave above", _ {
		        // The 6581 at FC 200, 290 Hz; the 8580 at FC 512, 3300
		        const SidFilter low6581 = configured(Chip::MOS6581, knobForRegister(200.), 0., 0);
		        expect(gainDb(low6581, 29.) - kOutputDb).to_be_between(-0.1, 0.1);
		        expect(gainDb(low6581, 290.) - kOutputDb).to_be_between(-3.3, -2.7);
		        expect(gainDb(low6581, 2320.) - gainDb(low6581, 1160.)).to_be_between(-13., -11.);
		        const SidFilter low8580 = configured(Chip::MOS8580, knobForRegister(512.), 0., 0);
		        expect(gainDb(low8580, 3300.) - kOutputDb).to_be_between(-3.3, -2.7);
	        });

	    it(
	        "never closes on the 6581, and closes on the 8580", _ {
		        expect(gainDb(configured(Chip::MOS6581, 0., 0., 0), 100.) - kOutputDb).to_be_greater_than(-0.5);
		        expect(gainDb(configured(Chip::MOS8580, 0., 0., 0), 100.)).to_be_less_than(-60.);
	        });

	    it(
	        "resonates mildly on the 6581 (reSID 0.16) and more strongly on the 8580 (reSID 1.0)", _ {
		        expect(SidFilter::resonanceQ(Chip::MOS6581, 0.f)).to_be_between(0.706f, 0.708f);
		        expect(SidFilter::resonanceQ(Chip::MOS6581, 1.f)).to_be_between(1.706f, 1.708f);
		        expect(SidFilter::resonanceQ(Chip::MOS8580, 0.f)).to_be_between(0.706f, 0.708f); // 2^-0.5
		        expect(SidFilter::resonanceQ(Chip::MOS8580, 4.f / 15.f)).to_be_between(0.999f, 1.001f);
		        expect(SidFilter::resonanceQ(Chip::MOS8580, 1.f)).to_be_between(2.59f, 2.60f); // 2^(11/8)
		        // At full resonance the 8580's lowpass peaks by its Q, 8.3 dB
		        const SidFilter low8580 = configured(Chip::MOS8580, knobForRegister(512.), 1., 0);
		        expect(gainDb(low8580, 3300.) - kOutputDb).to_be_between(8.0, 8.6);
	        });

	    it(
	        "peaks by the chip's Q at full resonance: 1.707, 4.6 dB", _ {
		        const SidFilter low = configured(Chip::MOS6581, knobForRegister(200.), 1., 0);
		        expect(gainDb(low, 290.) - kOutputDb).to_be_between(4.3, 4.9);
		        const SidFilter band = configured(Chip::MOS6581, knobForRegister(200.), 1., 2);
		        expect(gainDb(band, 290.) - kOutputDb).to_be_between(4.3, 4.9);
		        expect(gainDb(band, 29.) - kOutputDb).to_be_less_than(-15.);
		        expect(gainDb(band, 2900.) - kOutputDb).to_be_less_than(-15.);
	        });

	    it(
	        "mixes its outputs by Morph: highpass, notch, and all three", _ {
		        const double knob = knobForRegister(200.); // 290 Hz
		        const SidFilter high = configured(Chip::MOS6581, knob, 0., 4);
		        expect(gainDb(high, 29.) - kOutputDb).to_be_less_than(-35.);
		        expect(gainDb(high, 8000.) - kOutputDb).to_be_between(-0.2, 0.2);
		        const SidFilter notch = configured(Chip::MOS6581, knob, 0., 5);
		        expect(gainDb(notch, 290.) - kOutputDb).to_be_less_than(-30.);
		        expect(gainDb(notch, 29.) - kOutputDb).to_be_between(-0.2, 0.2);
		        expect(gainDb(notch, 8000.) - kOutputDb).to_be_between(-0.2, 0.2);
		        // All three at Q 1 (res 0.293) is flat: (1 − s + s²) / (1 + s + s²), the chip's bandpass inverted,
		        // passes every frequency at the same level
		        const SidFilter all = configured(Chip::MOS6581, knob, 1. - 0.707, 6);
		        for (double hz : {29., 290., 2900.}) {
			        expect(gainDb(all, hz) - kOutputDb).to_be_between(-0.2, 0.2);
		        }
	        });

	    it(
	        "distorts on the 6581 as reSIDfp's does: more closed down and louder, and not on the 8580", _ {
		        // Cutoffs on the 6581's curve: wide open (23 kHz), about 3.5 kHz, about 900 Hz
		        const double open = 50.;
		        const double middle = knobForRegister(600.);
		        const double low = knobForRegister(418.);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 600.f)).to_be_between(3300.f, 3700.f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 418.f)).to_be_between(850.f, 950.f);
		        auto at = [](double knob, double voices) {
			        return harmonicsOf(configured(Chip::MOS6581, knob, 0., 0), 220., voices * kOscillatorPeak);
		        };
		        const Harmonics openOne = at(open, 1.);
		        const Harmonics middleOne = at(middle, 1.);
		        const Harmonics middleTwo = at(middle, 2.);
		        const Harmonics lowOne = at(low, 1.);
		        // One full-level voice: reSIDfp's 6581 gives about −57, −32 and −21 dB in its 2nd harmonic at these
		        // cutoffs, and its 3rd lower; this fit −46, −35 and −18 (its 3rd −76, −39, −29)
		        expect(openOne.second).to_be_between(-52., -40.);
		        expect(openOne.third).to_be_less_than(-55.);
		        expect(middleOne.second).to_be_between(-40., -28.);
		        expect(lowOne.second).to_be_between(-26., -12.);
		        expect(lowOne.third).to_be_between(-40., -20.);
		        // Louder: more
		        expect(middleTwo.second).to_be_greater_than(middleOne.second + 6.);
		        // Quiet: as good as clean
		        const Harmonics quiet = at(open, 1. / 32.);
		        expect(quiet.second).to_be_less_than(-60.);
		        // The 8580: clean, closed down and loud
		        const Harmonics clean = harmonicsOf(configured(Chip::MOS8580, low, 0., 0), 220., 2. * kOscillatorPeak);
		        expect(clean.second).to_be_less_than(-80.);
		        expect(clean.third).to_be_less_than(-80.);
	        });

	    it(
	        "carries on at the same level when switched between chips", _ {
		        // A held 110 Hz sine through the 6581, then the same filter switched to the 8580 and back
		        SidFilter filter = configured(Chip::MOS6581, knobForRegister(1500.), 0., 0);
		        const double amplitude = kOscillatorPeak / 4. * 2147483647.;
		        std::vector<q31_t> block(128);
		        double lastPeak = 0;
		        double largestStep = 0;
		        q31_t last = 0;
		        for (int i = 0; i < 128 * 300; i += 128) {
			        if (i == 128 * 100 || i == 128 * 200) {
				        filter.configure(frequencyAtKnob(knobForRegister(1500.)), 0,
				                         i == 128 * 100 ? FilterMode::SID_8580 : FilterMode::SID_6581, morphAt(0), 0);
			        }
			        for (int k = 0; k < 128; k++) {
				        block[k] = static_cast<q31_t>(amplitude * std::sin(kTau * 110. * (i + k) / kSampleRate));
			        }
			        filter.filterMono(block.data(), block.data() + block.size());
			        for (q31_t y : block) {
				        if (i > 128 * 50) {
					        largestStep = std::max(largestStep, std::abs(static_cast<double>(y) - last));
					        lastPeak = std::max(lastPeak, std::abs(static_cast<double>(y)));
				        }
				        last = y;
			        }
		        }
		        // A 110 Hz sine moves at most 2π · 110 / 44100 of its peak a sample: the switches add no jump
		        expect(largestStep).to_be_less_than(lastPeak * kTau * 110. / kSampleRate * 1.5);
	        });

	    it(
	        "crossfades between neighbouring mixes", _ {
		        const SidFilter::Mix lowBand = SidFilter::mixAt(1.f / 6.f);
		        expect(lowBand.low).to_be_between(0.999f, 1.001f);
		        expect(lowBand.band).to_be_between(0.999f, 1.001f);
		        expect(lowBand.high).to_be_between(-0.001f, 0.001f);
		        const SidFilter::Mix between = SidFilter::mixAt(0.25f); // half way from LP+BP to BP
		        expect(between.low).to_be_between(0.499f, 0.501f);
		        expect(between.band).to_be_between(0.999f, 1.001f);
		        const SidFilter::Mix last = SidFilter::mixAt(1.f);
		        expect(last.low + last.band + last.high).to_be_between(2.999f, 3.001f);
	        });

	    it(
	        "stays stable and bounded at every setting, at full scale, and renders stereo as mono per channel", _ {
		        for (Chip chip : {Chip::MOS6581, Chip::MOS8580}) {
			        for (double knob : {0., 25., 50.}) {
				        for (int mix = 0; mix <= 6; mix++) {
					        SidFilter mono = configured(chip, knob, 1., mix);
					        SidFilter stereo = mono;
					        std::vector<q31_t> monoBlock(128);
					        std::vector<q31_t> stereoBlock(256);
					        bool same = true;
					        for (int block = 0; block < 200; block++) {
						        for (int k = 0; k < 128; k++) {
							        const q31_t x = ((block * 128 + k) / 37) % 2 == 0 ? INT32_MAX : INT32_MIN;
							        monoBlock[k] = x;
							        stereoBlock[2 * k] = x;
							        stereoBlock[(2 * k) + 1] = x;
						        }
						        mono.filterMono(monoBlock.data(), monoBlock.data() + monoBlock.size());
						        stereo.filterStereo(stereoBlock.data(), stereoBlock.data() + stereoBlock.size());
						        for (int k = 0; k < 128; k++) {
							        same = same && monoBlock[k] == stereoBlock[2 * k]
							               && monoBlock[k] == stereoBlock[(2 * k) + 1];
						        }
					        }
					        expect(same).to_be_true();
					        // Settled, not blown up: a quiet input brings it back near 0. Driven this hard (a
					        // full-scale square, some 60 voices' worth), the 6581 takes a while: its integrators drain
					        // slowly, their inputs limited, and its DC blocker lets go of an offset over about 50 ms
					        std::vector<q31_t> quiet(32768, 0);
					        mono.filterMono(quiet.data(), quiet.data() + quiet.size());
					        expect(std::abs(static_cast<double>(quiet.back()))).to_be_less_than(1e6);
				        }
			        }
		        }
	        });
    });

} // namespace

CPPSPEC_SPEC(sid_filter)
