#include "dsp/filter/four_step.h"
#include "dsp/filter/four_step_saturated.h"
#include "dsp/filter/ladder_components.h"
#include "util/functions.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

// What the filters' loops are built from: four samples at once against the same filter a sample at a time, and the
// short tanhs against the ones in util/functions.h.

namespace {

using namespace deluge::dsp::filter;

/// Any linear filter, a sample at a time
template <size_t kStates>
struct Direct {
	std::array<std::array<float, 4>, 4> stateFromState{}; // [from][to]
	std::array<float, 4> stateFromInput{};
	std::array<float, 4> outFromState{};
	float outFromInput = 0.3f;

	Direct() {
		// Nothing's symmetrical, so that mixing any two up shows
		for (size_t from = 0; from < kStates; from++) {
			for (size_t to = 0; to < kStates; to++) {
				stateFromState[from][to] = from == to ? 0.8f - 0.07f * from : 0.02f * (1.f + from) - 0.035f * to;
			}
			stateFromInput[from] = 0.1f + 0.05f * from;
			outFromState[from] = 0.4f - 0.17f * from;
		}
	}
	[[nodiscard]] typename FourStep<kStates>::OneStep oneStep() const {
		using Vec = Argon<float>;
		return {.stateFromState = {Vec::Load(stateFromState[0].data()), Vec::Load(stateFromState[1].data()),
		                           Vec::Load(stateFromState[2].data()), Vec::Load(stateFromState[3].data())},
		        .stateFromInput = Vec::Load(stateFromInput.data()),
		        .outFromState = Vec::Load(outFromState.data()),
		        .outFromInput = outFromInput};
	}
	double run(double x, std::array<double, 4>& state) const {
		double out = outFromInput * x;
		std::array<double, 4> next{};
		for (size_t to = 0; to < 4; to++) {
			next[to] = stateFromInput[to] * x;
			for (size_t from = 0; from < 4; from++) {
				next[to] += stateFromState[from][to] * state[from];
			}
			out += outFromState[to] * state[to];
		}
		state = next;
		return out;
	}
};

std::vector<q31_t> noise(size_t length) {
	std::vector<q31_t> samples(length);
	uint32_t seed = 1;
	for (q31_t& sample : samples) {
		seed = 69069 * seed + 1234567;
		sample = static_cast<q31_t>(seed) >> 3;
	}
	return samples;
}

/// The most that four at a time is out by, relative to the input's peak
template <size_t kStates>
double worstError(size_t channels) {
	const Direct<kStates> direct;
	const FourStep<kStates> block{direct.oneStep()};
	const std::vector<q31_t> in = noise(48 * channels);
	std::vector<q31_t> out = in;
	std::array<std::array<q31_t, 4>, 2> states{};
	// In two goes, so that the state's handed over
	for (size_t start : {size_t{0}, size_t{16}}) {
		const size_t frames = start == 0 ? 16 : 32;
		if (channels == 2) {
			block.renderStereo(&out[start * 2], frames, states[0], states[1]);
		}
		else {
			block.renderMono(&out[start], frames, states[0]);
		}
	}
	double worst = 0;
	for (size_t channel = 0; channel < channels; channel++) {
		std::array<double, 4> state{};
		for (size_t i = channel; i < in.size(); i += channels) {
			worst = std::max(worst, std::abs(direct.run(in[i], state) - out[i]));
		}
	}
	return worst / (1 << 28);
}

/// A saturation with corners, so that a sample that's out shows
template <bool kInSum, bool kTwice>
struct Clip {
	static constexpr bool kInputInSum = kInSum;
	static constexpr bool kOversample = kTwice;
	static constexpr q31_t kMost = 1 << 27;
	Argon<float> input{0.5f};
	static double clip(double x) { return std::clamp<double>(x, -kMost, kMost); }
	void operator()(q31_t& left, q31_t& right, const q31_t* sample) const {
		for (auto [x, in] : {std::pair{&left, sample[0]}, std::pair{&right, sample[1]}}) {
			*x = std::clamp(*x + (kInSum ? 0 : in / 2), -kMost, kMost);
		}
	}
};

/// The same for a filter with a saturation in its loop, which is always stereo
template <size_t kStates, bool kInSum, bool kTwice>
double worstSaturatedError() {
	const std::array<float, 4> fedBack{-0.7f, 0.4f, kStates > 2 ? -0.3f : 0.f, kStates > 3 ? 0.5f : 0.f};
	const Direct<kStates> direct;
	const FourStepSaturated<kStates, Clip<kInSum, kTwice>> block{
	    direct.oneStep(), Argon<float>::Load(fedBack.data()), {}};
	const std::vector<q31_t> in = noise(48 * 2);
	std::vector<q31_t> out = in;
	std::array<std::array<q31_t, 4>, 2> states{};
	block.render(&out[0], 4, states[0], states[1]);
	block.render(&out[4 * 2], 44, states[0], states[1]);
	double worst = 0;
	for (size_t channel = 0; channel < 2; channel++) {
		std::array<double, 4> state{};
		for (size_t i = channel; i < in.size(); i += 2) {
			double expected = 0;
			for (int step = 0; step < (kTwice ? 2 : 1); step++) {
				double sum = in[i] / 2.0;
				for (size_t from = 0; from < 4; from++) {
					sum += fedBack[from] * state[from];
				}
				expected = direct.run(Clip<kInSum, kTwice>::clip(sum), state);
			}
			worst = std::max(worst, std::abs(expected - out[i]));
		}
	}
	return worst / (1 << 28);
}

// clang-format off
describe filter_blocks("the filters' building blocks", $ {
	it("runs four samples at once as the filter it was given, whatever its number of states", _ {
		expect(worstError<1>(1)).to_be_less_than(1e-5);
		expect(worstError<2>(1)).to_be_less_than(1e-5);
		expect(worstError<3>(1)).to_be_less_than(1e-5);
		expect(worstError<4>(1)).to_be_less_than(1e-5);
	});
	it("keeps the two sides of a stereo buffer apart", _ {
		expect(worstError<3>(2)).to_be_less_than(1e-5);
		expect(worstError<4>(2)).to_be_less_than(1e-5);
	});
	it("runs four samples at once around a saturation", _ {
		expect(worstSaturatedError<3, true, false>()).to_be_less_than(1e-5);
		expect(worstSaturatedError<4, true, false>()).to_be_less_than(1e-5);
		expect(worstSaturatedError<4, false, false>()).to_be_less_than(1e-5);
	});
	it("and twice for each sample when oversampling", _ {
		expect(worstSaturatedError<4, false, true>()).to_be_less_than(1e-5);
	});

	it("has a tanh from lines that's getTanHUnknown(), to rounding", _ {
		const int32_t* const lines = tanhLines();
		int32_t worst = 0;
		for (q31_t x : noise(20000)) {
			// Once most of the way across, and once saturating most of the time
			worst = std::max(worst, std::abs((TanhFromLines<>{lines, x >> 6} >> 2) - getTanHUnknown(x << 2, 0)));
			worst = std::max(worst, std::abs((TanhFromLines<2>{lines, x >> 6} >> 4) - getTanHUnknown(x << 2, 2)));
			worst = std::max(worst, std::abs((TanhFromLines<-3>{lines, x >> 3} >> 2) - getTanHUnknown(x << 2, 0)));
		}
		expect(worst).to_be_less_than(1 << 14); // Of 2^29
	});
	it("saturates at the ends of the lines", _ {
		const int32_t* const lines = tanhLines();
		expect(static_cast<q31_t>(TanhFromLines<>{lines, 2147483647})).to_equal(32767 * 65536);
		expect(static_cast<q31_t>(TanhFromLines<>{lines, -2147483647 - 1})).to_equal(-32767 * 65536);
		expect(static_cast<q31_t>(TanhFromLines<>{lines, 0})).to_be_less_than(2048);
	});
	it("averages the tanh over the way from the last input", _ {
		const int32_t* const lines = tanhLines();
		// The mean of tanh(4x) is the difference of log(cosh(4x)) / 4 over the way. These are up to a quarter of full scale
		// apart, which is where it's meant to be close
		q31_t last = 0;
		double worst = 0;
		for (q31_t x : noise(20000)) {
			const double from = last / 8388608.0;
			const q31_t input = std::clamp(last + (x >> 7), -8388608, 8388607);
			const double to = input / 8388608.0;
			const double average = AntialiasedTanhFromLines{lines, input, last}.half() / 1073741824.0;
			expect(last).to_equal(input);
			if (std::abs(to - from) > 1e-3) {
				const double mean = (std::log(std::cosh(4 * to)) - std::log(std::cosh(4 * from))) / (4 * (to - from));
				worst = std::max(worst, std::abs(average - mean));
			}
		}
		expect(worst).to_be_less_than(0.02);
	});
});
// clang-format on

} // namespace

CPPSPEC_SPEC(filter_blocks)
