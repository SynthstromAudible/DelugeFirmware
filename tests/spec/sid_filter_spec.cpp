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

/// A sine's steady-state gain through @p filter, in dB (the filter's output gain, 1.5, included)
double gainDb(SidFilter filter, double hz) {
	constexpr double amplitude = 0.1 * 2147483647.;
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

describe sid_filter(
    "SID filter", $ {
	    it(
	        "turns the cutoff register into each chip's cutoff along reSID's curves, the 6581 dropping half way", _ {
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 0.f)).to_be_between(219.9f, 220.1f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 768.f)).to_be_between(1599.f, 1601.f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 1023.f)).to_be_between(5999.f, 6001.f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 1024.f)).to_be_between(4599.f, 4601.f);
		        expect(SidFilter::cutoffHz(Chip::MOS6581, 2047.f)).to_be_between(17999.f, 18001.f);
		        expect(SidFilter::cutoffHz(Chip::MOS8580, 0.f)).to_be_between(-0.1f, 0.1f);
		        expect(SidFilter::cutoffHz(Chip::MOS8580, 1024.f)).to_be_between(6499.f, 6501.f);
		        expect(SidFilter::cutoffHz(Chip::MOS8580, 2047.f)).to_be_between(12499.f, 12501.f);
		        // Between the points, rising: but for the 6581's drop
		        float last6581 = 0.f;
		        float last8580 = -1.f;
		        for (int fc = 0; fc <= 2047; fc++) {
			        const float a = SidFilter::cutoffHz(Chip::MOS6581, static_cast<float>(fc));
			        const float b = SidFilter::cutoffHz(Chip::MOS8580, static_cast<float>(fc));
			        if (fc != 1024) {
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
		        // FC 512: the 6581's 420 Hz, the 8580's 3300
		        const double knob = knobForRegister(512.);
		        const SidFilter low6581 = configured(Chip::MOS6581, knob, 0., 0);
		        expect(gainDb(low6581, 42.) - kOutputDb).to_be_between(-0.1, 0.1);
		        expect(gainDb(low6581, 420.) - kOutputDb).to_be_between(-3.3, -2.7);
		        expect(gainDb(low6581, 3360.) - gainDb(low6581, 1680.)).to_be_between(-13., -11.);
		        const SidFilter low8580 = configured(Chip::MOS8580, knob, 0., 0);
		        expect(gainDb(low8580, 3300.) - kOutputDb).to_be_between(-3.3, -2.7);
	        });

	    it(
	        "never closes on the 6581, and closes on the 8580", _ {
		        expect(gainDb(configured(Chip::MOS6581, 0., 0., 0), 100.) - kOutputDb).to_be_greater_than(-0.5);
		        expect(gainDb(configured(Chip::MOS8580, 0., 0., 0), 100.)).to_be_less_than(-60.);
	        });

	    it(
	        "peaks by the chip's Q at full resonance: 1.707, 4.6 dB", _ {
		        const SidFilter low = configured(Chip::MOS6581, knobForRegister(512.), 1., 0);
		        expect(gainDb(low, 420.) - kOutputDb).to_be_between(4.3, 4.9);
		        const SidFilter band = configured(Chip::MOS6581, knobForRegister(512.), 1., 2);
		        expect(gainDb(band, 420.) - kOutputDb).to_be_between(4.3, 4.9);
		        expect(gainDb(band, 42.) - kOutputDb).to_be_less_than(-15.);
		        expect(gainDb(band, 4200.) - kOutputDb).to_be_less_than(-15.);
	        });

	    it(
	        "mixes its outputs by Morph: highpass, notch, and all three", _ {
		        const double knob = knobForRegister(512.);
		        const SidFilter high = configured(Chip::MOS6581, knob, 0., 4);
		        expect(gainDb(high, 42.) - kOutputDb).to_be_less_than(-35.);
		        expect(gainDb(high, 8000.) - kOutputDb).to_be_between(-0.2, 0.2);
		        const SidFilter notch = configured(Chip::MOS6581, knob, 0., 5);
		        expect(gainDb(notch, 420.) - kOutputDb).to_be_less_than(-30.);
		        expect(gainDb(notch, 42.) - kOutputDb).to_be_between(-0.2, 0.2);
		        expect(gainDb(notch, 8000.) - kOutputDb).to_be_between(-0.2, 0.2);
		        // All three at Q 1 (res 0.293) is flat: (1 − s + s²) / (1 + s + s²), the chip's bandpass inverted,
		        // passes every frequency at the same level
		        const SidFilter all = configured(Chip::MOS6581, knob, 1. - 0.707, 6);
		        for (double hz : {42., 420., 4200.}) {
			        expect(gainDb(all, hz) - kOutputDb).to_be_between(-0.2, 0.2);
		        }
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
					        // Settled, not blown up: a quiet input brings it back near 0
					        std::vector<q31_t> quiet(4096, 0);
					        mono.filterMono(quiet.data(), quiet.data() + quiet.size());
					        expect(std::abs(static_cast<double>(quiet.back()))).to_be_less_than(1e6);
				        }
			        }
		        }
	        });
    });

} // namespace

CPPSPEC_SPEC(sid_filter)
