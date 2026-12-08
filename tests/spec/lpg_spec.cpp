#include "dsp/filter/lpg.h"
#include "dsp/filter/lpg_kernel.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// The vactrol lowpass gate (dsp/filter/lpg_kernel.h): a lowpass of the right shape, the knob mappings, the cell's
// dynamics, the combo knob, and the output loops (the same to the bit as the stages and the VCA one after the other,
// stereo as mono per channel, no wraparound at full scale). Its mappings are tuned by ear, so the checks are loose.

namespace {

namespace kernel = deluge::dsp::filter::lpg;

constexpr double kTau = 6.283185307179586;
constexpr double kSampleRate = 44100.;

/// The LPF frequency param's value for a cutoff in Hz (linear in Hz: 2^26 = 20.2 kHz), and back
float paramForHz(double hz) {
	return static_cast<float>(kTau / 2. * hz / kSampleRate / 0.0225 * 1048576.);
}
double hzForParam(float param) {
	return param / 1048576. * 0.0225 / (kTau / 2.) * kSampleRate;
}

/// A sine's steady-state gain through the stages at a fixed coefficient, in dB
double gainDb(q31_t coefficient, double hz) {
	kernel::Running running{{0, 0}, {0, 0}, coefficient, 0};
	constexpr double amplitude = 0.25 * 2147483647.;
	double sumSquares = 0;
	for (int i = 0; i < 88200; i++) {
		const auto x = static_cast<q31_t>(amplitude * std::sin(kTau * hz * i / kSampleRate));
		const q31_t y = running.mono(x) << 1;
		if (i >= 44100) {
			sumSquares += static_cast<double>(y) * y;
		}
	}
	return 20. * std::log10(std::sqrt(sumSquares / 44100.) / (amplitude / std::sqrt(2.)));
}

/// How many samples a cell takes to go from `from` past `to` under a steady light, in renders of 128
int samplesToReach(float from, float to, float light, const kernel::Speed& speed) {
	float cell = from;
	int samples = 0;
	while (((to < from) ? (cell > to) : (cell < to)) && samples < 10 * 44100) {
		cell = kernel::stepCell(cell, light, speed, 128);
		samples += 128;
	}
	return samples;
}

q31_t q31(double x) {
	return static_cast<q31_t>(std::clamp(x, -1., 1.) * 2147483647.);
}

describe lpg(
    "Lowpass gate", $ {
	    it(
	        "is a 12 dB lowpass: flat below its cutoff, about 3 dB down at it, steep above, and fully open at the top",
	        _ {
		        const q31_t a = kernel::coefficientForFrequency(paramForHz(1000.));
		        expect(gainDb(a, 100.)).to_be_greater_than(-0.5);
		        expect(gainDb(a, 1000.)).to_be_between(-5., -1.5);
		        const double slope = gainDb(a, 8000.) - gainDb(a, 4000.);
		        expect(slope).to_be_between(-13., -8.);
		        expect(gainDb(kernel::coefficientForFrequency(kernel::kOpen), 10000.)).to_be_greater_than(-0.1);
		        expect(kernel::coefficientForFrequency(0.f)).to_equal(0);
		        // rising with the cutoff, never past 1
		        q31_t last = -1;
		        for (double hz = 1.; hz < 40000.; hz *= 1.05) {
			        const q31_t now = kernel::coefficientForFrequency(paramForHz(hz));
			        expect(now >= last).to_be_true();
			        last = now;
		        }
	        });

	    it(
	        "maps the frequency knob onto ~23 Hz to 16 kHz, round the same middle as the other filters", _ {
		        expect(kernel::compressFrequency(2000000)).to_equal(2000000.f); // the knob at 25, where it was
		        expect(hzForParam(kernel::compressFrequency(static_cast<q31_t>(2000000. * std::exp2(5.6)))))
		            .to_be_between(14500., 17500.);
		        expect(hzForParam(kernel::compressFrequency(static_cast<q31_t>(2000000. * std::exp2(-5.6)))))
		            .to_be_between(20., 27.);
		        float last = 0.f;
		        for (double param = 1.; param < 2147483647.; param *= 1.01) {
			        const float now = kernel::compressFrequency(static_cast<q31_t>(param));
			        expect(now >= last).to_be_true();
			        last = now;
		        }
		        expect(hzForParam(kernel::compressFrequency(kernel::kOne))).to_be_greater_than(20000.); // modulation
	        });

	    it(
	        "lights quickly and goes dark more slowly, over seconds at the slow end", _ {
		        const kernel::Speed fast = kernel::Speed::fromKnob(0);
		        const kernel::Speed slow = kernel::Speed::fromKnob(kernel::kOne);
		        expect(samplesToReach(0.f, 0.9f, 1.f, fast)).to_equal(128); // within one render
		        expect(samplesToReach(0.f, 0.9f, 1.f, slow)).to_be_less_than(1000);
		        expect(samplesToReach(1.f, 0.001f, 0.f, fast)).to_be_less_than(2205); // 50 ms
		        expect(samplesToReach(1.f, 0.001f, 0.f, slow)).to_be_between(44100, 4 * 44100);
		        // a quick drop then a long tail: the second 20 dB takes longer than the first
		        expect(samplesToReach(0.1f, 0.01f, 0.f, slow)).to_be_greater_than(samplesToReach(1.f, 0.1f, 0.f, slow));
		        // a steady light: the cell settles on it exactly
		        float cell = 0.3f;
		        for (int i = 0; i < 2000; i++) {
			        cell = kernel::stepCell(cell, 0.5f, slow, 128);
		        }
		        expect(cell).to_equal(0.5f);
	        });

	    it(
	        "hands the level to the cell and opens the filter across the combo knob, smoothly and never fully", _ {
		        const kernel::Mode bottom = kernel::Mode::fromKnob(0);
		        const kernel::Mode top = kernel::Mode::fromKnob(kernel::kOne);
		        for (float cell : {0.f, 0.3f, 1.f, 4.f}) {
			        for (q31_t vca : {0, 12345, 1 << 28, kernel::kOne}) {
				        expect(kernel::levelForCell(cell, vca, bottom)).to_equal(vca); // filter only: the plain VCA
			        }
		        }
		        expect(top.levelMix).to_be_between(0.85f, 0.95f);
		        expect(top.openness).to_be_between(0.4f, 0.6f);
		        kernel::Mode last = bottom;
		        for (int step = 1; step <= 50; step++) {
			        const kernel::Mode mode = kernel::Mode::fromKnob(q31(step / 50.));
			        expect(mode.levelMix > last.levelMix && mode.levelMix - last.levelMix < 0.03f).to_be_true();
			        expect(mode.openness > last.openness && mode.openness - last.openness < 0.03f).to_be_true();
			        last = mode;
		        }
		        // a dim cell is darker than a lit one, and still filtered at the top of the knob
		        const float knob = paramForHz(2000.);
		        expect(kernel::coefficientForCell(0.1f, knob, bottom))
		            .to_be_less_than(kernel::coefficientForCell(1.f, knob, bottom));
		        expect(kernel::coefficientForCell(0.01f, knob, top))
		            .to_be_less_than(kernel::kOne - (kernel::kOne >> 3));
	        });

	    it(
	        "runs its output loops to the bit as the stages and the VCA, stereo as mono, in place as the stages", _ {
		        std::vector<q31_t> in(128);
		        for (size_t i = 0; i < in.size(); i++) {
			        in[i] = q31(0.7 * std::sin(kTau * 300. * static_cast<double>(i) / kSampleRate));
		        }
		        const kernel::Running start{
		            {1000, -2000}, {3000, 4000}, kernel::coefficientForFrequency(paramForHz(800.)), 9000};
		        const q31_t level = 1 << 29;
		        const q31_t increment = 12345;
		        // the reference: the stages, then the level ramp
		        kernel::Running reference = start;
		        std::vector<q31_t> expected;
		        q31_t now = level;
		        for (q31_t x : in) {
			        now += increment;
			        expected.push_back(kernel::applyLevel(reference.mono(x), now));
		        }
		        kernel::Running fused = start;
		        std::vector<q31_t> out;
		        kernel::renderMonoOutput(in.data(), in.data() + in.size(), fused, level, increment,
		                                 [&](q31_t s) { out.push_back(s); });
		        expect(out == expected).to_be_true();
		        // stereo: each channel as mono (the left from the start's left poles, the right from its right ones)
		        std::vector<q31_t> interleaved;
		        for (q31_t x : in) {
			        interleaved.push_back(x);
			        interleaved.push_back(x);
		        }
		        kernel::Running stereo = start;
		        stereo.right = start.left;
		        std::vector<q31_t> lefts;
		        std::vector<q31_t> rights;
		        kernel::renderStereoOutput(interleaved.data(), interleaved.data() + interleaved.size(), stereo, level,
		                                   increment, [&](q31_t l, q31_t r) {
			                                   lefts.push_back(l);
			                                   rights.push_back(r);
		                                   });
		        expect(lefts == expected && rights == expected).to_be_true();
		        // in place (a sound that clips): the stages back at full scale
		        kernel::Running inPlaceReference = start;
		        std::vector<q31_t> inPlace = in;
		        kernel::Running inPlaceGate = start;
		        kernel::renderInPlace(inPlace.data(), inPlace.data() + inPlace.size(), inPlaceGate, false);
		        for (size_t i = 0; i < in.size(); i++) {
			        expect(inPlace[i]).to_equal(inPlaceReference.mono(in[i]) * 2);
		        }
	        });

	    it(
	        "survives full-scale input at full level and any cutoff without wrapping", _ {
		        // against the same stages in double, which can't wrap: a wrap would be off by about full scale
		        for (double hz : {20., 1000., 9000., 20000.}) {
			        const q31_t a = kernel::coefficientForFrequency(paramForHz(hz));
			        const double ad = a / 2147483648.;
			        kernel::Running gate{{0, 0}, {0, 0}, a, 0};
			        kernel::Running inPlaceGate = gate;
			        double y1 = 0.;
			        double y2 = 0.;
			        double worst = 0.;
			        for (int block = 0; block < 40; block++) {
				        const q31_t x = (block % 2 == 0) ? kernel::kOne : -kernel::kOne - 1;
				        std::vector<q31_t> in(128, x);
				        std::vector<q31_t> out;
				        kernel::renderMonoOutput(in.data(), in.data() + in.size(), gate, kernel::kOne, 0,
				                                 [&](q31_t sample) { out.push_back(sample); });
				        std::vector<q31_t> inPlace(128, x);
				        kernel::renderInPlace(inPlace.data(), inPlace.data() + inPlace.size(), inPlaceGate, false);
				        for (size_t i = 0; i < in.size(); i++) {
					        y1 += ad * ((x / 2.) - y1);
					        y2 += ad * (y1 - y2);
					        worst = std::max({worst, std::abs(out[i] - (y2 * 2.)), std::abs(inPlace[i] - (y2 * 2.))});
				        }
			        }
			        expect(worst).to_be_less_than(65536.);
		        }
	        });
    });

} // namespace

CPPSPEC_SPEC(lpg)
