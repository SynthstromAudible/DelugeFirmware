#include "dsp/smooth_distortion.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

// The smooth distortions (dsp/smooth_distortion.h): saturation near clean at the bottom of its knob and never past
// its ceiling, bitcrush crushing loud and quiet alike and keeping silence silent, decimation holding real samples.
// The vector loops against the one-sample maths, stereo frames ramping together, and tails of odd lengths.

namespace {

namespace smooth = deluge::dsp::smooth;
namespace sat = smooth::saturation;
namespace crush = smooth::bitcrush;
namespace decimation = smooth::decimation;

constexpr double kTau = 6.283185307179586;
constexpr float kUnit = 67108864.f; // a normal peak: everything here is relative to it

std::vector<int32_t> sine(double amplitude, double hz, size_t count, size_t channels = 1) {
	std::vector<int32_t> out(count * channels);
	for (size_t i = 0; i < count; i++) {
		for (size_t c = 0; c < channels; c++) {
			out[i * channels + c] = static_cast<int32_t>(amplitude * std::sin(kTau * hz * i / 44100.));
		}
	}
	return out;
}

double peak(const std::vector<int32_t>& v) {
	double p = 0;
	for (int32_t s : v) {
		p = std::max(p, std::abs(static_cast<double>(s)));
	}
	return p;
}

/// The param value for a point along the knob
int32_t paramAt(double knob) {
	return static_cast<int32_t>(static_cast<int64_t>(knob * 4294967295.) - 2147483648LL);
}

describe smooth_distortion(
    "Smooth distortion", $ {
	    it(
	        "reads a param as its knob, 0 at the bottom and 1 at the top", _ {
		        expect(smooth::knob(INT32_MIN)).to_equal(0.f);
		        expect(smooth::knob(0)).to_equal(0.5f);
		        expect(smooth::knob(INT32_MAX)).to_be_between(0.99999f, 1.f);
	        });

	    it(
	        "saturates a normal level nearly clean at the bottom of the knob, and never past its ceiling", _ {
		        const sat::Coefficients low = sat::coefficients(0.f, kUnit);
		        auto signal = sine(kUnit, 441., 441);
		        sat::process<false>(signal.data(), signal.size(), 1, low, low);
		        expect(peak(signal) / kUnit).to_be_between(0.94, 1.0); // under 0.5 dB down

		        for (float drive : {0.f, 0.25f, 0.5f, 0.75f, 1.f}) {
			        const sat::Coefficients c = sat::coefficients(drive, kUnit);
			        auto loud = sine(8. * kUnit, 441., 441);
			        sat::process<false>(loud.data(), loud.size(), 1, c, c);
			        expect(peak(loud)).to_be_less_than(c.outScale * 1.0001);
			        expect(peak(loud)).to_be_greater_than(c.outScale * 0.99);
		        }
		        // the ceiling is 2 units at the bottom of the knob, untrimmed there
		        expect(sat::coefficients(0.f, kUnit).outScale / kUnit).to_be_between(1.99f, 2.01f);
	        });

	    it(
	        "keeps a normal level about as loud all along the knob", _ {
		        // A sawtooth peaking at the unit, its RMS in and out
		        std::vector<int32_t> saw(4410);
		        double top = 0;
		        std::vector<double> shape(saw.size());
		        for (size_t i = 0; i < saw.size(); i++) {
			        for (int h = 1; h <= 12; h++) {
				        shape[i] += std::sin(kTau * h * 110. * static_cast<double>(i) / 44100.) / h;
			        }
			        top = std::max(top, std::abs(shape[i]));
		        }
		        for (size_t i = 0; i < saw.size(); i++) {
			        saw[i] = static_cast<int32_t>(kUnit * shape[i] / top);
		        }
		        for (float drive = 0.f; drive <= 1.f; drive += 0.05f) {
			        const sat::Coefficients c = sat::coefficients(drive, kUnit);
			        auto out = saw;
			        sat::process<false>(out.data(), out.size(), 1, c, c);
			        double in = 0;
			        double through = 0;
			        for (size_t i = 0; i < saw.size(); i++) {
				        in += static_cast<double>(saw[i]) * saw[i];
				        through += static_cast<double>(out[i]) * out[i];
			        }
			        expect(10. * std::log10(through / in)).to_be_between(-0.7, 0.7); // dB
		        }
	        });

	    it(
	        "gives small signals the drive's gain less the trim, and is odd and monotonic", _ {
		        for (float drive : {0.f, 0.4f, 1.f}) {
			        const sat::Coefficients c = sat::coefficients(drive, kUnit);
			        const double trim = drive * (sat::kTrim1 + drive * (sat::kTrim2 + drive * sat::kTrim3));
			        const double gain = std::exp2(sat::kDriveOctaves * drive - trim);
			        const int32_t small = 1 << 14;
			        const double out = sat::sample(small, c.inGain, c.outScale);
			        expect(out / small).to_be_between(gain * 0.99, gain * 1.01);
			        int32_t last = INT32_MIN;
			        for (int64_t x = -(1LL << 31) + 1; x < (1LL << 31); x += (1LL << 22)) {
				        const int32_t y = sat::sample(static_cast<int32_t>(x), c.inGain, c.outScale);
				        expect(y >= last).to_be_true();
				        expect(sat::sample(static_cast<int32_t>(-x), c.inGain, c.outScale)).to_equal(-y);
				        last = y;
			        }
		        }
	        });

	    it(
	        "ramps its coefficients across a render, the same in the vector loop as a sample at a time", _ {
		        const sat::Coefficients from = sat::coefficients(0.1f, kUnit);
		        const sat::Coefficients to = sat::coefficients(0.9f, kUnit);
		        for (size_t frames : {1u, 3u, 7u, 128u}) {
			        for (size_t channels : {1u, 2u}) {
				        auto signal = sine(1.5 * kUnit, 1000., frames, channels);
				        auto expected = signal;
				        const float amp = 0.25f;
				        const float ampStep = 0.5f / frames;
				        for (size_t i = 0; i < expected.size(); i++) {
					        const auto f = static_cast<float>(i / channels + 1);
					        const float g = from.inGain + (to.inGain - from.inGain) / frames * f;
					        const float s = from.outScale + (to.outScale - from.outScale) / frames * f;
					        expected[i] = sat::sample(expected[i], g * (amp + ampStep * f), s);
				        }
				        sat::process<true>(signal.data(), frames, channels, from, to, amp, ampStep);
				        for (size_t i = 0; i < signal.size(); i++) {
					        // the vector loop accumulates its ramps: allow a few parts in a million
					        expect(std::abs(static_cast<double>(signal[i]) - expected[i]))
					            .to_be_less_than(std::abs(static_cast<double>(expected[i])) * 2e-5 + 4.);
				        }
				        if (channels == 2) {
					        for (size_t i = 0; i < signal.size(); i += 2) {
						        expect(signal[i]).to_equal(signal[i + 1]);
					        }
				        }
			        }
		        }
		        // ends where the ramp says
		        auto one = std::vector<int32_t>(4, 1 << 20);
		        sat::process<false>(one.data(), 4, 1, from, to);
		        expect(one[3]).to_equal(sat::sample(1 << 20, to.inGain, to.outScale));
	        });

	    it(
	        "keeps a drive change from one render to the next as a ramp, and starts without one", _ {
		        sat::Ramp ramp;
		        expect(ramp.update(sat::Ramp::kOff, kUnit)).to_be_false();
		        expect(ramp.update(paramAt(0.5), kUnit)).to_be_true();
		        expect(ramp.from() == ramp.to()).to_be_true();
		        const sat::Coefficients first = ramp.to();
		        expect(ramp.update(paramAt(0.8), kUnit)).to_be_true();
		        expect(ramp.from() == first).to_be_true();
		        expect(ramp.to() == sat::coefficients(smooth::knob(paramAt(0.8)), kUnit)).to_be_true();
	        });

	    it(
	        "bitcrushes silence to silence, and negative as positive", _ {
		        for (float amount : {0.f, 0.3f, 0.7f, 1.f}) {
			        const crush::Settings s = crush::settings(amount, kUnit);
			        std::vector<int32_t> v{0, 0, 0, 0, 0};
			        crush::process(v.data(), v.size(), s);
			        for (int32_t x : v) {
				        expect(x).to_equal(0);
			        }
			        for (int32_t x : {1, 1000, 1 << 20, 123456789, 1 << 28, 1 << 30}) {
				        std::vector<int32_t> pair{x, -x};
				        crush::process(pair.data(), pair.size(), s);
				        expect(pair[1]).to_equal(-pair[0]);
			        }
		        }
	        });

	    it(
	        "bitcrushes a quiet signal as much as a loud one, more along the knob", _ {
		        auto relativeError = [](float amount, double level) {
			        const crush::Settings s = crush::settings(amount, kUnit);
			        auto in = sine(level, 997., 4410);
			        auto out = in;
			        crush::process(out.data(), out.size(), s);
			        double noise = 0;
			        double signal = 0;
			        for (size_t i = 0; i < in.size(); i++) {
				        const double d = static_cast<double>(out[i]) - in[i];
				        noise += d * d;
				        signal += static_cast<double>(in[i]) * in[i];
			        }
			        return std::sqrt(noise / signal);
		        };
		        // Over the lower part of the knob; further along, the floor rises into a signal this quiet
		        for (float amount : {0.f, 0.25f, 0.375f}) {
			        const double loud = relativeError(amount, kUnit);
			        const double quiet = relativeError(amount, kUnit / 32.);
			        expect(quiet / loud).to_be_between(0.6, 2.0); // within a few dB, 30 dB apart
		        }
		        expect(relativeError(0.f, kUnit)).to_be_between(0.005, 0.03); // subtle, but there from the first step
		        double last = 0;
		        for (float amount = 0.f; amount <= 1.f; amount += 0.125f) {
			        const double now = relativeError(amount, kUnit);
			        expect(now).to_be_greater_than(last * 0.9);
			        last = now;
		        }
		        expect(last).to_be_greater_than(0.2); // and a lot at the top
	        });

	    it(
	        "bitcrushes more at each step of the menu, faster at the bottom, with no step doing nothing or a lot", _ {
		        // A decaying sawtooth, so it's at every level, and the signal to error at each of the menu's steps
		        std::vector<int32_t> in(44100);
		        for (size_t i = 0; i < in.size(); i++) {
			        const double t = static_cast<double>(i) / 44100.;
			        double s = 0;
			        for (int h = 1; h <= 12; h++) {
				        s += std::sin(kTau * h * 110. * t) / h;
			        }
			        in[i] = static_cast<int32_t>(kUnit * 0.44 * std::pow(10., -t) * s);
		        }
		        // How much is crushed, and for how long the decay still sounds before the floor gates it
		        auto measure = [&](int step) {
			        auto out = in;
			        crush::process(out.data(), out.size(), crush::settings(static_cast<float>(step) / 50.f, kUnit));
			        double noise = 0;
			        double signal = 0;
			        size_t sounding = 0;
			        for (size_t i = 0; i < in.size(); i++) {
				        const double d = static_cast<double>(out[i]) - in[i];
				        noise += d * d;
				        signal += static_cast<double>(in[i]) * in[i];
				        if (out[i] != 0) {
					        sounding = i;
				        }
			        }
			        return std::pair{10. * std::log10(signal / noise), sounding};
		        };
		        std::array<double, 51> db{};
		        std::array<size_t, 51> sounding{};
		        for (int step = 1; step <= 50; step++) {
			        std::tie(db[step], sounding[step]) = measure(step);
		        }
		        for (int step = 2; step <= 50; step++) {
			        expect(db[step - 1] - db[step]).to_be_less_than(1.5); // no cliff
		        }
		        // Above 46 the steps are about as coarse as they get, and the floor shortens the tail instead
		        for (int step = 4; step <= 46; step++) {
			        expect(db[step - 3] - db[step]).to_be_greater_than(0.9); // no flat stretch
		        }
		        for (int step = 47; step <= 50; step++) {
			        expect(sounding[step]).to_be_less_than(sounding[step - 1]);
		        }
		        // More adjustment at the top: the last 10 steps change less each than the first 10
		        expect((db[1] - db[10]) / 9.).to_be_greater_than(1.4 * (db[40] - db[50]) / 10.);
	        });

	    it(
	        "bitcrushes an odd number of samples the same as a multiple of 4", _ {
		        const crush::Settings s = crush::settings(0.6f, kUnit);
		        auto a = sine(kUnit, 1234., 11);
		        auto b = a;
		        crush::process(a.data(), a.size(), s);
		        for (size_t i = 0; i < b.size(); i++) {
			        crush::process(&b[i], 1, s);
		        }
		        for (size_t i = 0; i < a.size(); i++) {
			        expect(a[i]).to_equal(b[i]);
		        }
	        });

	    it(
	        "decimates by holding real samples, at any rate down to 256x", _ {
		        expect(decimation::increment(0.f)).to_be_greater_than(4294967000u);
		        const uint32_t slowest = decimation::increment(1.f);
		        expect(4294967296. / slowest).to_be_between(255., 257.);

		        auto in = sine(kUnit, 333., 2048, 2);
		        // a different right channel, to see the two held together
		        for (size_t i = 1; i < in.size(); i += 2) {
			        in[i] = -in[i] / 2;
		        }
		        for (float amount : {0.f, 0.2f, 0.5f, 1.f}) {
			        auto out = in;
			        decimation::State state{};
			        const uint32_t inc = decimation::increment(amount);
			        // in two renders, to check the state carries over
			        decimation::process(out.data(), 1000, inc, state);
			        decimation::process(out.data() + 2000, 1048, inc, state);
			        size_t changes = 0;
			        for (size_t f = 0; f < 2048; f++) {
				        // each output frame is an input frame from at or before it
				        bool found = false;
				        for (size_t g = f + 1; g-- > 0 && g + 300 > f;) {
					        if (in[2 * g] == out[2 * f] && in[2 * g + 1] == out[2 * f + 1]) {
						        found = true;
						        break;
					        }
				        }
				        expect(found || out[2 * f] == 0).to_be_true();
				        if (f > 0 && out[2 * f] != out[2 * f - 2]) {
					        changes++;
				        }
			        }
			        const double expectedChanges = 2048. * inc / 4294967296.;
			        expect(static_cast<double>(changes)).to_be_between(expectedChanges * 0.9 - 2, expectedChanges + 2);
		        }
	        });
    });

} // namespace

CPPSPEC_SPEC(smooth_distortion)
