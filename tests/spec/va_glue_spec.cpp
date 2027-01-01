#include "model/voice/paired_source_setup.h"
#include "model/voice/physical_exciter_mapping.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>

// A virtual analog voice hands its params to the engine four at a time (paired_source_setup.h). These check that
// against each param worked out on its own, a float at a time, as the units' menus define them.

namespace {

namespace analog = deluge::dsp::fixed::analog;
namespace paired_source_setup = ::paired_source_setup;
using analog::BlockParams;
using analog::OscillatorSetup;
using analog::WarperSetup;

/// A voice's final values of the params the engine reads, in the runs ParamRows points at
struct Values {
	std::array<int32_t, 4> oscillators;   ///< Osc 1's pulse width, osc 2's, osc 1's wave index, osc 2's
	std::array<int32_t, 4> shapes;        ///< Modulator 1's feedback, modulator 2's, carrier 1's, carrier 2's
	std::array<int32_t, 2> warperPitches; ///< Modulator 1's pitch adjust, modulator 2's
	std::array<int32_t, 2> warperLevels;  ///< Modulator 1's volume, modulator 2's
	std::array<int32_t, 2> warperTimbres; ///< Modulator 1's pulse width, modulator 2's

	[[nodiscard]] paired_source_setup::ParamRows rows() const {
		return {.oscillators = oscillators.data(),
		        .shapes = shapes.data(),
		        .warperPitches = warperPitches.data(),
		        .warperLevels = warperLevels.data(),
		        .warperTimbres = warperTimbres.data()};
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
	return std::min(static_cast<float>(value) / paired_source_setup::kFullShape, 1.f);
}

/// Oscillator @p s's params, with @p shaped whether its core uses its shape
Unit oscillator(const Values& values, int32_t s, bool shaped) {
	return {.timbre = static_cast<float>(values.oscillators[s]) * 0x1p-30f,
	        .colour = static_cast<float>(values.oscillators[2 + s]) * 0x1p-30f,
	        .shape = shaped ? shape_of(values.shapes[2 + s]) : 0.f};
}

/// A warper's params: its ratio, then the three its core takes
struct WarperUnit {
	float ratio;
	float timbre;
	float colour;
	float shape;
};

/// Warper @p m's params, at pitch @p ratio of its oscillator's
WarperUnit warper(const Values& values, int32_t m, float ratio) {
	return {.ratio = ratio * static_cast<float>(values.warperPitches[m]) * 0x1p-24f,
	        .timbre = static_cast<float>(values.warperTimbres[m]) * 0x1p-30f,
	        .colour =
	            static_cast<float>(values.warperLevels[m]) * paired_source_setup::warperLevelScale(AnalogWarpType::FM),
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

/// The same for a warper, whose ratio is its own ramp
double worst(const WarperSetup& setup, const WarperUnit& before, const WarperUnit& now, bool shapes) {
	if (shapes) {
		return std::max(ulps(setup.params.shape.start, before.shape), ulps(setup.params.shape.end, now.shape));
	}
	return std::max({ulps(setup.ratio.start, before.ratio), ulps(setup.ratio.end, now.ratio),
	                 ulps(setup.params.colour.start, before.colour), ulps(setup.params.colour.end, now.colour),
	                 ulps(setup.params.timbre.start, before.timbre), ulps(setup.params.timbre.end, now.timbre)});
}

const std::array<float, 2> kRatios{1.f, 3.5f};

/// A block's scales for a saw (which uses its shape) as osc 1 and a square (which doesn't) as osc 2, each warper of
/// type @p warp
PairedSourceBlock block(AnalogWarpType warp = AnalogWarpType::FM) {
	using paired_source_setup::kShapeScale;
	const float level = paired_source_setup::warperLevelScale(warp);
	return {.models = {},
	        .warpTypes = {},
	        .bandLimitAbove = 0,
	        .shapeScales = {kShapeScale, kShapeScale, kShapeScale, 0.f},
	        .warperScales = {kRatios[0] * 0x1p-24f, kRatios[1] * 0x1p-24f, level, level}};
}

/// a · b / 2^32, rounded down, as the firmware's multiply_32x32_rshift32()
int32_t times(int32_t a, int32_t b) {
	return static_cast<int32_t>((static_cast<int64_t>(a) * b) >> 32);
}

/// A modulator level menu's value @p menu (0 to 50) as its param's final value, as the firmware works it out: the
/// menu's value as the param's (computeFinalValueForStandardMenuItem()), that as the one "cable" into a volume param of
/// range 2^30 (Patcher::cableToLinearParamWithoutRangeAdjustment()), then the volume param's square law at a neutral
/// value of 2^25 (getFinalParameterValueVolume()). Nothing here saturates, short of patching
int32_t level_final(int32_t menu) {
	const int32_t preset = menu == 50  ? INT32_MAX
	                       : menu == 0 ? INT32_MIN
	                                   : static_cast<int32_t>((static_cast<uint32_t>(menu) * 85899345u) - 2147483648u);
	const int32_t positive = times(preset, 1 << 30) + (1 << 29); // 0 to 2^30, 2^29 the neutral "1"
	const int32_t patched = times(1 << 29, positive) << 3;
	return times((patched >> 16) * (patched >> 15), 1 << 25) << 5;
}

/// Warper 1's colour for a block at level param final value @p level, its warp @p warp
float warper_colour(int32_t level, AnalogWarpType warp) {
	const PairedSourceBlock shared = block(warp);
	const Values values{
	    .oscillators = {}, .shapes = {}, .warperPitches = {}, .warperLevels = {level, 0}, .warperTimbres = {}};
	PairedSourceControls last{};
	std::array<OscillatorSetup, 2> oscillators{};
	std::array<WarperSetup, 2> warpers{};
	paired_source_setup::rampParams(values.rows(), shared, last, true, oscillators, warpers);
	return warpers[0].params.colour.end;
}

/// The depth a ring warper takes from colour @p colour (RingWarp::render())
float ring_depth(float colour) {
	return std::min(std::abs(colour), 1.f);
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
	        .warperLevels = {level(random), level(random)},
	        .warperTimbres = {hybrid(random), hybrid(random)}};
}

/// The furthest any unit's params (its shape if @p shapes, else the others) are from each worked out on its own, over
/// @p blocks blocks of one voice: every block ramps from the block before's, the first from its own
double worst_over_blocks(int32_t blocks, uint32_t seed, bool shapes) {
	std::mt19937 random{seed};
	const PairedSourceBlock shared = block();
	PairedSourceControls last{};
	Values before{};
	double furthest = 0;
	for (int32_t i = 0; i < blocks; i++) {
		const Values now = random_values(random);
		const Values& from = (i == 0) ? now : before;
		std::array<OscillatorSetup, 2> oscillators{};
		std::array<WarperSetup, 2> warpers{};
		paired_source_setup::rampParams(now.rows(), shared, last, i == 0, oscillators, warpers);
		for (int32_t unit = 0; unit < 2; unit++) {
			const bool shaped = unit == 0;
			furthest = std::max(
			    {furthest,
			     worst(oscillators[unit].params, oscillator(from, unit, shaped), oscillator(now, unit, shaped), shapes),
			     worst(warpers[unit], warper(from, unit, kRatios[unit]), warper(now, unit, kRatios[unit]), shapes)});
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
		        const PairedSourceBlock shared = block();
		        const Values values{.oscillators = {},
		                            .shapes = {INT32_MAX, 2 * 5931642, INT32_MAX, INT32_MAX},
		                            .warperPitches = {},
		                            .warperLevels = {},
		                            .warperTimbres = {}};
		        PairedSourceControls last{};
		        std::array<OscillatorSetup, 2> oscillators{};
		        std::array<WarperSetup, 2> warpers{};
		        paired_source_setup::rampParams(values.rows(), shared, last, true, oscillators, warpers);
		        expect(warpers[0].params.shape.end).to_equal(1.f);
		        expect(warpers[1].params.shape.end).to_be_less_than(1.0000001f);
		        expect(warpers[1].params.shape.end).to_be_greater_than(0.9999998f);
		        expect(oscillators[0].params.shape.end).to_equal(1.f);
		        expect(oscillators[1].params.shape.end).to_equal(0.f); // the square's, which it doesn't use
	        });

	    it(
	        "keeps FM's and sync's colour in proportion to the level, to the bit, past the menu's top too", _ {
		        constexpr float scale = paired_source_setup::warperLevelScale(AnalogWarpType::FM);
		        for (const AnalogWarpType warp : {AnalogWarpType::FM, AnalogWarpType::SYNC, AnalogWarpType::OFF}) {
			        for (int32_t menu = 0; menu <= 50; menu++) {
				        const int32_t level = level_final(menu);
				        expect(warper_colour(level, warp)).to_equal(static_cast<float>(level) * scale);
			        }
			        for (const int32_t patched : {1 << 28, 1 << 29, INT32_MAX}) {
				        expect(warper_colour(patched, warp)).to_equal(static_cast<float>(patched) * scale);
			        }
		        }
	        });

	    it(
	        "takes a ring warper's depth from 0 to exactly 1 across its level's menu, by the same square law", _ {
		        expect(level_final(50)).to_equal(static_cast<int32_t>(paired_source_setup::kFullLevel));
		        expect(ring_depth(warper_colour(level_final(0), AnalogWarpType::RING))).to_equal(0.f);
		        expect(ring_depth(warper_colour(level_final(50), AnalogWarpType::RING))).to_equal(1.f);
		        float before = -1.f;
		        for (int32_t menu = 0; menu <= 50; menu++) {
			        const float depth = ring_depth(warper_colour(level_final(menu), AnalogWarpType::RING));
			        // Rising all the way: no step at the top that changes nothing
			        expect(depth).to_be_greater_than(before);
			        before = depth;
			        const double square = (menu / 50.) * (menu / 50.);
			        expect(std::abs(static_cast<double>(depth) - square)).to_be_less_than(2e-4);
			        if (std::getenv("VA_SPEC_WORST") != nullptr
			            && (menu == 12 || menu == 25 || menu == 37 || menu == 50)) {
				        std::fprintf(
				            stderr, "ring depth at level %d: %.5f (was %.5f)\n", menu, static_cast<double>(depth),
				            static_cast<double>(ring_depth(warper_colour(level_final(menu), AnalogWarpType::FM))));
			        }
		        }
		        // Patched past the top: still full
		        for (const int32_t patched : {level_final(50) + 1, 1 << 28, INT32_MAX}) {
			        expect(ring_depth(warper_colour(patched, AnalogWarpType::RING))).to_equal(1.f);
		        }
	        });

	    it(
	        "ramps the oscillators' gains from half their amplitudes at the block's start to half those at its end", _ {
		        const std::array<int32_t, 2> from{100000000, 3};
		        const std::array<int32_t, 2> to{98520001, 262};
		        std::array<OscillatorSetup, 2> oscillators{};
		        paired_source_setup::rampGains(from.data(), to.data(), oscillators);
		        const auto physicalGains = paired_source_setup::sourceGainRamps(from.data(), to.data());
		        for (int32_t s = 0; s < 2; s++) {
			        expect(oscillators[s].gain.start).to_equal(static_cast<float>(from[s]) * 0.5f);
			        expect(oscillators[s].gain.end).to_equal(static_cast<float>(to[s]) * 0.5f);
			        expect(physicalGains[s].start).to_equal(oscillators[s].gain.start);
			        expect(physicalGains[s].end).to_equal(oscillators[s].gain.end);
		        }
	        });

	    it(
	        "says which modulator controls each warp reads", _ {
		        using enum WarperControl;
		        using T = AnalogWarpType;
		        struct Row {
			        T type;
			        bool ratio, level, feedback, timbre, phase;
		        };
		        for (const Row r :
		             {Row{T::OFF, false, false, false, false, false}, Row{T::FM, true, true, true, false, true},
		              Row{T::RING, true, true, true, false, true}, Row{T::SYNC, true, false, false, false, true},
		              Row{T::PHASE_DISTORTION, true, true, true, true, true},
		              Row{T::STRING, true, true, true, true, false}, Row{T::BAR, true, true, true, true, false},
		              Row{T::BELL, true, true, true, true, false}, Row{T::DRUM, true, true, true, true, false}}) {
			        expect(warpUses(r.type, RATIO)).to_equal(r.ratio);
			        expect(warpUses(r.type, LEVEL)).to_equal(r.level);
			        expect(warpUses(r.type, FEEDBACK)).to_equal(r.feedback);
			        expect(warpUses(r.type, TIMBRE)).to_equal(r.timbre);
			        expect(warpUses(r.type, PHASE)).to_equal(r.phase);
			        // Each warper mode asks the type, for its own types. OFF is both modes' own
			        if (static_cast<int32_t>(r.type) < kNumAnalogWarpTypes) {
				        expect(modulatorControlApplies(SynthMode::VIRTUAL_ANALOG, r.type, LEVEL)).to_equal(r.level);
				        expect(modulatorControlApplies(SynthMode::VIRTUAL_ANALOG, r.type, PHASE)).to_equal(r.phase);
			        }
			        if (r.type == T::OFF || static_cast<int32_t>(r.type) >= kNumAnalogWarpTypes) {
				        expect(modulatorControlApplies(SynthMode::PHYSICAL, r.type, LEVEL)).to_equal(r.level);
				        expect(modulatorControlApplies(SynthMode::PHYSICAL, r.type, PHASE)).to_equal(r.phase);
			        }
		        }
	        });

	    it(
	        "treats the other mode's warp types as off", _ {
		        for (const WarperControl c : {WarperControl::RATIO, WarperControl::LEVEL, WarperControl::FEEDBACK,
		                                      WarperControl::TIMBRE, WarperControl::PHASE}) {
			        expect(modulatorControlApplies(SynthMode::VIRTUAL_ANALOG, AnalogWarpType::STRING, c)).to_be_false();
			        expect(modulatorControlApplies(SynthMode::VIRTUAL_ANALOG, AnalogWarpType::DRUM, c)).to_be_false();
			        expect(modulatorControlApplies(SynthMode::PHYSICAL, AnalogWarpType::FM, c)).to_be_false();
			        expect(modulatorControlApplies(SynthMode::PHYSICAL, AnalogWarpType::SYNC, c)).to_be_false();
			        expect(modulatorControlApplies(SynthMode::PHYSICAL, AnalogWarpType::RING, c)).to_be_false();
		        }
		        expect(modulatorControlApplies(SynthMode::VIRTUAL_ANALOG, AnalogWarpType::SYNC, WarperControl::LEVEL))
		            .to_be_false();
		        expect(modulatorControlApplies(SynthMode::PHYSICAL, AnalogWarpType::BELL, WarperControl::FEEDBACK))
		            .to_be_true();
		        expect(modulatorControlApplies(SynthMode::PHYSICAL, AnalogWarpType::STRING, WarperControl::RATIO))
		            .to_be_true();
	        });

	    it(
	        "converts shared physical endpoints from the same vector parameter rows", _ {
		        std::mt19937 random{17};
		        const Values values = random_values(random);
		        const paired_source_setup::PairedSourceEndpoints endpoints =
		            paired_source_setup::sourceEndpoints(values.rows(), block());
		        for (int32_t source = 0; source < 2; source++) {
			        const Unit osc = oscillator(values, source, source == 0);
			        const WarperUnit mod = warper(values, source, kRatios[source]);
			        expect(ulps(endpoints.oscillators[source].timbre, osc.timbre)).to_be_less_than(1.1);
			        expect(ulps(endpoints.oscillators[source].colour, osc.colour)).to_be_less_than(1.1);
			        expect(ulps(endpoints.oscillators[source].shape, osc.shape)).to_be_less_than(1.1);
			        expect(ulps(endpoints.ratios[source], mod.ratio)).to_be_less_than(1.1);
			        // A resonator's timbre is its modulator's pulse width, exactly as the virtual analog warper's
			        expect(endpoints.warpers[source].timbre).to_equal(mod.timbre);
			        expect(ulps(endpoints.warpers[source].colour, mod.colour)).to_be_less_than(1.1);
			        expect(ulps(endpoints.warpers[source].shape, mod.shape)).to_be_less_than(1.1);
		        }
	        });

	    it(
	        "gives a resonator the end of the virtual analog warper's ramps: the block's own values", _ {
		        std::mt19937 random{23};
		        const Values before = random_values(random);
		        const Values now = random_values(random);
		        const PairedSourceBlock shared = block();
		        PairedSourceControls last{};
		        std::array<OscillatorSetup, 2> oscillators{};
		        std::array<WarperSetup, 2> warpers{};
		        paired_source_setup::rampParams(before.rows(), shared, last, true, oscillators, warpers);
		        paired_source_setup::rampParams(now.rows(), shared, last, false, oscillators, warpers);
		        const paired_source_setup::PairedSourceEndpoints endpoints =
		            paired_source_setup::sourceEndpoints(now.rows(), shared);
		        for (int32_t m = 0; m < 2; m++) {
			        expect(endpoints.ratios[m]).to_equal(warpers[m].ratio.end);
			        expect(endpoints.warpers[m].timbre).to_equal(warpers[m].params.timbre.end);
			        expect(endpoints.warpers[m].colour).to_equal(warpers[m].params.colour.end);
			        expect(endpoints.warpers[m].shape).to_equal(warpers[m].params.shape.end);
		        }
	        });

	    it(
	        "leaves the FM mode's modulators as they were, and others without any", _ {
		        for (const AnalogWarpType t : {AnalogWarpType::OFF, AnalogWarpType::SYNC}) { // its type is ignored
			        expect(modulatorControlApplies(SynthMode::FM, t, WarperControl::LEVEL)).to_be_true();
			        expect(modulatorControlApplies(SynthMode::FM, t, WarperControl::FEEDBACK)).to_be_true();
			        expect(modulatorControlApplies(SynthMode::FM, t, WarperControl::RATIO)).to_be_true();
			        expect(modulatorControlApplies(SynthMode::FM, t, WarperControl::PHASE)).to_be_true();
			        expect(modulatorControlApplies(SynthMode::FM, t, WarperControl::TIMBRE)).to_be_false();
			        expect(modulatorControlApplies(SynthMode::SUBTRACTIVE, t, WarperControl::LEVEL)).to_be_false();
			        expect(modulatorControlApplies(SynthMode::RINGMOD, t, WarperControl::RATIO)).to_be_false();
		        }
	        });

	    it(
	        "maps physical oscillator choices and aliases through the shared table", _ {
		        using deluge::dsp::fixed::physical::Exciter;
		        using deluge::model::voice::physicalExciterFor;
		        expect(physicalExciterFor(OscType::SAW) == Exciter::PLUCK).to_be_true();
		        expect(physicalExciterFor(OscType::SINE) == Exciter::STRIKE).to_be_true();
		        expect(physicalExciterFor(OscType::SQUARE) == Exciter::NOISE).to_be_true();
		        expect(physicalExciterFor(OscType::ANALOG_SQUARE) == Exciter::NOISE).to_be_true();
		        expect(physicalExciterFor(OscType::TRIANGLE) == Exciter::PITCHED_NOISE).to_be_true();
		        expect(physicalExciterFor(OscType::ANALOG_SAW_2) == Exciter::PULSED).to_be_true();
		        expect(deluge::model::voice::kPhysicalOscillatorTypes.size() == 5).to_be_true();
		        expect(physicalExciterFor(OscType::SAMPLE) == Exciter::PLUCK).to_be_true();
	        });

	    it(
	        "takes a phase distortion warper's amount as a ring warper's depth", _ {
		        for (const int32_t menu : {0, 10, 25, 50}) {
			        expect(warper_colour(level_final(menu), AnalogWarpType::PHASE_DISTORTION))
			            .to_equal(warper_colour(level_final(menu), AnalogWarpType::RING));
		        }
	        });

	    it(
	        "starts a phase distortion warper's bends in step with its oscillator, wherever that is", _ {
		        constexpr int32_t kUnpatched = 1 << 24;
		        expect(bendsInStep(0u, 137, kUnpatched, 5u)).to_equal(5u);
		        expect(bendsInStep(0x40000000u, 100, kUnpatched, 0u)).to_equal(0x40000000u);
		        expect(bendsInStep(0x40000000u, 300, kUnpatched, 0u)).to_equal(0xC0000000u);
		        expect(bendsInStep(0x40000000u, 500, kUnpatched, 0x10000000u)).to_equal(0x50000000u); // a cycle past
		        expect(bendsInStep(0x80000000u, 50, kUnpatched, 0u)).to_equal(0x40000000u);
		        expect(bendsInStep(0xC0000000u, 33, 3 * kUnpatched, 0u)).to_equal(0xC0000000u); // exactly a third
		        expect(bendsInStep(0xFFFFFFFFu, 3200, kUnpatched, 0u)).to_equal(0xFFFFFFE0u);
		        // Patched up an octave, and as far as it goes: no more than 32 bends, as they're rendered
		        expect(bendsInStep(0x30000000u, 100, 2 * kUnpatched, 0u)).to_equal(0x60000000u);
		        expect(bendsInStep(0x01000001u, 3200, std::numeric_limits<int32_t>::max(), 0u)).to_equal(0x20000020u);
	        });

	    it(
	        "plays a ratio at a subharmonic's hundredths as exactly that, and any other as it is", _ {
		        for (int32_t n = 2; n <= 12; n++) {
			        const auto hundredths = static_cast<int32_t>(std::lround(100. / n));
			        expect(subharmonicOf(hundredths)).to_equal(n);
			        expect(warpRatio(hundredths)).to_equal(1.f / static_cast<float>(n));
		        }
		        for (const int32_t hundredths : {1, 7, 12, 32, 34, 49, 51, 100, 150, 3200}) {
			        expect(subharmonicOf(hundredths)).to_equal(0);
			        expect(warpRatio(hundredths)).to_equal(static_cast<float>(hundredths) * 0.01f);
		        }
	        });

	    it(
	        "turns a ratio by halves, and below a half by subharmonics", _ {
		        const std::array<int32_t, 14> down{150, 100, 50, 33, 25, 20, 17, 14, 13, 11, 10, 9, 8, 8};
		        for (size_t i = 0; i < down.size(); i++) {
			        expect(steppedWarpRatio(150, -static_cast<int32_t>(i))).to_equal(down[i]);
		        }
		        for (int32_t i = 0; i < 13; i++) {
			        expect(steppedWarpRatio(8, i)).to_equal(down[12 - i]);
		        }
		        // From between two, onto the next that way
		        expect(steppedWarpRatio(137, 1)).to_equal(150);
		        expect(steppedWarpRatio(137, -1)).to_equal(100);
		        expect(steppedWarpRatio(40, 1)).to_equal(50);
		        expect(steppedWarpRatio(40, -1)).to_equal(33);
		        // The ends: a finer digit goes on down to 0.01
		        expect(steppedWarpRatio(3180, 3)).to_equal(3200);
		        expect(steppedWarpRatio(3, -1)).to_equal(3);
		        expect(steppedWarpRatio(1, 1)).to_equal(8);
	        });

	    it(
	        "saves and loads every warp type by its word, and a word it doesn't know as FM", _ {
		        for (const AnalogWarpType type :
		             {AnalogWarpType::OFF, AnalogWarpType::FM, AnalogWarpType::SYNC, AnalogWarpType::RING,
		              AnalogWarpType::PHASE_DISTORTION, AnalogWarpType::STRING, AnalogWarpType::BAR,
		              AnalogWarpType::BELL, AnalogWarpType::DRUM}) {
			        expect(stringToWarpType(warpTypeToString(type)) == type).to_be_true();
		        }
		        // "modal" was a draft's: draft files aren't kept working
		        expect(stringToWarpType("modal") == AnalogWarpType::FM).to_be_true();
		        expect(stringToWarpType("") == AnalogWarpType::FM).to_be_true();
	        });
    });

CPPSPEC_SPEC(va_glue)
