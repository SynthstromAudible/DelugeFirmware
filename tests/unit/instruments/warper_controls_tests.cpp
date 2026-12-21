// The complex mode's modulator controls as its warp types use them (warpUses()): a cable goes to a control only where
// the modulator's warp reads it, as its menu shows only then, and changing the type sets the patching up again so a
// cable stops or starts acting at once.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "modulation/patch/patch_cable_set.h"

namespace {

using params::LOCAL_MODULATOR_0_FEEDBACK;
using params::LOCAL_MODULATOR_0_PHASE_WIDTH;
using params::LOCAL_MODULATOR_0_PITCH_ADJUST;
using params::LOCAL_MODULATOR_0_VOLUME;
using params::LOCAL_MODULATOR_1_FEEDBACK;
using params::LOCAL_MODULATOR_1_PHASE_WIDTH;
using params::LOCAL_MODULATOR_1_PITCH_ADJUST;
using params::LOCAL_MODULATOR_1_VOLUME;

constexpr int32_t kLow = INT32_MIN; // a level's or feedback's bottom: off
constexpr int32_t kUp = 0;          // halfway

// A complex sound whose modulators are both of type @p type, their levels and feedbacks at @p level
void complexSynth(Instruments& world, AnalogWarpType type, int32_t level) {
	world.synth->synthMode = SynthMode::VIRTUAL_ANALOG;
	world.synth->analogWarpTypes = {type, type};
	PatchedParamSet& set = *world.synth_clip->paramManager.getPatchedParamSet();
	for (const int32_t p :
	     {LOCAL_MODULATOR_0_VOLUME, LOCAL_MODULATOR_1_VOLUME, LOCAL_MODULATOR_0_FEEDBACK, LOCAL_MODULATOR_1_FEEDBACK}) {
		set.params[p].setCurrentValueBasicForSetup(level);
	}
}

// A physical sound whose resonators are both of type @p type, their levels and feedbacks at @p level
void physicalSynth(Instruments& world, AnalogWarpType type, int32_t level) {
	complexSynth(world, type, level);
	world.synth->synthMode = SynthMode::PHYSICAL;
}

PatchCableAcceptance acceptance(Instruments& world, int32_t p) {
	return world.synth->maySourcePatchToParam(PatchSource::LFO_GLOBAL_1, p, &world.synth_clip->paramManager);
}

bool allowed(Instruments& world, int32_t p) {
	return acceptance(world, p) == PatchCableAcceptance::ALLOWED;
}

bool disallowed(Instruments& world, int32_t p) {
	return acceptance(world, p) == PatchCableAcceptance::DISALLOWED;
}

int32_t usableCables(Instruments& world) {
	return world.synth_clip->paramManager.getPatchCableSet()->numUsablePatchCables;
}

} // namespace

TEST_GROUP(WarperControlTests){};

// Sync reads only its ratio: a cable to its pitch (the classic sync sweep) acts with its level at the bottom, where
// its level menu, which it doesn't read, can't be turned up. Cables to the level and feedback it doesn't read don't act
TEST(WarperControlTests, ASyncWarpersPitchTakesACableWhateverItsLevel) {
	Instruments world;
	complexSynth(world, AnalogWarpType::SYNC, kLow);
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_PITCH_ADJUST));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_1_PITCH_ADJUST));
	CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_0_VOLUME));
	CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_1_VOLUME));
	CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_0_FEEDBACK));
	CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_1_FEEDBACK));
}

// FM and ring read their level: at its bottom they do nothing, so cables to their pitch and feedback wait for it, as
// the FM mode's do
TEST(WarperControlTests, AnFmOrRingWarpersCablesWaitForItsLevel) {
	for (const AnalogWarpType type : {AnalogWarpType::FM, AnalogWarpType::RING}) {
		Instruments world;
		complexSynth(world, type, kLow);
		CHECK_TRUE(acceptance(world, LOCAL_MODULATOR_0_PITCH_ADJUST) == PatchCableAcceptance::EDITABLE);
		CHECK_TRUE(acceptance(world, LOCAL_MODULATOR_0_FEEDBACK) == PatchCableAcceptance::EDITABLE);
		complexSynth(world, type, kUp);
		CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_PITCH_ADJUST));
		CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_VOLUME));
		CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_FEEDBACK));
		CHECK_TRUE(allowed(world, LOCAL_MODULATOR_1_FEEDBACK));
		CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_0_PHASE_WIDTH)); // no warp reads its timbre yet
	}
}

// A modulator that's off reads nothing
TEST(WarperControlTests, AnOffWarperTakesNoCables) {
	Instruments world;
	complexSynth(world, AnalogWarpType::OFF, kUp);
	for (const int32_t p : {LOCAL_MODULATOR_0_PITCH_ADJUST, LOCAL_MODULATOR_0_VOLUME, LOCAL_MODULATOR_0_FEEDBACK,
	                        LOCAL_MODULATOR_0_PHASE_WIDTH}) {
		CHECK_TRUE(disallowed(world, p));
	}
}

// The FM mode keeps its rules, whatever type was left from the complex mode
TEST(WarperControlTests, TheFmModesModulatorsKeepTheirRules) {
	Instruments world;
	complexSynth(world, AnalogWarpType::SYNC, kLow);
	world.synth->synthMode = SynthMode::FM;
	CHECK_TRUE(acceptance(world, LOCAL_MODULATOR_0_PITCH_ADJUST) == PatchCableAcceptance::EDITABLE);
	CHECK_TRUE(acceptance(world, LOCAL_MODULATOR_0_FEEDBACK) == PatchCableAcceptance::EDITABLE);
	complexSynth(world, AnalogWarpType::SYNC, kUp);
	world.synth->synthMode = SynthMode::FM;
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_PITCH_ADJUST));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_VOLUME));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_FEEDBACK));
	CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_0_PHASE_WIDTH));
}

// A cable to a modulator's feedback stops acting when its type changes to sync, which doesn't read it, and acts again
// when it changes back: the cable itself is kept
TEST(WarperControlTests, ChangingAWarpersTypeSetsItsCablesUpAgain) {
	Instruments world;
	complexSynth(world, AnalogWarpType::FM, kUp);
	ParamDescriptor destination;
	destination.setToHaveParamOnly(LOCAL_MODULATOR_0_FEEDBACK);
	PatchCableSet& cables = *world.synth_clip->paramManager.getPatchCableSet();
	CHECK(cables.getPatchCableIndex(PatchSource::LFO_GLOBAL_1, destination, nullptr, true) != 255);
	world.synth->setupPatchingForAllParamManagers(world.song);
	const int32_t withFm = usableCables(world);

	world.synth->setAnalogWarpType(0, AnalogWarpType::SYNC, world.song);
	CHECK_EQUAL(withFm - 1, usableCables(world));
	CHECK(cables.getPatchCableIndex(PatchSource::LFO_GLOBAL_1, destination) != 255);

	world.synth->setAnalogWarpType(0, AnalogWarpType::FM, world.song);
	CHECK_EQUAL(withFm, usableCables(world));
}

// A resonator reads its level (its damping), its ratio and its feedback (its stiffness or structure) at any value, and
// the lowest damping rings longest: cables to them act with the level and feedback at their bottom
TEST(WarperControlTests, AResonatorsCablesActAtAnyLevel) {
	Instruments world;
	physicalSynth(world, AnalogWarpType::STRING, kLow);
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_VOLUME));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_1_VOLUME));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_PITCH_ADJUST));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_1_PITCH_ADJUST));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_FEEDBACK));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_1_FEEDBACK));
}

// A modulator whose resonator is off reads nothing
TEST(WarperControlTests, AnOffResonatorTakesNoCables) {
	Instruments world;
	physicalSynth(world, AnalogWarpType::OFF, kUp);
	for (const int32_t p : {LOCAL_MODULATOR_0_VOLUME, LOCAL_MODULATOR_1_VOLUME, LOCAL_MODULATOR_0_PITCH_ADJUST,
	                        LOCAL_MODULATOR_1_PITCH_ADJUST, LOCAL_MODULATOR_0_FEEDBACK, LOCAL_MODULATOR_1_FEEDBACK}) {
		CHECK_TRUE(disallowed(world, p));
	}
}

// No resonator reads its modulator's pulse width
TEST(WarperControlTests, AResonatorsPulseWidthTakesNoCable) {
	Instruments world;
	physicalSynth(world, AnalogWarpType::STRING, kUp);
	CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_0_PHASE_WIDTH));
	CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_1_PHASE_WIDTH));
}

// A cable to a modulator's feedback acts once its resonator goes from off to a string, and stops again when it goes
// back to off: the cable itself is kept
TEST(WarperControlTests, ChangingAResonatorsTypeSetsItsCablesUpAgain) {
	Instruments world;
	physicalSynth(world, AnalogWarpType::OFF, kLow);
	ParamDescriptor destination;
	destination.setToHaveParamOnly(LOCAL_MODULATOR_0_FEEDBACK);
	PatchCableSet& cables = *world.synth_clip->paramManager.getPatchCableSet();
	CHECK(cables.getPatchCableIndex(PatchSource::LFO_GLOBAL_1, destination, nullptr, true) != 255);
	world.synth->setupPatchingForAllParamManagers(world.song);
	const int32_t withOff = usableCables(world);

	world.synth->setAnalogWarpType(0, AnalogWarpType::STRING, world.song);
	CHECK_EQUAL(withOff + 1, usableCables(world));
	CHECK(cables.getPatchCableIndex(PatchSource::LFO_GLOBAL_1, destination) != 255);

	world.synth->setAnalogWarpType(0, AnalogWarpType::OFF, world.song);
	CHECK_EQUAL(withOff, usableCables(world));
}
