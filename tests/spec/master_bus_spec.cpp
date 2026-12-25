#include "dsp/master_bus.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// The master-bus end-of-chain stages (dsp/master_bus.h). The glue compressor pulls sustained loud material down by its
// true RMS, bass included, and leaves material below its threshold at its makeup gain. The brickwall limiter never lets
// a sample out louder than its ceiling, whatever goes in, from the very first sample (no lookahead). Each stage does
// nothing while its setting is off, and starts from rest when it's turned on. Rendering happens in windows of at most
// 128 samples, as on the device.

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

/// Which of the two stages run. The stages are fed every window, as renderSongFX and renderAudio feed them.
struct Stages {
	bool glue;
	bool limiter;
};

/// Renders in windows of at most kWindow samples, glue then limiter
void render(std::vector<StereoSample>& buffer, Stages stages) {
	for (size_t i = 0; i < buffer.size(); i += kWindow) {
		std::span window(buffer.data() + i, std::min(kWindow, buffer.size() - i));
		master::renderMasterGlue(window, stages.glue);
		master::renderMasterLimiter(window, stages.limiter);
	}
}

/// Puts both stages back at rest, the way the device does it: a window with the setting off
void rest() {
	std::vector<StereoSample> silence(1, StereoSample{.l = 0, .r = 0});
	render(silence, {.glue = false, .limiter = false});
}

/// The widest and narrowest gain the stage applied where the input was big enough to divide by, in dB
struct GainRange {
	double low;
	double high;
};
GainRange gainRange(const std::vector<StereoSample>& in, const std::vector<StereoSample>& out, size_t from) {
	double low = 1e9;
	double high = 0;
	for (size_t i = from; i < in.size(); i++) {
		if (std::abs(in[i].l) > master::kMasterBusFullScale / 2) {
			const double gain = double(out[i].l) / in[i].l;
			low = std::min(low, gain);
			high = std::max(high, gain);
		}
	}
	return {.low = 20. * std::log10(low), .high = 20. * std::log10(high)};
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

describe master_bus(
    "Master bus glue + limiter", $ {
	    it(
	        "does nothing with both stages off", _ {
		        rest();
		        auto loud = sine(4. * master::kMasterBusFullScale, 110., 1024);
		        const auto original = loud;
		        render(loud, {.glue = false, .limiter = false});
		        for (size_t i = 0; i < loud.size(); i++) {
			        expect(loud[i].l).to_equal(original[i].l);
			        expect(loud[i].r).to_equal(original[i].r);
		        }
	        });

	    it(
	        "runs each stage on its own", _ {
		        // The limiter alone: no makeup gain on quiet material, the ceiling on loud
		        rest();
		        auto quiet = sine(0.1 * master::kMasterBusFullScale, 440., 4410);
		        double in = rms(quiet);
		        render(quiet, {.glue = false, .limiter = true});
		        expect(rms(quiet) / in).to_be_between(0.9999, 1.0001);

		        // The glue alone: its makeup gain on quiet material, and no ceiling on a burst
		        rest();
		        quiet = sine(0.1 * master::kMasterBusFullScale, 440., 4410);
		        in = rms(quiet);
		        render(quiet, {.glue = true, .limiter = false});
		        expect(rms(quiet) / in).to_be_between(kMakeup * 0.999, kMakeup * 1.001);

		        rest();
		        std::vector<StereoSample> burst(
		            8, StereoSample{.l = 4 * master::kMasterBusFullScale, .r = -4 * master::kMasterBusFullScale});
		        render(burst, {.glue = true, .limiter = false});
		        expect(peakOf(burst)).to_be_greater_than(4 * master::kMasterBusFullScale);
	        });

	    it(
	        "never lets anything out louder than the limiter ceiling", _ {
		        rest();
		        auto loud = sine(4. * master::kMasterBusFullScale, 110., 4410);
		        render(loud, {.glue = true, .limiter = true});
		        // Four times over full scale in, the stage must come out at or below the ceiling...
		        expect(peakOf(loud)).to_be_between(0, kCeiling + 2);
		        // ...and it must still be loud there, not muted
		        expect(peakOf(loud)).to_be_greater_than(kCeiling / 2);
	        });

	    it(
	        "limits from the very first sample, with no lookahead", _ {
		        rest();
		        std::vector<StereoSample> burst(
		            8, StereoSample{.l = 3 * master::kMasterBusFullScale, .r = -3 * master::kMasterBusFullScale});
		        render(burst, {.glue = false, .limiter = true});
		        // The envelope starts at silence, so the first sample can only be held by the clamp
		        expect(burst[0].l).to_be_between(kCeiling - 2, kCeiling + 2);
		        expect(peakOf(burst)).to_be_between(0, kCeiling + 2);
	        });

	    it(
	        "gives a signal below the glue threshold its makeup gain", _ {
		        rest();
		        auto quiet = sine(0.1 * master::kMasterBusFullScale, 440., 4410);
		        const double in = rms(quiet);
		        render(quiet, {.glue = true, .limiter = false});
		        expect(rms(quiet) / in).to_be_between(kMakeup * 0.999, kMakeup * 1.001);
	        });

	    it(
	        "pulls sustained loud material down by its RMS, at any pitch", _ {
		        // A 0 dBFS peak sine sits at -3 dBFS RMS, 7 dB over the threshold, so 2:1 gives 3.5 dB of gain
		        // reduction against 2 dB of makeup: 1.5 dB down, once the envelopes have settled. A bass note is
		        // longer than a render window, and must read the same as a note that fits many cycles in one.
		        for (double hz : {40., 60., 110., 1000.}) {
			        rest();
			        auto loud = sine(master::kMasterBusFullScale, hz, 44100);
			        const auto original = loud;
			        render(loud, {.glue = true, .limiter = false});
			        const GainRange settled = gainRange(original, loud, 22050);
			        expect(settled.low).to_be_between(-1.65, -1.35);
			        expect(settled.high).to_be_between(-1.65, -1.35);
		        }
	        });

	    it(
	        "holds its gain steady through each cycle of a bass note", _ {
		        rest();
		        auto loud = sine(master::kMasterBusFullScale, 40., 44100);
		        const auto original = loud;
		        render(loud, {.glue = true, .limiter = false});
		        const GainRange settled = gainRange(original, loud, 22050);
		        expect(settled.high - settled.low).to_be_between(0., 0.03);
	        });

	    it(
	        "starts from rest when it's turned back on", _ {
		        rest();
		        auto loud = sine(4. * master::kMasterBusFullScale, 110., 4410);
		        render(loud, {.glue = true, .limiter = true});
		        // Off for a window, with the gain reduction and the limiter's envelope still up...
		        std::vector<StereoSample> off(kWindow, StereoSample{.l = 0, .r = 0});
		        render(off, {.glue = false, .limiter = false});
		        // ...then on: the first window is already at the makeup gain, with nothing left over
		        auto quiet = sine(0.05 * master::kMasterBusFullScale, 440., kWindow);
		        const double in = rms(quiet);
		        render(quiet, {.glue = true, .limiter = true});
		        expect(rms(quiet) / in).to_be_between(kMakeup * 0.999, kMakeup * 1.001);
	        });

	    it(
	        "keeps its state from window to window while it stays on", _ {
		        rest();
		        auto loud = sine(master::kMasterBusFullScale, 110., 44100);
		        render(loud, {.glue = true, .limiter = false});
		        // Straight on into quiet material: the gain reduction is still releasing, so the first window
		        // comes out under the makeup gain. A reset here would be the level jump a song swap must not make.
		        auto quiet = sine(0.05 * master::kMasterBusFullScale, 440., kWindow);
		        const double in = rms(quiet);
		        render(quiet, {.glue = true, .limiter = false});
		        expect(rms(quiet) / in).to_be_between(0.5, kMakeup * 0.9);
	        });
    });

} // namespace

CPPSPEC_SPEC(master_bus)
