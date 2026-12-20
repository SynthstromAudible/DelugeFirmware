#include "dsp/master_bus.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// The master-bus end-of-chain stage (dsp/master_bus.h): the stereo-width stage leaves the mid
// untouched and boosts the side channel, the glue compressor pulls sustained loud material down and
// leaves material below its threshold at its makeup gain, and the brickwall limiter never lets a
// sample out louder than its ceiling, whatever goes in, from the very first sample (no lookahead).
// Rendering happens in windows of at most 128 samples, as on the device.

namespace {

namespace master = deluge::dsp;

constexpr double kTau = 6.283185307179586;
constexpr size_t kWindow = 128;

/// A stereo sine at the given peak, in render-domain units (0 dBFS is 2^24 peak)
std::vector<StereoSample> sine(double peak, double hz, size_t count) {
	std::vector<StereoSample> out(count);
	for (size_t i = 0; i < count; i++) {
		const q31_t s = (q31_t)(peak * std::sin(kTau * hz * i / 44100.));
		out[i] = StereoSample{.l = s, .r = s};
	}
	return out;
}

/// Renders in windows of at most kWindow samples, as renderSongFX does
void render(std::vector<StereoSample>& buffer) {
	for (size_t i = 0; i < buffer.size(); i += kWindow) {
		master::renderMasterBus(std::span(buffer.data() + i, std::min(kWindow, buffer.size() - i)));
	}
}

double rms(const std::vector<StereoSample>& v) {
	double sum = 0;
	for (const StereoSample& s : v) {
		sum += double(s.l) * s.l + double(s.r) * s.r;
	}
	return std::sqrt(sum / (2 * v.size()));
}

q31_t peakOf(const std::vector<StereoSample>& v) {
	q31_t p = 0;
	for (const StereoSample& s : v) {
		p = std::max(p, std::max(std::abs(s.l), std::abs(s.r)));
	}
	return p;
}

/// The limiter ceiling, worked out the way the limiter works it out (dBFS into render units)
const q31_t kCeiling = (q31_t)(std::pow(10., -0.5 / 20.) * double(master::kMasterBusFullScale));

/// The glue makeup gain, linear
const double kMakeup = std::pow(10., 2. / 20.);

/// The stereo-width side gain, worked out the way the shift implements it
constexpr double kWidthSideGain = 1.0 + 2.0 / (1 << master::kMasterBusWidthSideShift);

/// Test levels in render-domain units
const q31_t kQuietLeft = (q31_t)(0.06 * double(master::kMasterBusFullScale));
const q31_t kQuietRight = (q31_t)(0.02 * double(master::kMasterBusFullScale));
const q31_t kMonoLevel = (q31_t)(0.1 * double(master::kMasterBusFullScale));

describe master_bus(
    "Master bus width, glue + limiter", $ {
	    it(
	        "widens the side channel while leaving the mid channel alone", _ {
		        master::resetMasterBus();
		        // A quiet, side-heavy window: below the glue threshold, so only the fixed makeup gain
		        // and the width stage act on it.
		        std::vector<StereoSample> quiet(kWindow, StereoSample{.l = kQuietLeft, .r = kQuietRight});
		        const double inMid = (quiet[0].l + quiet[0].r) / 2.;
		        const double inSide = double(quiet[0].l) - quiet[0].r;
		        render(quiet);
		        const double outMid = (quiet[0].l + quiet[0].r) / 2.;
		        const double outSide = double(quiet[0].l) - quiet[0].r;
		        expect(outMid).to_be_between(inMid * kMakeup - 16, inMid * kMakeup + 16);
		        expect(outSide).to_be_between(inSide * kWidthSideGain * kMakeup - 32,
		                                      inSide * kWidthSideGain * kMakeup + 32);
	        });

	    it(
	        "leaves a mono signal unchanged apart from the glue makeup", _ {
		        master::resetMasterBus();
		        std::vector<StereoSample> mono(kWindow, StereoSample{.l = kMonoLevel, .r = kMonoLevel});
		        render(mono);
		        for (size_t i = 0; i < mono.size(); i++) {
			        expect(mono[i].l - mono[i].r).to_be_between(0, 0);
			        expect(double(mono[i].l) / kMonoLevel).to_be_between(kMakeup * 0.999, kMakeup * 1.001);
		        }
	        });

	    it(
	        "keeps the limiter ceiling on a side-heavy burst after widening", _ {
		        master::resetMasterBus();
		        std::vector<StereoSample> burst(
		            8, StereoSample{.l = 4 * master::kMasterBusFullScale, .r = -4 * master::kMasterBusFullScale});
		        render(burst);
		        expect(peakOf(burst)).to_be_between(0, kCeiling + 2);
	        });

	    it(
	        "never lets anything out louder than the limiter ceiling", _ {
		        master::resetMasterBus();
		        auto loud = sine(4. * master::kMasterBusFullScale, 110., 4410);
		        render(loud);
		        // Four times over full scale in, the stage must come out at or below the ceiling...
		        expect(peakOf(loud)).to_be_between(0, kCeiling + 2);
		        // ...and it must still be loud there, not muted
		        expect(peakOf(loud)).to_be_greater_than(kCeiling / 2);
	        });

	    it(
	        "limits from the very first sample, with no lookahead", _ {
		        master::resetMasterBus();
		        std::vector<StereoSample> burst(
		            8, StereoSample{.l = 3 * master::kMasterBusFullScale, .r = -3 * master::kMasterBusFullScale});
		        render(burst);
		        // The envelope starts at silence, so the first sample can only be held by the clamp
		        expect(burst[0].l).to_be_between(kCeiling - 2, kCeiling + 2);
		        expect(peakOf(burst)).to_be_between(0, kCeiling + 2);
	        });

	    it(
	        "gives a signal below the glue threshold its makeup gain", _ {
		        master::resetMasterBus();
		        auto quiet = sine(0.1 * master::kMasterBusFullScale, 440., 4410);
		        const double in = rms(quiet);
		        render(quiet);
		        expect(rms(quiet) / in).to_be_between(kMakeup * 0.999, kMakeup * 1.001);
	        });

	    it(
	        "pulls down sustained loud material", _ {
		        master::resetMasterBus();
		        auto loud = sine(master::kMasterBusFullScale, 110., 44100);
		        auto original = loud;
		        render(loud);
		        // The second half, after the 20 ms attack envelope has settled: a 0 dBFS peak sine
		        // sits at -3 dBFS RMS, 7 dB over the threshold, so 2:1 gives 3.5 dB of gain
		        // reduction against 2 dB of makeup - a net reduction.
		        const double settledIn = rms(std::vector<StereoSample>(original.begin() + 22050, original.end()));
		        const double settledOut = rms(std::vector<StereoSample>(loud.begin() + 22050, loud.end()));
		        expect(settledOut / settledIn).to_be_between(0.7, 0.95);
	        });

	    it(
	        "comes back to the makeup gain after a reset following loud material", _ {
		        master::resetMasterBus();
		        auto loud = sine(4. * master::kMasterBusFullScale, 110., 4410);
		        render(loud);
		        master::resetMasterBus();
		        auto quiet = sine(0.05 * master::kMasterBusFullScale, 440., kWindow);
		        const double in = rms(quiet);
		        render(quiet);
		        // No leftover gain reduction: the first window is already at the makeup gain
		        expect(rms(quiet) / in).to_be_between(kMakeup * 0.999, kMakeup * 1.001);
	        });
    });

} // namespace

CPPSPEC_SPEC(master_bus)
