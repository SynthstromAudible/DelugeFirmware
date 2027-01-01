// A warble LFO saves with a version, so a sound knows which of its warbles were saved before versions
// (ModControllableAudio::legacyConversions). The depths of an old warble's cables are scaled down
// (PatchCableSet::scaleWarbleDepths()) once the file is read (Song::convertLegacyParams()).
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "loaded_song.h"
#include "modulation/patch/unipolar_cable.h"
#include "modulation/warble_compat.h"
#include "song_files.h"
#include "util/db_shift.h"
#include "util/functions.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace {
// A saved text as it was before warbles saved a version.
std::string withoutWarbleVersions(std::string const& text) {
	return without(text, R"(warbleVersion="2")");
}

void setLfoTypes(Sound& sound, LFOType type) {
	for (LFOConfig& config : sound.lfoConfig) {
		config.waveType = type;
	}
}

constexpr PatchSource kLfo1 = PatchSource::LFO_GLOBAL_1;
constexpr PatchSource kLfo3 = PatchSource::LFO_GLOBAL_2;
constexpr int32_t kLpf = params::LOCAL_LPF_FREQ;
constexpr int32_t kDepth = 1 << 29;
// An LFO's phase increment with its rate knob at 25 and 30.
constexpr uint32_t kIncrement25 = 121736;
constexpr uint32_t kIncrement30 = 369040;

int32_t scaledDepth(uint32_t phaseIncrement) {
	return static_cast<int32_t>(std::lround(kDepth * deluge::modulation::warble::depthScale(phaseIncrement)));
}

ParamDescriptor toParam(int32_t p) {
	ParamDescriptor destination{};
	destination.setToHaveParamOnly(p);
	return destination;
}
// Where a cable controlling another's depth goes.
ParamDescriptor toDepthOf(PatchSource from, int32_t to) {
	ParamDescriptor destination{};
	destination.setToHaveParamAndSource(to, from);
	return destination;
}

int32_t routeId(PatchSource from, int32_t to) {
	return PatchCableSet::getParamId(toParam(to), from);
}

PatchCable& cable(ParamManager& manager, PatchSource from, int32_t to) {
	PatchCableSet& set = *manager.getPatchCableSet();
	const uint8_t c = set.getPatchCableIndex(from, toParam(to));
	CHECK(c != 255);
	return set.patchCables[c];
}

int32_t depth(ParamManager& manager, PatchSource from = kLfo1) {
	return cable(manager, from, kLpf).param.getCurrentValue();
}
int32_t presetDepth(ModControllableAudio const& sound, PatchSource from = kLfo1) {
	return *sound.getPresetPatchCableValues().find(routeId(from, kLpf));
}
int32_t knob(ParamManager& manager, int32_t p) {
	return manager.getPatchedParamSet()->params[p].getCurrentValue();
}

// Adds a cable of kDepth to a sound's preset and to one of its ParamManagers, which follows it.
void patchPreset(ModControllableAudio& sound, ParamManager& manager, PatchSource from, ParamDescriptor to,
                 Polarity polarity = Polarity::BIPOLAR) {
	const int32_t id = PatchCableSet::getParamId(to, from);
	*sound.getPresetValueStorage(params::Kind::PATCH_CABLE, id) = kDepth;
	sound.notePresetPatchCablePolarity(id, polarity);
	parameterBaselinesChanged();
	PatchCableSet& set = *manager.getPatchCableSet();
	PatchCable& added = set.patchCables[set.numPatchCables++];
	added.setup(from, to.getJustTheParam(), kDepth);
	added.destinationParamDescriptor = to;
	added.polarity = polarity;
	CHECK(sound.bindPresetValues(&manager));
}

// LFO1 as a warble at rate knob 30, with a cable to the LPF's frequency.
void addWarble(Sound& sound, ParamManager& manager, Polarity polarity = Polarity::BIPOLAR) {
	sound.lfoConfig[LFO1_ID].waveType = LFOType::WARBLER;
	turnPreset(sound, manager, params::GLOBAL_LFO_FREQ_1, 30);
	patchPreset(sound, manager, kLfo1, toParam(kLpf), polarity);
}

// A synth in the song with no clip, so its only ParamManager is a backed up one.
SoundInstrument* addSynthWithoutAClip(Instruments& world) {
	ParamManagerForTimeline manager;
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &manager));
	CHECK(synth != nullptr);
	synth->setupAsBlankSynth(&manager);
	CHECK(synth->name.set("NO CLIP") == Error::NONE);
	addWarble(*synth, manager);
	world.song->addOutput(synth);
	world.song->backUpParamManager(synth, nullptr, &manager, true);
	return synth;
}

std::string saveOld(Song& song) {
	return withoutWarbleVersions(save(song));
}

// A sound's parameters, with every knob at 0 and only the cables a test adds.
class Cables {
public:
	ParamManager manager;

	Cables() { CHECK(manager.setupWithPatching() == Error::NONE); }
	PatchCable& add(PatchSource from, int32_t to, int32_t amount, Polarity polarity = Polarity::BIPOLAR) {
		PatchCableSet& set = *manager.getPatchCableSet();
		PatchCable& cable = set.patchCables[set.numPatchCables++];
		cable.setup(from, to, amount);
		cable.polarity = polarity;
		return cable;
	}
	// A cable controlling another's depth.
	PatchCable& addToDepth(PatchSource from, PatchCable const& of, int32_t amount,
	                       Polarity polarity = Polarity::BIPOLAR) {
		PatchCable& cable = add(from, of.destinationParamDescriptor.getJustTheParam(), amount, polarity);
		cable.destinationParamDescriptor.addSource(of.from);
		return cable;
	}
	AutoParam& knob(int32_t p) { return manager.getPatchedParamSet()->params[p]; }
	void quarterLfo1() { manager.getPatchCableSet()->scaleWarbleDepths(PatchSource::LFO_GLOBAL_1, 0.25, manager, 96); }
};

} // namespace

TEST_GROUP(WarbleLoadTests){};

TEST(WarbleLoadTests, AWarbleSavesItsVersionInJson) {
	Instruments world;
	auto written = [&] {
		CapturedJsonSerializer writer;
		world.synth->Sound::writeToFile(writer, false, &world.synth_clip->paramManager, &world.synth_clip->arpSettings);
		return writer.bytes;
	};
	setLfoTypes(*world.synth, LFOType::SINE);
	CHECK_EQUAL(0, occurrences(written(), R"("warbleVersion")"));

	setLfoTypes(*world.synth, LFOType::WARBLER);
	CHECK_EQUAL(4, occurrences(written(), R"("warbleVersion")"));
}

TEST(WarbleLoadTests, ScalesOnlyCablesFromThatSource) {
	Cables cables;
	PatchCable& warble = cables.add(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_FREQ, 1 << 29);
	PatchCable& velocity = cables.add(PatchSource::VELOCITY, params::LOCAL_VOLUME, 1 << 29);
	PatchCable& lfo3 = cables.add(PatchSource::LFO_GLOBAL_2, params::LOCAL_LPF_FREQ, 1 << 29);
	cables.quarterLfo1();
	CHECK_EQUAL(1 << 27, warble.param.getCurrentValue());
	CHECK_EQUAL(1 << 29, velocity.param.getCurrentValue());
	CHECK_EQUAL(1 << 29, lfo3.param.getCurrentValue());
	CHECK_EQUAL(0, cables.knob(params::LOCAL_LPF_FREQ).getCurrentValue());
}

TEST(WarbleLoadTests, ScalesACableControllingAnotherCablesDepth) {
	Cables cables;
	PatchCable& velocity = cables.add(PatchSource::VELOCITY, params::LOCAL_VOLUME, 1 << 29);
	PatchCable& warble = cables.addToDepth(PatchSource::LFO_GLOBAL_1, velocity, 1 << 29);
	cables.quarterLfo1();
	CHECK_EQUAL(1 << 27, warble.param.getCurrentValue());
	CHECK_EQUAL(1 << 29, velocity.param.getCurrentValue());
}

// Its amount is squared as it's used, but not the amount of a cable controlling its depth.
TEST(WarbleLoadTests, PitchDepthTakesTheRoot) {
	Cables cables;
	PatchCable& pitch = cables.add(PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST, 1 << 29);
	PatchCable& velocity = cables.add(PatchSource::VELOCITY, params::LOCAL_PITCH_ADJUST, 1 << 29);
	PatchCable& depth = cables.addToDepth(PatchSource::LFO_GLOBAL_1, velocity, 1 << 29);
	cables.quarterLfo1();
	CHECK_EQUAL(1 << 28, pitch.param.getCurrentValue());
	CHECK_EQUAL(1 << 27, depth.param.getCurrentValue());
}

TEST(WarbleLoadTests, DepthAutomationIsScaledPointByPoint) {
	Cables cables;
	AutoParam& depth = cables.add(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_FREQ, 1 << 26).param;
	addNodes(depth, {{0, 1 << 28, false}, {24, -(1 << 29), true}, {48, 1 << 30, false}});
	depth.setCurrentValueBasicForSetup(1 << 28);
	cables.quarterLfo1();
	checkNodes({{0, 1 << 26, false}, {24, -(1 << 27), true}, {48, 1 << 28, false}}, depth);
	CHECK_EQUAL(1 << 26, depth.getCurrentValue());
	CHECK_EQUAL(1 << 24, depth.getClipValue());
	CHECK_FALSE(cables.knob(params::LOCAL_LPF_FREQ).isAutomated());
}

TEST(WarbleLoadTests, AUnipolarCableMovesItsKnob) {
	Cables cables;
	PatchCable& warble = cables.add(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_FREQ, 1 << 28, Polarity::UNIPOLAR);
	cables.quarterLfo1();
	CHECK_EQUAL(1 << 26, warble.param.getCurrentValue());
	CHECK_EQUAL(3 << 27, cables.knob(params::LOCAL_LPF_FREQ).getCurrentValue());
}

// Delay rate squares the amount, so a quarter of the effect takes half the amount, and the knob moves by the difference
// between the squares.
TEST(WarbleLoadTests, AUnipolarDelayRateCableTakesTheRootAndMovesItsKnob) {
	Cables cables;
	PatchCable& warble = cables.add(PatchSource::LFO_GLOBAL_1, params::GLOBAL_DELAY_RATE, 1 << 30, Polarity::UNIPOLAR);
	cables.quarterLfo1();
	CHECK_EQUAL(1 << 29, warble.param.getCurrentValue());
	CHECK_EQUAL(3 << 28, cables.knob(params::GLOBAL_DELAY_RATE).getCurrentValue());
}

// The knob is marked as automated, or its new nodes wouldn't play.
TEST(WarbleLoadTests, AKnobFollowsUnipolarDepthAutomation) {
	Cables cables;
	AutoParam& depth = cables.add(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_FREQ, 1 << 26, Polarity::UNIPOLAR).param;
	addNodes(depth, {{0, 1 << 28, false}, {48, -(1 << 27), true}});
	depth.setCurrentValueBasicForSetup(1 << 28);
	cables.quarterLfo1();
	checkNodes({{0, 1 << 26, false}, {48, -(1 << 25), true}}, depth);
	AutoParam& knob = cables.knob(params::LOCAL_LPF_FREQ);
	checkNodes({{0, 3 << 27, false}, {48, -(3 << 26), true}}, knob);
	CHECK_EQUAL(3 << 27, knob.getCurrentValue());
	CHECK_EQUAL(3 << 25, knob.getClipValue());
	uint32_t const* automated = cables.manager.getPatchedParamSetSummary()->whichParamsAreAutomated;
	CHECK((automated[params::LOCAL_LPF_FREQ >> 5] >> (params::LOCAL_LPF_FREQ & 31) & 1) != 0);
}

// The knob gets a node wherever either has one, stepping where either steps, and stops at the end of its range.
TEST(WarbleLoadTests, AnAutomatedKnobFollowsUnipolarDepthAutomation) {
	Cables cables;
	AutoParam& depth = cables.add(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_FREQ, 1 << 26, Polarity::UNIPOLAR).param;
	addNodes(depth, {{0, 1 << 28, false}, {48, 1 << 27, false}});
	AutoParam& knob = cables.knob(params::LOCAL_LPF_FREQ);
	knob.setCurrentValueBasicForSetup(-(1 << 30));
	addNodes(knob, {{24, 7 << 28, true}, {72, 0, true}});
	cables.quarterLfo1();
	// Before the shift the knob is at 7 << 27 at 0 and 48, half way along each ramp
	checkNodes({{0, (7 << 27) + (3 << 27), false},
	            {24, std::numeric_limits<int32_t>::max(), true},
	            {48, (7 << 27) + (3 << 26), false},
	            {72, 3 << 26, true}},
	           knob);
	CHECK_EQUAL(-(1 << 30) + (3 << 25), knob.getClipValue());
}

TEST(WarbleLoadTests, UnipolarCablesWithoutAKnobAreLeftAlone) {
	Cables cables;
	PatchCable& volume = cables.add(PatchSource::LFO_GLOBAL_1, params::LOCAL_VOLUME, 1 << 28, Polarity::UNIPOLAR);
	PatchCable& pitch = cables.add(PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST, 1 << 28, Polarity::UNIPOLAR);
	PatchCable& velocity = cables.add(PatchSource::VELOCITY, params::LOCAL_LPF_FREQ, 1 << 28);
	PatchCable& depth = cables.addToDepth(PatchSource::LFO_GLOBAL_1, velocity, 1 << 28, Polarity::UNIPOLAR);
	cables.quarterLfo1();
	for (PatchCable const* cable : {&volume, &pitch, &velocity, &depth}) {
		CHECK_EQUAL(1 << 28, cable->param.getCurrentValue());
	}
	for (int32_t p : {params::LOCAL_VOLUME, params::LOCAL_PITCH_ADJUST, params::LOCAL_LPF_FREQ}) {
		CHECK_EQUAL(0, cables.knob(p).getCurrentValue());
	}
}

// It adds nothing while its control is at rest, so its knob can't make up for a smaller one.
TEST(WarbleLoadTests, AUnipolarCableWithAControlledDepthIsLeftAlone) {
	Cables cables;
	PatchCable& unipolar = cables.add(kLfo1, kLpf, 1 << 28, Polarity::UNIPOLAR);
	PatchCable& bipolar = cables.add(kLfo1, params::LOCAL_HPF_FREQ, 1 << 28);
	PatchCable& pressure = cables.addToDepth(PatchSource::AFTERTOUCH, unipolar, 1 << 28);
	PatchCable& warble = cables.addToDepth(kLfo1, unipolar, 1 << 28);
	cables.addToDepth(PatchSource::AFTERTOUCH, bipolar, 1 << 28);
	cables.quarterLfo1();
	CHECK_EQUAL(1 << 28, unipolar.param.getCurrentValue());
	CHECK_EQUAL(0, cables.knob(kLpf).getCurrentValue());
	CHECK_EQUAL(1 << 26, bipolar.param.getCurrentValue());
	CHECK_EQUAL(1 << 28, pressure.param.getCurrentValue());
	CHECK_EQUAL(1 << 26, warble.param.getCurrentValue());
}

// Cables which don't go to its depth: one from the same source to another param, one to another cable's depth, and one
// at 0.
TEST(WarbleLoadTests, OtherCablesDontControlAUnipolarCablesDepth) {
	Cables cables;
	PatchCable& warble = cables.add(kLfo1, kLpf, 1 << 28, Polarity::UNIPOLAR);
	PatchCable& lfo3 = cables.add(kLfo3, kLpf, 1 << 28);
	PatchCable& hpf = cables.add(kLfo1, params::LOCAL_HPF_FREQ, 1 << 28);
	cables.addToDepth(PatchSource::AFTERTOUCH, lfo3, 1 << 28);
	cables.addToDepth(PatchSource::AFTERTOUCH, hpf, 1 << 28);
	cables.addToDepth(PatchSource::VELOCITY, warble, 0);
	cables.quarterLfo1();
	CHECK_EQUAL(1 << 26, warble.param.getCurrentValue());
	CHECK_EQUAL(3 << 27, cables.knob(kLpf).getCurrentValue());
}

TEST(WarbleLoadTests, ANewWarbleLoadsUnchanged) {
	Instruments world;
	addWarble(*world.synth, world.synth_clip->paramManager);
	const Loaded loaded(save(*world.song));
	CHECK_EQUAL(kDepth, depth(loaded.synthParams()));
	CHECK_EQUAL(kDepth, presetDepth(*loaded.synth()));
}

// The clip still follows the preset, with the cable and its knob as they were in both.
TEST(WarbleLoadTests, AControlledDepthIsLeftAloneInThePresetToo) {
	Instruments world;
	Sound& sound = *world.synth;
	ParamManager& manager = world.synth_clip->paramManager;
	addWarble(sound, manager, Polarity::UNIPOLAR);
	turnPreset(sound, manager, kLpf, 20);
	patchPreset(sound, manager, PatchSource::AFTERTOUCH, toDepthOf(kLfo1, kLpf));
	sound.legacyConversions = 1 << LFO1_ID;

	world.song->convertLegacyParams();
	CHECK_EQUAL(kDepth, presetDepth(sound));
	CHECK_EQUAL(kDepth, depth(manager));
	CHECK_EQUAL(0, cable(manager, kLfo1, kLpf).clipValue.getOffset());
	const int32_t lpf = getParamFromUserValue(kLpf, 20);
	CHECK_EQUAL(lpf, sound.getPresetValue(params::Kind::PATCHED, kLpf));
	CHECK_EQUAL(lpf, knob(manager, kLpf));
	CHECK_EQUAL(0, manager.getPatchedParamSet()->getClipValueStorage(kLpf)->getOffset());
}

// The baseline of a cable which was deleted stays, at 0. The clip has no such cable, so its warble is scaled, and the
// preset's has to be too.
TEST(WarbleLoadTests, ADeletedCablesBaselineDoesntControlADepth) {
	Instruments world;
	Sound& sound = *world.synth;
	ParamManager& manager = world.synth_clip->paramManager;
	addWarble(sound, manager, Polarity::UNIPOLAR);
	turnPreset(sound, manager, kLpf, 20);
	const int32_t deleted = PatchCableSet::getParamId(toDepthOf(kLfo1, kLpf), PatchSource::AFTERTOUCH);
	CHECK_EQUAL(0, *sound.getPresetValueStorage(params::Kind::PATCH_CABLE, deleted));
	sound.legacyConversions = 1 << LFO1_ID;

	world.song->convertLegacyParams();
	CHECK(depth(manager) < kDepth);
	CHECK_EQUAL(depth(manager), presetDepth(sound));
	CHECK_EQUAL(0, cable(manager, kLfo1, kLpf).clipValue.getOffset());
	CHECK_EQUAL(0, manager.getPatchedParamSet()->getClipValueStorage(kLpf)->getOffset());
}

TEST(WarbleLoadTests, ASyncedWarbleUsesTheLoadingSongsTempo) {
	Instruments world;
	addWarble(*world.synth, world.synth_clip->paramManager);
	world.synth->lfoConfig[LFO1_ID].syncLevel = SYNC_LEVEL_16TH;
	const std::string text = saveOld(*world.song);
	// The song playing as it loads is faster
	world.song->setTempoFromNumSamples(500, false);

	const Loaded loaded(text);
	LFOConfig const& config = loaded.synth()->lfoConfig[LFO1_ID];
	const int32_t expected = scaledDepth(Sound::syncedLFOPhaseIncrement(config, loaded.song->divideByTimePerTimerTick));
	CHECK(expected != scaledDepth(Sound::syncedLFOPhaseIncrement(config, currentSong->divideByTimePerTimerTick)));
	CHECK(expected != scaledDepth(kIncrement30));
	LONGS_EQUAL(expected, depth(loaded.synthParams()));
	LONGS_EQUAL(expected, presetDepth(*loaded.synth()));
}

TEST(WarbleLoadTests, APresetIsScaled) {
	Instruments world;
	addWarble(*world.synth, world.synth_clip->paramManager);
	world.synth->legacyConversions = 1 << LFO1_ID;
	SoundInstrument* preset = addSynthWithoutAClip(world);
	preset->legacyConversions = 1 << LFO1_ID;
	// Its own rate, so it can't get its depth from the baseline
	ParamManager* backup = world.song->getBackedUpParamManagerPreferablyWithClip(preset, nullptr);
	CHECK(backup != nullptr);
	turn(*backup, params::GLOBAL_LFO_FREQ_1, 25);

	world.song->convertLegacyParams(preset);
	LONGS_EQUAL(scaledDepth(kIncrement25), depth(*backup));
	LONGS_EQUAL(scaledDepth(kIncrement30), presetDepth(*preset));
	CHECK(preset->isBoundToPresetValues(backup));
	CHECK_EQUAL(0, preset->legacyConversions);

	CHECK_EQUAL(kDepth, depth(world.synth_clip->paramManager));
	CHECK_EQUAL(kDepth, presetDepth(*world.synth));
	CHECK_EQUAL(1 << LFO1_ID, world.synth->legacyConversions);
}

// A new song's first clip is in the song, without an output yet, as its preset loads
// (Song::ensureAtLeastOneSessionClip()).
TEST(WarbleLoadTests, APresetIsScaledWhileAClipHasNoOutput) {
	Instruments world;
	SoundInstrument* preset = addSynthWithoutAClip(world);
	preset->legacyConversions = 1 << LFO1_ID;
	auto* clip = create<InstrumentClip>(world.song);
	const int32_t index = world.song->sessionClips.getNumElements();
	CHECK(world.song->sessionClips.insertClipAtIndex(clip, index) == Error::NONE);
	POINTERS_EQUAL(nullptr, clip->output);

	world.song->convertLegacyParams(preset);
	ParamManager* backup = world.song->getBackedUpParamManagerPreferablyWithClip(preset, nullptr);
	CHECK(backup != nullptr);
	LONGS_EQUAL(scaledDepth(kIncrement30), depth(*backup));
	CHECK_EQUAL(0, preset->legacyConversions);

	world.song->sessionClips.deleteAtIndex(index);
	clip->~InstrumentClip();
	delugeDealloc(clip);
}
