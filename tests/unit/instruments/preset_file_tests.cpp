#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "model/instrument/midi_instrument.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_descriptor.h"
#include "param_contents.h"
#include "processing/sound/sound_drum.h"
#include "song_files.h"
#include "storage/preset_save_values.h"
#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <vector>

// Presets saved and loaded back as the save and load screens save and load them, through the firmware's own writer and
// reader, to and from memory (song_files.h).

namespace {
constexpr int32_t routeId(PatchSource source, int32_t param) {
	ParamDescriptor route;
	route.setToHaveParamAndSource(param, source);
	return static_cast<int32_t>(route.data);
}
constexpr int32_t kRoute = routeId(PatchSource::LFO_GLOBAL_2, params::LOCAL_LPF_FREQ);

// A value of each of a synth's collections a preset keeps: an unpatched parameter, a patched one and a route's
// strength.
struct Values {
	int32_t unpatched;
	int32_t patched;
	int32_t route;
	bool operator==(Values const&) const = default;
};
Values valuesOf(ParamManager& manager) {
	ClipParamValue* route = manager.getPatchCableSet()->getClipValueStorage(kRoute);
	return {.unpatched = manager.getUnpatchedParamSet()->params[params::UNPATCHED_PORTAMENTO].getCurrentValue(),
	        .patched = manager.getPatchedParamSet()->params[params::LOCAL_LPF_FREQ].getCurrentValue(),
	        .route = route != nullptr ? route->getValue() : 0};
}
SimpleString StringFrom(Values const& values) {
	const std::string text =
	    std::format("unpatched {}, patched {}, route {}", values.unpatched, values.patched, values.route);
	return {text.c_str()};
}

// The synth's clip given a value in each collection a preset keeps.
Values setValues(Instruments& world) {
	ParamManager& manager = world.synth_clip->paramManager;
	manager.getUnpatchedParamSet()->getClipValueStorage(params::UNPATCHED_PORTAMENTO)->setValue(1 << 29);
	manager.getPatchedParamSet()->getClipValueStorage(params::LOCAL_LPF_FREQ)->setValue(-(1 << 28));
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithParamId* lane =
	    world.stack(memory)
	        ->addTimelineCounter(world.synth_clip)
	        ->addOtherTwoThingsButNoNoteRow(world.synth, &manager)
	        ->addParamCollectionAndId(manager.getPatchCableSet(), manager.getPatchCableSetSummary(), kRoute);
	CHECK(manager.getPatchCableSet()->getAutoParamFromId(lane, true)->autoParam != nullptr);
	manager.getPatchCableSet()->getClipValueStorage(kRoute)->setValue(1 << 27);
	return valuesOf(manager);
}
} // namespace

// CppUTest macros generate owning factories, static registration, and assertion
// branches. These diagnostics describe framework expansion rather than test logic.
// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(PresetFileTests){};

// A synth's preset saved as the preset save screen saves it loads back, as the load screen loads one into the song,
// with the values it was saved with.
TEST(PresetFileTests, ASynthsPresetLoadsBackWithItsValues) {
	Instruments world;
	Values saved = setValues(world);
	std::string text = savePreset(*world.song, *world.synth, world.synth_clip);

	Instrument* loaded = loadPreset(*world.song, OutputType::SYNTH, text);
	if (loaded == nullptr) {
		FAIL("the preset didn't load");
		return;
	}
	// In the song, as a loaded instrument goes, which destroys it with the song.
	world.song->addOutput(loaded);
	ParamManager* manager = world.song->getBackedUpParamManagerPreferablyWithClip(
	    static_cast<ModControllableAudio*>(loaded->toModControllable()), nullptr);
	if (manager == nullptr) {
		FAIL("the loaded synth has no parameters");
		return;
	}

	CHECK_EQUAL(saved, valuesOf(*manager));
}
namespace {
// Everything a preset holds of a parameter manager, sorted: its values, but not its expression, which a preset doesn't
// keep.
std::vector<std::string> presetContents(std::string const& owner, ParamManager& manager) {
	std::vector<std::string> lines = param_contents::contents(owner, manager, false, params::Kind::EXPRESSION);
	std::ranges::sort(lines);
	return lines;
}

void checkSame(std::vector<std::string> const& saved, std::vector<std::string> const& read, char const* what) {
	std::string differences = param_contents::differences(saved, read);
	if (!differences.empty()) {
		FAIL((std::string(what) + ":\n" + differences).c_str());
	}
}

// Saves an instrument's preset as folder/name from its clip, as the preset save screen does
// (SaveInstrumentPresetUI::performSave()): the file, then the instrument takes the preset's slot and the saved values
// become its parameters' baselines (Output::captureSavedPreset()). Returns the file's text.
std::string savePresetAsTheSaveScreenDoes(Song* song, Instrument* instrument, Clip* clip, char const* folder,
                                          char const* name) {
	PresetSaveValues saved_values;
	std::string text = savePreset(*song, *instrument, clip);
	instrument->name.set(name);
	instrument->dirPath.set(folder);
	instrument->mightExistOnCard = true;
	LONGS_EQUAL(static_cast<int>(Error::NONE), static_cast<int>(saved_values.error()));
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(instrument->captureSavedPreset(song, clip, saved_values)));
	return text;
}

// Loads a preset from a file's text as the load screen loads one into the song, as an instrument no clip uses yet.
Instrument* loadIntoSong(Song* song, OutputType type, std::string& text) {
	Instrument* loaded = loadPreset(*song, type, text);
	CHECK(loaded != nullptr);
	// In the song, as a loaded instrument goes, which destroys it with the song.
	song->addOutput(loaded);
	return loaded;
}

ParamManager& backedUp(Song* song, ModControllableAudio* owner) {
	ParamManager* manager = song->getBackedUpParamManagerPreferablyWithClip(owner, nullptr);
	CHECK(manager != nullptr);
	return *manager;
}

void addRoutes(ParamManager& manager) {
	param_contents::addRoute(manager, PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST);
	param_contents::addRoute(manager, PatchSource::ENVELOPE_1, params::LOCAL_LPF_FREQ);
	param_contents::addRoute(manager, PatchSource::VELOCITY, params::GLOBAL_VOLUME_POST_FX);
}
} // namespace

// A synth with every parameter set apart from the others, and routes, saved as a preset: its clip keeps each value as
// the saved values become the synth's baselines, and the preset loads back with each value and route.
TEST(PresetFileTests, EverySynthParameterLoadsBackFromItsPreset) {
	Instruments world;
	ParamManager& manager = world.synth_clip->paramManager;
	addRoutes(manager);
	uint32_t next = 0;
	param_contents::setAll(manager, next);
	const std::vector<std::string> saved = presetContents("synth", manager);

	std::string text = savePresetAsTheSaveScreenDoes(world.song, world.synth, world.synth_clip, "SYNTHS", "EVERY");
	checkSame(saved, presetContents("synth", manager), "the clip changed as its values became the baselines");

	Instrument* loaded = loadIntoSong(world.song, OutputType::SYNTH, text);
	checkSame(
	    saved,
	    presetContents("synth", backedUp(world.song, static_cast<ModControllableAudio*>(loaded->toModControllable()))),
	    "loaded otherwise than saved");
}

// A kit with every parameter of its own and of its row's drum set apart from the others, and routes on the drum, saved
// as a preset: its clip and row keep each value, and the preset loads back with each, the kit's and the
// drum's.
TEST(PresetFileTests, EveryKitParameterLoadsBackFromItsPreset) {
	Instruments world;
	addRoutes(world.row->paramManager);
	uint32_t next = 0;
	param_contents::setAll(world.kit_clip->paramManager, next);
	param_contents::setAll(world.row->paramManager, next);
	auto kit_contents = [](ParamManager& kit, ParamManager& drum) {
		std::vector<std::string> lines = presetContents("kit", kit);
		std::ranges::copy(presetContents("drum", drum), std::back_inserter(lines));
		std::ranges::sort(lines);
		return lines;
	};
	const std::vector<std::string> saved = kit_contents(world.kit_clip->paramManager, world.row->paramManager);

	std::string text = savePresetAsTheSaveScreenDoes(world.song, world.kit, world.kit_clip, "KITS", "EVERY");
	checkSame(saved, kit_contents(world.kit_clip->paramManager, world.row->paramManager),
	          "the clip changed as its values became the baselines");

	auto* loaded = static_cast<Kit*>(loadIntoSong(world.song, OutputType::KIT, text));
	CHECK(loaded->firstDrum != nullptr);
	CHECK(loaded->firstDrum->type == DrumType::SOUND);
	checkSame(saved,
	          kit_contents(backedUp(world.song, static_cast<ModControllableAudio*>(loaded->toModControllable())),
	                       backedUp(world.song, static_cast<SoundDrum*>(loaded->firstDrum))),
	          "loaded otherwise than saved");
}

// A kit row's drum with every parameter set apart from the others, and routes, saved as a preset of its own, as the
// kit row save screen does (SaveKitRowUI::performSave()): its row keeps each value as they become the drum's
// baselines, and the preset loads back into a drum, as loading a preset to a kit row does
// (StorageManager::loadSynthToDrum()), with each value and route.
TEST(PresetFileTests, EveryDrumParameterLoadsBackFromItsKitRowPreset) {
	Instruments world;
	ParamManager& manager = world.row->paramManager;
	addRoutes(manager);
	uint32_t next = 0;
	param_contents::setAll(manager, next);
	const std::vector<std::string> saved = presetContents("drum", manager);

	std::string text;
	{
		PresetSaveValues saved_values;
		text = saveDrumPreset(*world.drum, manager);
		world.drum->drumName = "DRUM";
		world.drum->path.set("SYNTHS");
		LONGS_EQUAL(static_cast<int>(Error::NONE), static_cast<int>(saved_values.error()));
		LONGS_EQUAL(static_cast<int>(Error::NONE), static_cast<int>(world.kit->captureSavedDrumPreset(
		                                               world.song, world.drum, &manager, saved_values)));
	}
	checkSame(saved, presetContents("drum", manager), "the row changed as its values became the baselines");

	SoundDrum* loaded = loadDrumPreset(*world.song, world.kit_clip, text);
	CHECK(loaded != nullptr);
	const std::vector<std::string> read = presetContents("drum", backedUp(world.song, loaded));
	// A drum no kit has: its backed-up parameters go with it.
	world.song->deleteBackedUpParamManagersForModControllable(loaded);
	loaded->~SoundDrum();
	delugeDealloc(loaded);
	checkSame(saved, read, "loaded otherwise than saved");
}

// A MIDI clip's CCs, each at a value set apart from the others, saved as a preset: its clip keeps each value as they
// become the instrument's baselines (its preset MIDI values), and the preset loads back with each.
TEST(PresetFileTests, EveryMidiCCsValueLoadsBackFromItsPreset) {
	Instruments world;
	InstrumentClip* clip = world.addMidiClip();
	MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
	uint32_t next = 0;
	for (int32_t cc = 0; cc < kNumRealCCNumbers; ++cc) {
		MIDIParam* param = ccs->params.getOrCreateParamFromCC(cc);
		if (param == nullptr) {
			FAIL("the MIDI clip took no CC");
			return;
		}
		param->param.setCurrentValueBasicForSetup(param_contents::distinct(next));
	}
	auto clip_values = [&] {
		std::vector<std::string> lines;
		for (int32_t cc = 0; cc < kNumRealCCNumbers; ++cc) {
			MIDIParam* param = ccs->params.getParamFromCC(cc);
			lines.push_back("CC " + std::to_string(cc) + " "
			                + (param != nullptr ? std::to_string(param->param.getCurrentValue()) : "none"));
		}
		std::ranges::sort(lines);
		return lines;
	};
	const std::vector<std::string> saved = clip_values();

	auto* midi = static_cast<MIDIInstrument*>(clip->output);
	std::string text = savePresetAsTheSaveScreenDoes(world.song, midi, clip, "MIDI", "EVERY");
	checkSame(saved, clip_values(), "the clip changed as its values became the baselines");

	auto* loaded = static_cast<MIDIInstrument*>(loadIntoSong(world.song, OutputType::MIDI_OUT, text));
	std::vector<std::string> read;
	read.reserve(kNumRealCCNumbers);
	for (int32_t cc = 0; cc < kNumRealCCNumbers; ++cc) {
		read.push_back("CC " + std::to_string(cc) + " " + std::to_string(loaded->getPresetMidiValue(cc)));
	}
	std::ranges::sort(read);
	checkSame(saved, read, "loaded otherwise than saved");
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
