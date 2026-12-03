#include "model/voice/virtual_analog_setup.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>

// A virtual analog voice hands its params to the engine four at a time (virtual_analog_setup.h). These check that
// against each param worked out on its own, a float at a time, as the units' menus define them.

namespace {

namespace analog = deluge::dsp::fixed::analog;
using analog::BlockParams;
using analog::OscillatorSetup;
using analog::WarperSetup;

/// A voice's final values of the params the engine reads, in the runs ParamRows points at
struct Values {
	std::array<int32_t, 4> oscillators;   ///< Osc 1's pulse width, osc 2's, osc 1's wave index, osc 2's
	std::array<int32_t, 4> shapes;        ///< Modulator 1's feedback, modulator 2's, carrier 1's, carrier 2's
	std::array<int32_t, 2> warperPitches; ///< Modulator 1's pitch adjust, modulator 2's
	std::array<int32_t, 2> warperLevels;  ///< Modulator 1's volume, modulator 2's

	[[nodiscard]] virtual_analog_setup::ParamRows rows() const {
		return {.oscillators = oscillators.data(),
		        .shapes = shapes.data(),
		        .warperPitches = warperPitches.data(),
		        .warperLevels = warperLevels.data()};
	}
};

/// A unit's three params
struct Unit {
	float timbre;
	float colour;
	float shape;
};

/// A shape menu's value, 0 to 1 across its range
float shape_of(int32_t value) {
	return std::min(static_cast<float>(value) / virtual_analog_setup::kFullShape, 1.f);
}

/// Oscillator @p s's params, with @p shaped whether its core uses its shape
Unit oscillator(const Values& values, int32_t s, bool shaped) {
	return {.timbre = static_cast<float>(values.oscillators[s]) * 0x1p-30f,
	        .colour = static_cast<float>(values.oscillators[2 + s]) * 0x1p-30f,
	        .shape = shaped ? shape_of(values.shapes[2 + s]) : 0.f};
}

/// Warper @p m's params, at pitch @p ratio of its oscillator's
Unit warper(const Values& values, int32_t m, float ratio) {
	return {.timbre = ratio * static_cast<float>(values.warperPitches[m]) * 0x1p-24f,
	        .colour = static_cast<float>(values.warperLevels[m]) * 0x1p-26f,
	        .shape = shape_of(values.shapes[m])};
}

/// How far apart @p a and @p b are, in units of the float after 1
double ulps(float a, float b) {
	return std::abs(static_cast<double>(a) - static_cast<double>(b)) / 0x1p-23;
}

/// The furthest any of @p params' ramps' ends is from @p now, and its starts from @p before: the shape's if
/// @p shapes, else the others'
double worst(const BlockParams& params, const Unit& before, const Unit& now, bool shapes) {
	if (shapes) {
		return std::max(ulps(params.shape.start, before.shape), ulps(params.shape.end, now.shape));
	}
	return std::max({ulps(params.timbre.start, before.timbre), ulps(params.timbre.end, now.timbre),
	                 ulps(params.colour.start, before.colour), ulps(params.colour.end, now.colour)});
}

const std::array<float, 2> kRatios{1.f, 3.5f};

/// A block's scales for a saw (which uses its shape) as osc 1 and a square (which doesn't) as osc 2
VirtualAnalogBlock block() {
	using virtual_analog_setup::kShapeScale;
	return {.models = {},
	        .warpTypes = {},
	        .bandLimitAbove = 0,
	        .shapeScales = {kShapeScale, kShapeScale, kShapeScale, 0.f},
	        .warperScales = {kRatios[0] * 0x1p-24f, kRatios[1] * 0x1p-24f, 0x1p-26f, 0x1p-26f}};
}

/// Values across each param's range and some way past it (as patching can take them)
Values random_values(std::mt19937& random) {
	std::uniform_int_distribution<int32_t> hybrid{-0x50000000, 0x50000000};
	std::uniform_int_distribution<int32_t> shape{0, 3 * 5931642};
	std::uniform_int_distribution<int32_t> pitch{1 << 22, 1 << 26};
	std::uniform_int_distribution<int32_t> level{0, 1 << 28};
	return {.oscillators = {hybrid(random), hybrid(random), hybrid(random), hybrid(random)},
	        .shapes = {shape(random), shape(random), shape(random), shape(random)},
	        .warperPitches = {pitch(random), pitch(random)},
	        .warperLevels = {level(random), level(random)}};
}

/// The furthest any unit's params (its shape if @p shapes, else the others) are from each worked out on its own, over
/// @p blocks blocks of one voice: every block ramps from the block before's, the first from its own
double worst_over_blocks(int32_t blocks, uint32_t seed, bool shapes) {
	std::mt19937 random{seed};
	const VirtualAnalogBlock shared = block();
	VirtualAnalogControls last;
	Values before{};
	double furthest = 0;
	for (int32_t i = 0; i < blocks; i++) {
		const Values now = random_values(random);
		const Values& from = (i == 0) ? now : before;
		std::array<OscillatorSetup, 2> oscillators;
		std::array<WarperSetup, 2> warpers;
		virtual_analog_setup::rampParams(now.rows(), shared, last, i == 0, oscillators, warpers);
		for (int32_t unit = 0; unit < 2; unit++) {
			const bool shaped = unit == 0;
			furthest = std::max(
			    {furthest,
			     worst(oscillators[unit].params, oscillator(from, unit, shaped), oscillator(now, unit, shaped), shapes),
			     worst(warpers[unit].params, warper(from, unit, kRatios[unit]), warper(now, unit, kRatios[unit]),
			           shapes)});
		}
		before = now;
	}
	return furthest;
}

} // namespace

describe va_glue(
    "virtual analog voice setup", $ {
	    it(
	        "ramps every unit's params from the block before's to this block's, each as its menu defines it", _ {
		        // To the bit, but for a shape, which is scaled by a rounded reciprocal where shape_of() divides: the
		        // float next to it at most (and at its menu's top, the float below 1)
		        expect(worst_over_blocks(2000, 1, true)).to_be_less_than(1.01);
		        expect(worst_over_blocks(2000, 1, false)).to_equal(0.0);
	        });

	    it(
	        "keeps a shape within 0 to 1 however far its param is patched", _ {
		        const VirtualAnalogBlock shared = block();
		        const Values values{.oscillators = {},
		                            .shapes = {INT32_MAX, 2 * 5931642, INT32_MAX, INT32_MAX},
		                            .warperPitches = {},
		                            .warperLevels = {}};
		        VirtualAnalogControls last;
		        std::array<OscillatorSetup, 2> oscillators;
		        std::array<WarperSetup, 2> warpers;
		        virtual_analog_setup::rampParams(values.rows(), shared, last, true, oscillators, warpers);
		        expect(warpers[0].params.shape.end).to_equal(1.f);
		        expect(warpers[1].params.shape.end).to_be_less_than(1.0000001f);
		        expect(warpers[1].params.shape.end).to_be_greater_than(0.9999998f);
		        expect(oscillators[0].params.shape.end).to_equal(1.f);
		        expect(oscillators[1].params.shape.end).to_equal(0.f); // the square's, which it doesn't use
	        });

	    it(
	        "ramps the oscillators' gains from half their amplitudes at the block's start to half those at its end", _ {
		        const std::array<int32_t, 2> from{100000000, 3};
		        const std::array<int32_t, 2> to{98520001, 262};
		        std::array<OscillatorSetup, 2> oscillators;
		        virtual_analog_setup::rampGains(from.data(), to.data(), oscillators);
		        for (int32_t s = 0; s < 2; s++) {
			        expect(oscillators[s].gain.start).to_equal(static_cast<float>(from[s]) * 0.5f);
			        expect(oscillators[s].gain.end).to_equal(static_cast<float>(to[s]) * 0.5f);
		        }
	        });
    });

CPPSPEC_SPEC(va_glue)
