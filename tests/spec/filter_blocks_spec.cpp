#include "dsp/filter/four_step.h"
#include "dsp/filter/ladder_components.h"
#include "util/functions.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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

	it("has short tanhs the same as getTanHUnknown()", _ {
		int32_t different = 0;
		for (q31_t x : noise(20000)) {
			different += (tanhShifted<2>(x << 3) >> 4) != getTanHUnknown(x << 3, 2);
			different += (tanhShifted<3>(x) >> 5) != getTanHUnknown(x, 3);
			different += (tanhShifted<10>(x >> 6) >> 12) != getTanHUnknown(x >> 6, 10);
		}
		expect(different).to_equal(0);
	});
	it("has a short getTanHAntialiased(), the same, to rounding", _ {
		uint32_t last = 2147483648u;
		uint32_t lastOld = last;
		int32_t worst = 0;
		for (q31_t x : noise(20000)) {
			worst = std::max(worst, std::abs(tanhAntialiased<0>(x << 2, last) - getTanHAntialiased(x << 2, &lastOld, 1)));
		}
		expect(last).to_equal(lastOld);
		expect(worst).to_be_less_than(1 << 13); // Of 2^28
	});
});
// clang-format on

} // namespace

CPPSPEC_SPEC(filter_blocks)
