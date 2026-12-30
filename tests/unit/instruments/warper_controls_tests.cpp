// The complex mode's modulator controls as its warp types use them (warpUses()): a cable goes to a control only where
// the modulator's warp reads it, as its menu shows only then, and changing the type sets the patching up again so a
// cable stops or starts acting at once.
#include "CppUTest/TestHarness.h"
#include "gui/menu_item/modulator/destination.h"
#include "gui/menu_item/modulator/detune.h"
#include "gui/menu_item/modulator/pulse_width.h"
#include "gui/menu_item/osc/source/feedback.h"
#include "gui/menu_item/value_scaling.h"
#include "gui/ui/menus.h"
#include "gui/ui/sound_editor.h"
#include "instruments.h"
#include "model/voice/paired_source_setup.h"
#include "model/voice/physical_pool.h"
#include "model/voice/voice.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "render_values.h"
#include <cmath>

namespace deluge::gui {
extern menu_item::modulator::Destination modulatorDestMenu;
extern menu_item::modulator::Detune modulator0DetuneMenu;
extern menu_item::modulator::Detune modulator1DetuneMenu;
extern menu_item::modulator::PulseWidth modulator0PulseWidthMenu;
extern menu_item::osc::source::Feedback source0FeedbackMenu;
extern menu_item::osc::source::Feedback source1FeedbackMenu;
} // namespace deluge::gui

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
		CHECK_TRUE(disallowed(world, LOCAL_MODULATOR_0_PHASE_WIDTH)); // they don't read its timbre
	}
}

// Phase distortion reads everything a modulator has. Its cables wait for its level, but not for its feedback: that's
// how sharp its bends are, and they're there at the bottom of it
TEST(WarperControlTests, APhaseDistortionWarpersCablesWaitForItsLevelAlone) {
	Instruments world;
	complexSynth(world, AnalogWarpType::PHASE_DISTORTION, kLow);
	for (const int32_t p :
	     {LOCAL_MODULATOR_0_PITCH_ADJUST, LOCAL_MODULATOR_0_FEEDBACK, LOCAL_MODULATOR_0_PHASE_WIDTH}) {
		CHECK_TRUE(acceptance(world, p) == PatchCableAcceptance::EDITABLE);
	}
	complexSynth(world, AnalogWarpType::PHASE_DISTORTION, kUp);
	world.synth_clip->paramManager.getPatchedParamSet()
	    ->params[LOCAL_MODULATOR_0_FEEDBACK]
	    .setCurrentValueBasicForSetup(kLow);
	for (const int32_t p : {LOCAL_MODULATOR_0_PITCH_ADJUST, LOCAL_MODULATOR_0_VOLUME, LOCAL_MODULATOR_0_FEEDBACK,
	                        LOCAL_MODULATOR_0_PHASE_WIDTH, LOCAL_MODULATOR_1_FEEDBACK}) {
		CHECK_TRUE(allowed(world, p));
	}
}

// A sound switched to the complex or physical mode starts with its modulators in tune
TEST(WarperControlTests, SwitchingIntoAPairedModeStartsWithNoDetune) {
	for (const SynthMode mode : {SynthMode::VIRTUAL_ANALOG, SynthMode::PHYSICAL}) {
		Instruments world;
		world.synth->analogWarpDetunes = {20, -20};
		world.synth->setSynthMode(mode, world.song);
		CHECK_EQUAL(0, world.synth->analogWarpDetunes[0]);
		CHECK_EQUAL(0, world.synth->analogWarpDetunes[1]);
	}
}

// A modulator's detune moves its own ratio by that many cents, and nothing else of either's, in both modes
TEST(WarperControlTests, AModulatorsDetuneMovesItsOwnRatio) {
	Instruments world;
	for (const auto blockOf : {virtualAnalogBlock, physicalBlock}) {
		world.synth->analogWarpRatios = {100, 300};
		world.synth->analogWarpDetunes = {0, 0};
		const PairedSourceBlock tuned = blockOf(*world.synth);
		for (const int32_t cents : {-50, -1, 20, 50}) {
			world.synth->analogWarpDetunes = {0, static_cast<int8_t>(cents)};
			const PairedSourceBlock detuned = blockOf(*world.synth);
			CHECK_EQUAL(tuned.warperScales[0], detuned.warperScales[0]);
			DOUBLES_EQUAL(cents, 1200. * std::log2(detuned.warperScales[1] / tuned.warperScales[1]), 0.02);
			CHECK_EQUAL(tuned.warperScales[2], detuned.warperScales[2]);
			CHECK_EQUAL(tuned.warperScales[3], detuned.warperScales[3]);
		}
	}
}

// The detune menu shows where the ratio does in the complex and physical modes, and is behind the ratio's pad
TEST(WarperControlTests, TheDetuneMenuIsBehindTheRatio) {
	Instruments world;
	auto& menu = deluge::gui::modulator0DetuneMenu;
	for (const AnalogWarpType type :
	     {AnalogWarpType::FM, AnalogWarpType::SYNC, AnalogWarpType::RING, AnalogWarpType::PHASE_DISTORTION}) {
		complexSynth(world, type, kUp);
		CHECK_TRUE(menu.isRelevant(world.synth, 0));
	}
	complexSynth(world, AnalogWarpType::OFF, kUp);
	CHECK_FALSE(menu.isRelevant(world.synth, 0));
	physicalSynth(world, AnalogWarpType::STRING, kUp);
	CHECK_TRUE(menu.isRelevant(world.synth, 0));
	physicalSynth(world, AnalogWarpType::OFF, kUp);
	CHECK_FALSE(menu.isRelevant(world.synth, 0));
	complexSynth(world, AnalogWarpType::FM, kUp);
	world.synth->synthMode = SynthMode::FM;
	CHECK_FALSE(menu.isRelevant(world.synth, 0));

	POINTERS_EQUAL(&menu, paramShortcutsForSoundsSecondLayer[4][1]);
	POINTERS_EQUAL(&deluge::gui::modulator1DetuneMenu, paramShortcutsForSoundsSecondLayer[5][1]);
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

// A resonator reads its level (its output level), its ratio and its feedback (its stiffness or structure) at any value:
// cables to them act with the level and feedback at their bottom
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

// A resonator reads its modulator's pulse width as its damping, so it takes a cable to it. An off one reads nothing
TEST(WarperControlTests, AResonatorsPulseWidthTakesACable) {
	Instruments world;
	physicalSynth(world, AnalogWarpType::STRING, kUp);
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_0_PHASE_WIDTH));
	CHECK_TRUE(allowed(world, LOCAL_MODULATOR_1_PHASE_WIDTH));
	physicalSynth(world, AnalogWarpType::OFF, kUp);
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

// A physical sound's routing: which of its resonators sound whatever their own exciters do, and what a voice keeps for
// one whose exciter isn't part of the note
TEST_GROUP(PhysicalRoutingTests){};

namespace {
// The synth in the physical mode with resonators @p first and @p second and @p routing
void routedSynth(Instruments& world, AnalogWarpType first, AnalogWarpType second, PhysicalRouting routing) {
	world.synth->setSynthMode(SynthMode::PHYSICAL, world.song);
	world.synth->analogWarpTypes = {first, second};
	world.synth->physicalRouting = routing;
}

// The stack the synth's clip is edited and played through
ModelStackWithThreeMainThings* synthStack(Instruments& world, std::array<char, MODEL_STACK_MAX_SIZE>& memory) {
	return world.stack(memory)
	    ->addTimelineCounter(world.synth_clip)
	    ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager);
}
} // namespace

// Pairs feeds each resonator from its own exciter alone. Chain and Parallel feed a resonator from the other exciter, or
// Chain's second from the first resonator, but for an OFF one, which only passes its own exciter out
TEST(PhysicalRoutingTests, AResonatorIsNeededWhereTheRoutingFeedsItFromElsewhere) {
	using enum AnalogWarpType;
	Instruments world;
	routedSynth(world, STRING, BELL, PhysicalRouting::PAIRS);
	CHECK_FALSE(physicalResonatorNeeded(*world.synth, 0));
	CHECK_FALSE(physicalResonatorNeeded(*world.synth, 1));
	for (const PhysicalRouting routing : {PhysicalRouting::CHAIN, PhysicalRouting::PARALLEL}) {
		routedSynth(world, STRING, BELL, routing);
		CHECK_TRUE(physicalResonatorNeeded(*world.synth, 0));
		CHECK_TRUE(physicalResonatorNeeded(*world.synth, 1));
		routedSynth(world, OFF, DRUM, routing);
		CHECK_FALSE(physicalResonatorNeeded(*world.synth, 0));
		CHECK_TRUE(physicalResonatorNeeded(*world.synth, 1));
		routedSynth(world, BAR, OFF, routing);
		CHECK_TRUE(physicalResonatorNeeded(*world.synth, 0));
		CHECK_FALSE(physicalResonatorNeeded(*world.synth, 1));
	}
	// Another mode's sound has no resonators, whatever it holds
	routedSynth(world, STRING, BELL, PhysicalRouting::PARALLEL);
	world.synth->setSynthMode(SynthMode::VIRTUAL_ANALOG, world.song);
	world.synth->analogWarpTypes = {STRING, BELL};
	CHECK_FALSE(physicalResonatorNeeded(*world.synth, 0));
	CHECK_FALSE(physicalResonatorNeeded(*world.synth, 1));
}

// Switching into the physical mode leaves both resonators undamped, their modulators' pulse widths at their menus'
// bottom, and at full level, their modulators' levels at 50: so its first note rings as long as it can, as loud as a
// resonator was before it had a level
TEST(PhysicalRoutingTests, SwitchingIntoThePhysicalModeLeavesTheResonatorsUndampedAtFullLevel) {
	Instruments world;
	PatchedParamSet& set = *world.synth_clip->paramManager.getPatchedParamSet();
	for (const int32_t p : {LOCAL_MODULATOR_0_PHASE_WIDTH, LOCAL_MODULATOR_1_PHASE_WIDTH, LOCAL_MODULATOR_0_VOLUME,
	                        LOCAL_MODULATOR_1_VOLUME}) {
		set.params[p].setCurrentValueBasicForSetup(0);
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	CHECK(world.synth->changeSynthMode(SynthMode::PHYSICAL, world.song, synthStack(world, memory)) == Error::NONE);
	for (const int32_t p : {LOCAL_MODULATOR_0_PHASE_WIDTH, LOCAL_MODULATOR_1_PHASE_WIDTH}) {
		CHECK_EQUAL(kMinMenuRelativeValue, computeCurrentValueForPan(world.ofSynth(p)));
		// A voice reads it as −1, the bottom of a hybrid param's final values: no damping
		CHECK_EQUAL(-(1 << 30), render_values::patched(*world.synth, world.synth_clip->paramManager, p));
	}
	for (const int32_t p : {LOCAL_MODULATOR_0_VOLUME, LOCAL_MODULATOR_1_VOLUME}) {
		CHECK_EQUAL(kMaxMenuValue, computeCurrentValueForStandardMenuItem(world.ofSynth(p)));
		// A voice reads it as level 1
		CHECK_EQUAL(static_cast<int32_t>(paired_source_setup::kFullLevel),
		            render_values::patched(*world.synth, world.synth_clip->paramManager, p));
	}
}

// A phase distortion warper's bends start in step with an oscillator that starts anywhere, at the ratio they're
// rendered at: its modulator's pitch param counts
TEST(PhysicalRoutingTests, PhaseDistortionsBendsStartInStepAtTheirPatchedRatio) {
	Instruments world;
	complexSynth(world, AnalogWarpType::PHASE_DISTORTION, kUp);
	Sound& sound = *world.synth;
	sound.oscRetriggerPhase.fill(0xFFFFFFFF);
	sound.modulatorRetriggerPhase.fill(0);
	sound.analogWarpRatios.fill(100);
	ParamManagerForTimeline& params = world.synth_clip->paramManager;
	params.getPatchedParamSet()->params[LOCAL_MODULATOR_0_PITCH_ADJUST].setCurrentValueBasicForSetup(0x20000000);
	sound.setupPatchingForAllParamManagers(world.song);
	sound.patcher.performInitialPatching(sound, params);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	std::array<int16_t, kNumExpressionDimensions> mpe{};
	sound.noteOnPostArpeggiator(synthStack(world, memory)->addSoundFlags(), 57, 57, 100, mpe.data(), 0, 0, 0);
	CHECK_EQUAL(1, sound.numActiveVoices());
	const Voice& voice = *sound.voices()[0];
	const int32_t pitch = voice.paramFinalValues[LOCAL_MODULATOR_0_PITCH_ADJUST];
	const auto& units = voice.unisonParts[0].sources[0].oscAux.analog;
	const uint32_t oscillator = units.oscillator.phase;
	const uint32_t bends = units.warper.phase;
	sound.killAllVoices();
	AudioEngine::VoicePool::get().clear(); // Its storage is made with its first voice, and kept
	CHECK(pitch > kMaxSampleValue);
	CHECK(oscillator != 0);
	CHECK_EQUAL(static_cast<uint32_t>((uint64_t{oscillator} * static_cast<uint32_t>(pitch)) >> 24), bends);
}

// A sound switched into the physical mode starts in Pairs, whatever routing it had when it last left it
TEST(PhysicalRoutingTests, SwitchingIntoThePhysicalModeStartsInPairs) {
	Instruments world;
	routedSynth(world, AnalogWarpType::STRING, AnalogWarpType::BAR, PhysicalRouting::CHAIN);
	world.synth->setSynthMode(SynthMode::VIRTUAL_ANALOG, world.song);
	world.synth->setSynthMode(SynthMode::PHYSICAL, world.song);
	CHECK_TRUE(world.synth->physicalRouting == PhysicalRouting::PAIRS);
	// The user's edit, which also adds the mode's cables, the same
	world.synth->physicalRouting = PhysicalRouting::PARALLEL;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	CHECK(world.synth->changeSynthMode(SynthMode::VIRTUAL_ANALOG, world.song, synthStack(world, memory))
	      == Error::NONE);
	CHECK(world.synth->changeSynthMode(SynthMode::PHYSICAL, world.song, synthStack(world, memory)) == Error::NONE);
	CHECK_TRUE(world.synth->physicalRouting == PhysicalRouting::PAIRS);
}

// In Parallel, a resonator whose exciter is silent (its osc's volume at 0) still sounds, fed by the other exciter: its
// source gets the note's pitch, though it stays inactive, its exciter no part of the note
TEST(PhysicalRoutingTests, AResonatorOnlySourceGetsItsPitchAndStaysInactive) {
	Instruments world;
	routedSynth(world, AnalogWarpType::STRING, AnalogWarpType::BAR, PhysicalRouting::PARALLEL);
	world.synth_clip->paramManager.getPatchedParamSet()
	    ->params[params::LOCAL_OSC_B_VOLUME]
	    .setCurrentValueBasicForSetup(std::numeric_limits<int32_t>::min());
	auto* voice = create<Voice>(*world.synth);
	voice->noteCodeAfterArpeggiation = 60;
	for (VoiceUnisonPartSource& source : voice->unisonParts[0].sources) {
		source.active = false;
		source.phaseIncrementStoredValue = 0;
	}
	voice->unisonParts[0].sources[0].active = true;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	voice->calculatePhaseIncrements(synthStack(world, memory)->addSoundFlags());
	const VoiceUnisonPartSource& exciter = voice->unisonParts[0].sources[0];
	const VoiceUnisonPartSource& resonatorOnly = voice->unisonParts[0].sources[1];
	const bool exciterActive = exciter.active;
	const uint32_t exciterIncrement = exciter.phaseIncrementStoredValue;
	const bool resonatorActive = resonatorOnly.active;
	const uint32_t resonatorIncrement = resonatorOnly.phaseIncrementStoredValue;
	voice->~Voice();
	delugeDealloc(voice);
	CHECK_TRUE(exciterActive);
	CHECK(exciterIncrement != 0);
	CHECK_FALSE(resonatorActive);
	CHECK(resonatorIncrement != 0);
	CHECK_EQUAL(exciterIncrement, resonatorIncrement); // neither osc is transposed
}

// A note in Parallel asks for the line of a string only the other exciter feeds, its own osc's volume at 0, as for an
// active source, and takes it, though the source stays inactive
TEST(PhysicalRoutingTests, ANoteTakesTheLineOfAStringOnlyTheRoutingFeeds) {
	Instruments world;
	routedSynth(world, AnalogWarpType::BAR, AnalogWarpType::STRING, PhysicalRouting::PARALLEL);
	world.synth_clip->paramManager.getPatchedParamSet()
	    ->params[params::LOCAL_OSC_B_VOLUME]
	    .setCurrentValueBasicForSetup(std::numeric_limits<int32_t>::min());
	auto* voice = create<Voice>(*world.synth);
	voice->noteCodeAfterArpeggiation = 60;
	for (VoiceUnisonPartSource& source : voice->unisonParts[0].sources) {
		source.active = false;
	}
	voice->unisonParts[0].sources[0].active = true; // as Voice::noteOn() sets them, before the pitches
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	voice->calculatePhaseIncrements(synthStack(world, memory)->addSoundFlags());
	const PhysicalVoiceMemory::SourceRequests requests = physicalSourceRequests(*world.synth, voice->unisonParts[0]);
	const bool prepared = voice->physical_.prepare(requests) == 1;
	const bool stringLine = voice->physical_.line(0, 1) != nullptr;
	const bool barLine = voice->physical_.line(0, 0) != nullptr;
	const bool resonatorOnlyActive = voice->unisonParts[0].sources[1].active;
	voice->~Voice();
	delugeDealloc(voice);
	// The lines and part go back to the pools' spares: free them, as once no physical sound's left
	const uint32_t later = AudioEngine::audioSampleTimer + PhysicalPool::kSpareLingerSamples;
	stringLinePool().maintain(false, later);
	physicalPartPool().maintain(false, later);

	CHECK_TRUE(requests[0].active);
	CHECK_FALSE(requests[0].stringSelected);
	CHECK_TRUE(requests[1].active);
	CHECK_TRUE(requests[1].stringSelected);
	CHECK(requests[1].baseIncrement != 0);
	CHECK_TRUE(prepared);
	CHECK_TRUE(stringLine);
	CHECK_FALSE(barLine);
	CHECK_FALSE(resonatorOnlyActive);
}

// The Destination menu is the routing in the physical mode, with three choices, and the FM mode's with two. No other
// mode has it
TEST(PhysicalRoutingTests, TheDestinationMenuIsTheRoutingInThePhysicalMode) {
	Instruments world;
	auto& menu = deluge::gui::modulatorDestMenu;
	soundEditor.currentSound = world.synth;
	for (const SynthMode mode : {SynthMode::FM, SynthMode::VIRTUAL_ANALOG, SynthMode::PHYSICAL}) {
		world.synth->setSynthMode(mode, world.song);
		const bool offered = mode != SynthMode::VIRTUAL_ANALOG;
		CHECK_EQUAL(offered, menu.isRelevant(world.synth, 0));
		CHECK_EQUAL(mode == SynthMode::PHYSICAL ? 3 : 2,
		            menu.getOptions(deluge::gui::menu_item::Selection::OptType::FULL).size());
	}
	world.synth->physicalRouting = PhysicalRouting::PARALLEL;
	menu.readCurrentValue();
	CHECK_EQUAL(static_cast<int32_t>(PhysicalRouting::PARALLEL), menu.getValue());
	soundEditor.currentSound = nullptr;
}

// A modulator's pulse width menu is its resonator's damping, shown over its whole range as 0 to 50, and the stored
// value is the one the menu has always stored
TEST(PhysicalRoutingTests, AResonatorsPulseWidthMenuIsItsDampingFromZeroToFifty) {
	Instruments world;
	auto& menu = deluge::gui::modulator0PulseWidthMenu;
	soundEditor.currentSound = world.synth;
	soundEditor.currentParamManager = &world.synth_clip->paramManager;
	routedSynth(world, AnalogWarpType::STRING, AnalogWarpType::STRING, PhysicalRouting::PAIRS);
	CHECK_TRUE(menu.isRelevant(world.synth, 0));
	CHECK_EQUAL(0, menu.getMinValue());
	CHECK_EQUAL(kMaxMenuValue, menu.getMaxValue());
	CHECK_TRUE(menu.getRenderingStyle() == deluge::gui::menu_item::BAR);
	CHECK(menu.getName() == deluge::l10n::getView(deluge::l10n::String::STRING_FOR_DAMPING));
	CHECK(menu.getTitle() == "Mod1 damping");
	world.synth_clip->paramManager.getPatchedParamSet()
	    ->params[LOCAL_MODULATOR_0_PHASE_WIDTH]
	    .setCurrentValueBasicForSetup(INT32_MIN);
	menu.readCurrentValue();
	CHECK_EQUAL(0, menu.getValue());
	menu.setValue(50);
	CHECK_EQUAL(computeFinalValueForPan(kMaxMenuRelativeValue), menu.getFinalValue());
	menu.setValue(0);
	CHECK_EQUAL(INT32_MIN, menu.getFinalValue());
	// Another mode keeps the pan-style menu
	world.synth->setSynthMode(SynthMode::VIRTUAL_ANALOG, world.song);
	CHECK_EQUAL(kMinMenuRelativeValue, menu.getMinValue());
	CHECK_TRUE(menu.getRenderingStyle() == deluge::gui::menu_item::PAN);
	soundEditor.currentSound = nullptr;
	soundEditor.currentParamManager = nullptr;
}

// Chain feeds the second resonator from the first, so the second exciter has no say in it: its position isn't shown.
// With resonator 1 OFF, resonator 2 is struck at the second exciter's position, so that one's shown and the first's
// isn't. A virtual analog warp type stands for OFF, as the voice takes it
TEST(PhysicalRoutingTests, TheSecondExcitersPositionIsHiddenInChain) {
	using enum AnalogWarpType;
	Instruments world;
	auto& first = deluge::gui::source0FeedbackMenu;
	auto& second = deluge::gui::source1FeedbackMenu;
	routedSynth(world, STRING, STRING, PhysicalRouting::CHAIN);
	CHECK_TRUE(first.isRelevant(world.synth, 0));
	CHECK_FALSE(second.isRelevant(world.synth, 0));
	world.synth->physicalRouting = PhysicalRouting::PARALLEL;
	CHECK_TRUE(first.isRelevant(world.synth, 0));
	CHECK_TRUE(second.isRelevant(world.synth, 0));
	world.synth->physicalRouting = PhysicalRouting::PAIRS;
	CHECK_TRUE(first.isRelevant(world.synth, 0));
	CHECK_TRUE(second.isRelevant(world.synth, 0));

	for (const AnalogWarpType off : {OFF, FM, SYNC, RING}) {
		routedSynth(world, off, BELL, PhysicalRouting::CHAIN);
		CHECK_FALSE(first.isRelevant(world.synth, 0));
		CHECK_TRUE(second.isRelevant(world.synth, 0));
		for (const PhysicalRouting routing : {PhysicalRouting::PAIRS, PhysicalRouting::PARALLEL}) {
			world.synth->physicalRouting = routing;
			CHECK_TRUE(first.isRelevant(world.synth, 0));
			CHECK_TRUE(second.isRelevant(world.synth, 0));
		}
	}
	// Resonator 2 OFF in Chain leaves resonator 1 heard alone, struck at the first exciter's position
	routedSynth(world, DRUM, OFF, PhysicalRouting::CHAIN);
	CHECK_TRUE(first.isRelevant(world.synth, 0));
	CHECK_FALSE(second.isRelevant(world.synth, 0));
}
