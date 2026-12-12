#include "dsp/float/filter/bandpass_trio_neon.h"
#include "dsp/trio/trio_fx.h"
#include "modulation/params/param.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

// The trio mod FX on main: the shared kernel over main's NEON lanes policy (dsp/float/filter/bandpass_trio_neon.h)
// keeps next's response (the band peaks where frequency and spread put them, each √Q times the output gain), and
// TrioFX maps main's mod FX params onto it, carries the q31 buffer through it, saturates rather than wraps, and goes
// to sleep once it has rung out.

// TrioFX reads the mod FX rate's and depth's neutral values; the app's table lives with code a spec can't link
int32_t paramNeutralValues[deluge::modulation::params::kNumParams];

namespace {

namespace params = deluge::modulation::params;
using Trio = deluge::dsp::fp::BandpassTrio;
namespace trio = deluge::dsp::fp::trio;
constexpr float kRate = 44100.f;

void setNeutrals() {
	paramNeutralValues[params::GLOBAL_MOD_FX_RATE] = 121739;
	paramNeutralValues[params::GLOBAL_MOD_FX_DEPTH] = 526133494;
}

/// The trio's steady gain for a sine at @p hz, as the last quarter-second's peak over the input's.
float gainAt(Trio::Settings settings, float hz) {
	Trio kernel;
	kernel.configure(kRate);
	std::vector<float> in(static_cast<std::size_t>(kRate));
	for (std::size_t i = 0; i < in.size(); ++i) {
		in[i] = 0.1f * static_cast<float>(std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / kRate));
	}
	std::vector<float> left(in.size()), right(in.size());
	for (std::size_t at = 0; at < in.size(); at += 128) {
		const std::size_t n = std::min<std::size_t>(128, in.size() - at);
		kernel.render(settings, std::span{in}.subspan(at, n), std::span{in}.subspan(at, n),
		              std::span{left}.subspan(at, n), std::span{right}.subspan(at, n));
	}
	float peak = 0.f;
	for (std::size_t i = in.size() * 3 / 4; i < in.size(); ++i) {
		peak = std::max(peak, std::abs(left[i]));
	}
	return peak / 0.1f;
}

float qOf(float resonance) {
	return trio::kLowestQ * std::exp2(resonance * trio::kResonanceOctaves);
}

/// @p n frames of deterministic noise at about a quarter of full scale.
std::vector<StereoSample> noise(std::size_t n) {
	std::vector<StereoSample> v(n);
	uint32_t x = 12345;
	for (StereoSample& s : v) {
		x = (x * 1664525U) + 1013904223U;
		s.l = static_cast<int32_t>(x) >> 2;
		x = (x * 1664525U) + 1013904223U;
		s.r = static_cast<int32_t>(x) >> 2;
	}
	return v;
}

} // namespace

// clang-format off
describe trio_fx("the trio mod FX", ${
	it("peaks at √3·√Q times the output gain at its centre with no spread, over main's lanes", _ {
		for (const float resonance : {0.f, 0.5f, 0.8f}) {
			const Trio::Settings s{.pitch = std::log2(1000.f / 440.f), .spread = 0.f, .resonance = resonance};
			const float want = 3.f * trio::kOutputGain * std::sqrt(qOf(resonance));
			expect(gainAt(s, 1000.f)).to_be_within(want * 0.02f).of(want);
		}
	});

	it("puts its bands an octave apart at spread 1/3, each a peak, and passes little between or outside them", _ {
		const Trio::Settings s{.pitch = std::log2(1000.f / 440.f), .spread = 1.f / 3.f, .resonance = 0.75f};
		const float band = trio::kOutputGain * std::sqrt(qOf(0.75f));
		for (const float hz : {500.f, 1000.f, 2000.f}) {
			expect(gainAt(s, hz)).to_be_greater_than(band * 0.95f);
		}
		for (const float hz : {707.f, 1414.f}) {
			expect(gainAt(s, hz)).to_be_less_than(band * 0.4f);
		}
		expect(gainAt(s, 60.f)).to_be_less_than(band * 0.05f);
	});

	it("maps the mod FX params: rate's centre half an octave above 440 Hz, depth's centre half spread, knobs 0 to 1", _ {
		setNeutrals();
		const Trio::Settings mid = TrioFX::settingsFor(121739, 526133494, 0, 0);
		expect(mid.pitch).to_be_within(1e-4f).of(0.5f);
		expect(mid.spread).to_be_within(1e-4f).of(0.5f);
		expect(mid.movement).to_be_within(1e-6f).of(0.5f);
		expect(mid.resonance).to_be_within(1e-6f).of(0.5f);
		const Trio::Settings low = TrioFX::settingsFor(121739 / 256, 0, std::numeric_limits<int32_t>::min(),
		                                               std::numeric_limits<int32_t>::min());
		expect(low.pitch).to_be_within(1e-3f).of(0.5f + (0.65f * std::log2(static_cast<float>(121739 / 256) / 121739.f)));
		expect(low.spread).to_equal(0.f);
		expect(low.movement).to_equal(0.f);
		expect(low.resonance).to_equal(0.f);
		const Trio::Settings high = TrioFX::settingsFor(std::numeric_limits<int32_t>::max(),
		                                                std::numeric_limits<int32_t>::max(),
		                                                std::numeric_limits<int32_t>::max(),
		                                                std::numeric_limits<int32_t>::max());
		expect(high.pitch).to_equal(5.7f);
		expect(high.spread).to_be_within(0.02f).of(1.f);
		expect(high.movement).to_be_within(1e-6f).of(1.f);
		expect(high.resonance).to_be_within(1e-6f).of(1.f);
	});

	it("carries a q31 buffer through the kernel: what the kernel renders, scaled by 2^31", _ {
		setNeutrals();
		std::vector<StereoSample> buffer = noise(256);
		std::vector<float> left(buffer.size()), right(buffer.size());
		for (std::size_t i = 0; i < buffer.size(); ++i) {
			left[i] = static_cast<float>(buffer[i].l) * 0x1p-31f;
			right[i] = static_cast<float>(buffer[i].r) * 0x1p-31f;
		}
		TrioFX fx;
		fx.process(buffer, 121739, 526133494, 0, 0, true);
		Trio kernel;
		kernel.configure(kRate);
		kernel.render(TrioFX::settingsFor(121739, 526133494, 0, 0), left, right, left, right);
		float worst = 0.f;
		for (std::size_t i = 0; i < buffer.size(); ++i) {
			worst = std::max(worst, std::abs((static_cast<float>(buffer[i].l) * 0x1p-31f) - left[i]));
			worst = std::max(worst, std::abs((static_cast<float>(buffer[i].r) * 0x1p-31f) - right[i]));
		}
		expect(worst).to_be_less_than(1e-6f);
	});

	it("saturates a band ringing past full scale rather than wrapping", _ {
		setNeutrals();
		TrioFX fx;
		std::vector<StereoSample> buffer(4096);
		int64_t biggestStep = 0;
		int railed = 0;
		int32_t last = 0;
		for (int block = 0; block < 20; ++block) {
			for (std::size_t i = 0; i < buffer.size(); ++i) {
				// A full-scale square near the centre band's frequency, which rings it far past full scale
				const bool high = ((block * buffer.size() + i) / 35) % 2 == 0;
				buffer[i].l = buffer[i].r = high ? std::numeric_limits<int32_t>::max() : std::numeric_limits<int32_t>::min();
			}
			fx.process(buffer, 121739, 0, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max(), true);
			for (const StereoSample& s : buffer) {
				biggestStep = std::max(biggestStep, std::abs(static_cast<int64_t>(s.l) - last));
				railed += (s.l == std::numeric_limits<int32_t>::max() || s.l == std::numeric_limits<int32_t>::min()) ? 1 : 0;
				last = s.l;
			}
		}
		// It does clip, and never jumps from one rail to the other in a sample, which is what a wrap does
		expect(railed).to_be_greater_than(1000);
		expect(biggestStep).to_be_less_than(int64_t{1} << 31);
	});

	it("goes to sleep once it has rung out with no input, and wakes when input comes back", _ {
		setNeutrals();
		TrioFX fx;
		std::vector<StereoSample> buffer = noise(128);
		fx.process(buffer, 121739, 526133494, 0, 0, true);
		const int32_t tail = TrioFX::tailFor(TrioFX::settingsFor(121739, 526133494, 0, 0)) + TrioFX::kTailMargin;
		expect(fx.getSamplesToShutdown()).to_equal(tail);
		int blocks = 0;
		while (fx.getSamplesToShutdown() != 0 && blocks < 2000) {
			std::ranges::fill(buffer, StereoSample{0, 0});
			fx.process(buffer, 121739, 526133494, 0, 0, false);
			++blocks;
		}
		expect(fx.getSamplesToShutdown()).to_equal(0);
		expect(blocks * 128).to_be_less_than(tail + 128);
		buffer = noise(128);
		fx.process(buffer, 121739, 526133494, 0, 0, true);
		expect(fx.getSamplesToShutdown()).to_equal(tail);
	});

	it("fades a tail that would ring past its longest to zero, within what it told the owner, rather than cutting it", _ {
		setNeutrals();
		// The centre band near 17 Hz at full resonance (Q 64), no spread, no movement: it rings for tens of seconds
		const int32_t rate = 121739 / 256;
		const q31_t full = std::numeric_limits<int32_t>::max();
		const q31_t none = std::numeric_limits<int32_t>::min();
		expect(TrioFX::tailFor(TrioFX::settingsFor(rate, 0, none, full))).to_equal(TrioFX::kMaxTailSamples);
		// Two seconds of a quarter-scale sine at the band's frequency rings it up
		const double hz = 440.0 * std::exp2(static_cast<double>(TrioFX::settingsFor(rate, 0, none, full).pitch));
		TrioFX fx;
		std::vector<StereoSample> buffer(128);
		for (int block = 0; block < 2 * 44100 / 128; ++block) {
			for (std::size_t i = 0; i < buffer.size(); ++i) {
				const double t = static_cast<double>((block * 128) + static_cast<int>(i)) / 44100.0;
				buffer[i].l = buffer[i].r = static_cast<int32_t>(0x1p29 * std::sin(2.0 * std::numbers::pi * hz * t));
			}
			fx.process(buffer, rate, 0, none, full, true);
		}
		const int32_t told = fx.getSamplesToShutdown();
		std::vector<int32_t> out;
		while (fx.getSamplesToShutdown() != 0 && out.size() < 20 * 44100) {
			std::ranges::fill(buffer, StereoSample{0, 0});
			fx.process(buffer, rate, 0, none, full, false);
			for (const StereoSample& s : buffer) {
				out.push_back(s.l);
			}
		}
		expect(fx.getSamplesToShutdown()).to_equal(0);
		// Rang right through to its longest, and asleep by the deadline it gave the owner
		expect(static_cast<int32_t>(out.size())).to_be_greater_than(TrioFX::kMaxTailSamples - 1);
		expect(static_cast<int32_t>(out.size())).to_be_less_than(told + 1);
		if (static_cast<int32_t>(out.size()) < TrioFX::kMaxTailSamples) {
			return;
		}
		// Still ringing when the fade begins, and faded to nothing by the end
		const std::size_t fadeStart = TrioFX::kMaxTailSamples - TrioFX::kFadeSamples;
		int32_t ringing = 0;
		for (std::size_t i = fadeStart - 1000; i < fadeStart; ++i) {
			ringing = std::max(ringing, std::abs(out[i]));
		}
		expect(ringing).to_be_greater_than(1 << 20);
		int32_t last = 0;
		for (std::size_t i = TrioFX::kMaxTailSamples - 32; i < TrioFX::kMaxTailSamples; ++i) {
			last = std::max(last, std::abs(out[i]));
		}
		expect(last).to_be_less_than(ringing / 64);
	});

	it("glides a knob change across the whole block, as one render of it would", _ {
		setNeutrals();
		std::vector<StereoSample> first = noise(128);
		std::vector<StereoSample> second = noise(256);
		second.erase(second.begin(), second.begin() + 128);
		const auto floats = [](const std::vector<StereoSample>& v, bool right) {
			std::vector<float> f(v.size());
			for (std::size_t i = 0; i < v.size(); ++i) {
				f[i] = static_cast<float>(right ? v[i].r : v[i].l) * 0x1p-31f;
			}
			return f;
		};
		std::vector<float> l1 = floats(first, false), r1 = floats(first, true);
		std::vector<float> l2 = floats(second, false), r2 = floats(second, true);
		// A big jump in frequency and resonance between the blocks
		TrioFX fx;
		fx.process(first, 121739, 526133494, 0, 0, true);
		fx.process(second, 121739 * 16, 526133494, 0, 1 << 30, true);
		Trio kernel;
		kernel.configure(kRate);
		kernel.render(TrioFX::settingsFor(121739, 526133494, 0, 0), l1, r1, l1, r1);
		kernel.render(TrioFX::settingsFor(121739 * 16, 526133494, 0, 1 << 30), l2, r2, l2, r2);
		float worst = 0.f;
		for (std::size_t i = 0; i < second.size(); ++i) {
			worst = std::max(worst, std::abs((static_cast<float>(second[i].l) * 0x1p-31f) - l2[i]));
			worst = std::max(worst, std::abs((static_cast<float>(second[i].r) * 0x1p-31f) - r2[i]));
		}
		expect(worst).to_be_less_than(1e-5f);
	});
});
// clang-format on

CPPSPEC_SPEC(trio_fx)
