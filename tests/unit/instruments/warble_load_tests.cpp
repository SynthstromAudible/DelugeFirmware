// A warble LFO saves with a version, so a sound knows which of its warbles were saved before versions
// (ModControllableAudio::legacyConversions). The depths of an old warble's cables are scaled down
// (PatchCableSet::scaleWarbleDepths()) once the file is read (Song::convertLegacyParams()).
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "modulation/patch/unipolar_cable.h"
#include "modulation/warble_compat.h"
#include "song_files.h"
#include "util/functions.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace {
// The production JSON writer, keeping what it writes instead of writing a file.
class CapturedJsonSerializer final : public JsonSerializer {
public:
	std::string bytes;
	void write(char const* output) override { bytes += output; }
};

size_t occurrences(std::string const& text, std::string const& part) {
	size_t count = 0;
	for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
		++count;
	}
	return count;
}

// A saved text as it was before warbles saved a version.
std::string withoutWarbleVersions(std::string text) {
	const std::string version = R"(warbleVersion="2")";
	for (size_t at = text.find(version); at != std::string::npos; at = text.find(version, at)) {
		text.erase(at, version.size());
	}
	return text;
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
// An LFO's phase increment with its rate knob at 25, 30, 35 and 40.
constexpr uint32_t kIncrement25 = 121736;
constexpr uint32_t kIncrement30 = 369040;
constexpr uint32_t kIncrement35 = 1118720;
constexpr uint32_t kIncrement40 = 3391296;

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

void turn(ParamManager& manager, int32_t p, int32_t userValue) {
	manager.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(getParamFromUserValue(p, userValue));
}

// Sets a knob in a sound's preset and in one of its ParamManagers, which follows it.
void turnPreset(ModControllableAudio& sound, ParamManager& manager, int32_t p, int32_t userValue) {
	*sound.getPresetValueStorage(params::Kind::PATCHED, p) = getParamFromUserValue(p, userValue);
	parameterBaselinesChanged();
	turn(manager, p, userValue);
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

// A song loaded from a file's text, and destroyed with this.
class Loaded {
public:
	explicit Loaded(std::string text) : song(load(text)) {}
	~Loaded() {
		song->~Song();
		delugeDealloc(song);
	}
	Loaded(const Loaded&) = delete;
	Loaded& operator=(const Loaded&) = delete;
	Loaded(Loaded&&) = delete;
	Loaded& operator=(Loaded&&) = delete;

	Song* song;

	// The song's clips of one type of output, in order.
	[[nodiscard]] InstrumentClip* clip(OutputType type, int32_t index = 0) const {
		for (int32_t c = 0; c < song->sessionClips.getNumElements(); ++c) {
			Clip* clip = song->sessionClips.getClipAtIndex(c);
			if (clip->output->type == type && index-- == 0) {
				return static_cast<InstrumentClip*>(clip);
			}
		}
		FAIL("no such clip");
		return nullptr;
	}
	[[nodiscard]] SoundInstrument* synth() const {
		return static_cast<SoundInstrument*>(clip(OutputType::SYNTH)->output);
	}
	[[nodiscard]] ParamManager& synthParams(int32_t index = 0) const {
		return clip(OutputType::SYNTH, index)->paramManager;
	}
	[[nodiscard]] NoteRow* row() const { return clip(OutputType::KIT)->noteRows.getElement(0); }
	// Saves the song again, as the current one, as saving one always is.
	[[nodiscard]] std::string saveAgain() const {
		Song* const current = currentSong;
		currentSong = song;
		std::string text = save(*song);
		currentSong = current;
		return text;
	}
};

constexpr std::array<PatchSource, LFO_COUNT> kLfos{PatchSource::LFO_GLOBAL_1, PatchSource::LFO_LOCAL_1,
                                                   PatchSource::LFO_GLOBAL_2, PatchSource::LFO_LOCAL_2};
constexpr std::array<int32_t, LFO_COUNT> kRates{params::GLOBAL_LFO_FREQ_1, params::LOCAL_LFO_LOCAL_FREQ_1,
                                                params::GLOBAL_LFO_FREQ_2, params::LOCAL_LFO_LOCAL_FREQ_2};

// Which LFOs of the synth in a saved song load as old warbles: those whose cables are scaled. Each has one to the LPF's
// frequency.
uint8_t oldWarblesLoadedFrom(std::string const& text) {
	const Loaded loaded(text);
	uint8_t old = 0;
	for (int32_t lfo = 0; lfo < LFO_COUNT; ++lfo) {
		if (depth(loaded.synthParams(), kLfos[lfo]) != kDepth) {
			old |= 1 << lfo;
		}
	}
	return old;
}

// Reads a sound's tags into the world's synth, as loading it does (Sound::readTagFromFileOrError()).
void readSound(Instruments& world, Deserializer& reader) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithModControllable* stack =
	    world.stack(memory)
	        ->addTimelineCounter(world.synth_clip)
	        ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager);
	CHECK(world.synth->Sound::readFromFile(reader, stack, 0, &world.synth_clip->arpSettings) == Error::NONE);
}

using deluge::modulation::unipolar::Node;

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

void addNodes(AutoParam& param, std::vector<Node> const& nodes) {
	for (Node const& node : nodes) {
		CHECK(param.setNodeAtPos(node.pos, node.value, node.interpolated) >= 0);
	}
}

void checkNodes(std::vector<Node> const& expected, AutoParam const& param) {
	CHECK_EQUAL(expected.size(), static_cast<size_t>(param.nodeCount()));
	for (size_t i = 0; i < expected.size(); ++i) {
		const ParamNode* node = param.nodeAt(static_cast<int32_t>(i));
		CHECK_EQUAL(expected[i].pos, node->pos);
		CHECK_EQUAL(expected[i].value, param.getNodeValue(node));
		CHECK_EQUAL(expected[i].interpolated, node->interpolated);
	}
}
} // namespace

TEST_GROUP(WarbleLoadTests){};

TEST(WarbleLoadTests, AWarbleSavesItsVersion) {
	Instruments world;
	for (int32_t lfo = 0; lfo < LFO_COUNT; ++lfo) {
		turnPreset(*world.synth, world.synth_clip->paramManager, kRates[lfo], 30);
		patchPreset(*world.synth, world.synth_clip->paramManager, kLfos[lfo], toParam(kLpf));
	}
	setLfoTypes(*world.synth, LFOType::SINE);
	CHECK_EQUAL(0, occurrences(save(*world.song), "warbleVersion"));

	setLfoTypes(*world.synth, LFOType::WARBLER);
	const std::string text = save(*world.song);
	CHECK_EQUAL(4, occurrences(text, R"(warbleVersion="2")"));
	CHECK_EQUAL(0, oldWarblesLoadedFrom(text));
	CHECK_EQUAL(0b1111, oldWarblesLoadedFrom(withoutWarbleVersions(text)));

	world.synth->lfoConfig[LFO2_ID].waveType = LFOType::SINE;
	CHECK_EQUAL(0b1101, oldWarblesLoadedFrom(saveOld(*world.song)));
}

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

// Each LFO is marked, or unmarked, by its own tag, whatever order its attributes are in.
TEST(WarbleLoadTests, OnlyAWarbleWithoutAVersionIsOld) {
	Instruments world;
	{
		std::string xml = R"(<sound><lfo1 type="warbler" /><lfo2 warbleVersion="2" type="warbler" />)"
		                  R"(<lfo3 type="sine" /><lfo4 type="warbler" /></sound>)";
		XmlInMemory reader(xml);
		CHECK(reader.openXMLFile(nullptr, "sound") == Error::NONE);
		world.synth->legacyConversions = 0b0110;
		readSound(world, reader);
		CHECK_EQUAL(0b1001, world.synth->legacyConversions);
	}
	{
		std::string json = R"({"lfo1":{"type":"warbler"},"lfo2":{"warbleVersion":2,"type":"warbler"},)"
		                   R"("lfo3":{"type":"sine"},"lfo4":{"type":"warbler"}})";
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
		CHECK(reader.match('{'));
		world.synth->legacyConversions = 0b0110;
		readSound(world, reader);
		CHECK_EQUAL(0b1001, world.synth->legacyConversions);
	}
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

TEST(WarbleLoadTests, AnOldWarbleIsScaledOnce) {
	Instruments world;
	addWarble(*world.synth, world.synth_clip->paramManager);
	const Loaded loaded(saveOld(*world.song));
	LONGS_EQUAL(scaledDepth(kIncrement30), depth(loaded.synthParams()));
	CHECK_EQUAL(0, loaded.synth()->legacyConversions);

	const std::string text = loaded.saveAgain();
	CHECK_EQUAL(1, occurrences(text, R"(warbleVersion="2")"));
	const Loaded again(text);
	CHECK_EQUAL(depth(loaded.synthParams()), depth(again.synthParams()));
	CHECK_EQUAL(presetDepth(*loaded.synth()), presetDepth(*again.synth()));
}

TEST(WarbleLoadTests, EachClipScalesByItsOwnRate) {
	Instruments world;
	addWarble(*world.synth, world.synth_clip->paramManager);
	turn(world.addSynthClip()->paramManager, params::GLOBAL_LFO_FREQ_1, 25);

	const Loaded loaded(saveOld(*world.song));
	LONGS_EQUAL(scaledDepth(kIncrement30), depth(loaded.synthParams(0)));
	LONGS_EQUAL(scaledDepth(kIncrement25), depth(loaded.synthParams(1)));
	// The first clip still follows the preset
	CHECK_EQUAL(depth(loaded.synthParams(0)), presetDepth(*loaded.synth()));
	PatchCable& first = cable(loaded.synthParams(0), kLfo1, kLpf);
	CHECK_EQUAL(0, first.clipValue.getOffset());
	CHECK(first.clipValue.isBoundTo(loaded.synth()->getPresetPatchCableValues().find(routeId(kLfo1, kLpf))));
	CHECK(loaded.synth()->isBoundToPresetValues(&loaded.synthParams(1)));
}

TEST(WarbleLoadTests, EachLfoScalesByItsOwnRate) {
	Instruments world;
	Sound& sound = *world.synth;
	ParamManager& manager = world.synth_clip->paramManager;
	constexpr std::array<int32_t, LFO_COUNT> kKnobs{25, 30, 35, 40};
	constexpr std::array<uint32_t, LFO_COUNT> kIncrements{kIncrement25, kIncrement30, kIncrement35, kIncrement40};
	setLfoTypes(sound, LFOType::WARBLER);
	for (int32_t lfo = 0; lfo < LFO_COUNT; ++lfo) {
		turnPreset(sound, manager, kRates[lfo], kKnobs[lfo]);
		patchPreset(sound, manager, kLfos[lfo], toParam(kLpf));
	}
	const Loaded loaded(saveOld(*world.song));
	for (int32_t lfo = 0; lfo < LFO_COUNT; ++lfo) {
		LONGS_EQUAL(scaledDepth(kIncrements[lfo]), depth(loaded.synthParams(), kLfos[lfo]));
		LONGS_EQUAL(scaledDepth(kIncrements[lfo]), presetDepth(*loaded.synth(), kLfos[lfo]));
	}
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

TEST(WarbleLoadTests, AKitRowIsScaled) {
	Instruments world;
	addWarble(*world.drum, world.row->paramManager);
	const Loaded loaded(saveOld(*world.song));
	auto* drum = static_cast<SoundDrum*>(loaded.row()->drum);
	LONGS_EQUAL(scaledDepth(kIncrement30), depth(loaded.row()->paramManager));
	CHECK_EQUAL(depth(loaded.row()->paramManager), presetDepth(*drum));
	CHECK_EQUAL(0, drum->legacyConversions);
}

// The knob takes the depth's curve, which ramps from its last node back to its first at the end of the row, not of the
// clip.
TEST(WarbleLoadTests, AKitRowsAutomationWrapsAtItsOwnLength) {
	Instruments world;
	ParamManager& manager = world.row->paramManager;
	addWarble(*world.drum, manager, Polarity::UNIPOLAR);
	world.row->loopLengthIfIndependent = 48;
	addNodes(cable(manager, kLfo1, kLpf).param, {{0, 0, true}, {24, 1 << 28, true}});
	manager.getPatchedParamSet()->params[kLpf].setNodeAtPos(36, 0, false);
	manager.getPatchedParamSet()->params[kLpf].setNodeAtPos(47, 0, false);

	const Loaded loaded(saveOld(*world.song));
	CHECK_EQUAL(48, loaded.row()->loopLengthIfIndependent);
	AutoParam& lpf = loaded.row()->paramManager.getPatchedParamSet()->params[kLpf];
	const double scale = deluge::modulation::warble::depthScale(kIncrement30);
	// Half way from 24 to 48, the depth is half way from 1 << 28 to 0
	const int32_t shift = deluge::modulation::warble::rescale(1 << 27, scale, false, true).knobShift;
	const ParamNode* half_way = nullptr;
	for (int32_t i = 0; i < lpf.nodeCount(); ++i) {
		if (lpf.nodeAt(i)->pos == 36) {
			half_way = lpf.nodeAt(i);
		}
	}
	CHECK(half_way != nullptr);
	DOUBLES_EQUAL(shift, lpf.getNodeValue(half_way), 256);
}

TEST(WarbleLoadTests, ASoundWithoutAClipIsScaled) {
	Instruments world;
	addSynthWithoutAClip(world);
	const Loaded loaded(saveOld(*world.song));
	int32_t found = 0;
	for (int32_t i = 0; i < loaded.song->backedUpParamManagers.getNumElements(); ++i) {
		auto* backup = static_cast<BackedUpParamManager*>(loaded.song->backedUpParamManagers.getElementAddress(i));
		Sound* sound = backup->modControllable->asSound();
		if (sound != nullptr && sound->lfoConfig[LFO1_ID].waveType == LFOType::WARBLER) {
			++found;
			LONGS_EQUAL(scaledDepth(kIncrement30), depth(backup->paramManager));
			CHECK_EQUAL(depth(backup->paramManager), presetDepth(*sound));
			CHECK_EQUAL(0, sound->legacyConversions);
		}
	}
	CHECK_EQUAL(1, found);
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

// LFO1's cable moves LFO3's rate knob.
TEST(WarbleLoadTests, ScalesAreWorkedOutBeforeAnyKnobMoves) {
	Instruments world;
	Sound& sound = *world.synth;
	ParamManager& manager = world.synth_clip->paramManager;
	for (LFO_ID lfo : {LFO1_ID, LFO3_ID}) {
		sound.lfoConfig[lfo].waveType = LFOType::WARBLER;
		turnPreset(sound, manager, kRates[lfo], 30);
	}
	patchPreset(sound, manager, kLfo1, toParam(params::GLOBAL_LFO_FREQ_2), Polarity::UNIPOLAR);
	patchPreset(sound, manager, kLfo3, toParam(kLpf));

	const Loaded loaded(saveOld(*world.song));
	CHECK(knob(loaded.synthParams(), params::GLOBAL_LFO_FREQ_2) > getParamFromUserValue(params::GLOBAL_LFO_FREQ_2, 30));
	LONGS_EQUAL(scaledDepth(kIncrement30), depth(loaded.synthParams(), kLfo3));
	LONGS_EQUAL(scaledDepth(kIncrement30), presetDepth(*loaded.synth(), kLfo3));
}

TEST(WarbleLoadTests, AMovedKnobSurvivesSaveAndReload) {
	Instruments world;
	addWarble(*world.synth, world.synth_clip->paramManager, Polarity::UNIPOLAR);
	turnPreset(*world.synth, world.synth_clip->paramManager, kLpf, 20);

	const Loaded loaded(saveOld(*world.song));
	const auto expected =
	    deluge::modulation::warble::rescale(kDepth, deluge::modulation::warble::depthScale(kIncrement30), false, true);
	const int32_t moved = getParamFromUserValue(kLpf, 20) + expected.knobShift;
	LONGS_EQUAL(expected.amount, depth(loaded.synthParams()));
	LONGS_EQUAL(moved, knob(loaded.synthParams(), kLpf));
	LONGS_EQUAL(moved, loaded.synth()->getPresetValue(params::Kind::PATCHED, kLpf));

	const Loaded again(loaded.saveAgain());
	LONGS_EQUAL(expected.amount, depth(again.synthParams()));
	LONGS_EQUAL(moved, knob(again.synthParams(), kLpf));
	LONGS_EQUAL(moved, again.synth()->getPresetValue(params::Kind::PATCHED, kLpf));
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
