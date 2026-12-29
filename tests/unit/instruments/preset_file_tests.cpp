#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/load/load_instrument_preset_ui.h"
#include "instruments.h"
#include "model/instrument/midi_instrument.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_set.h"
#include "param_contents.h"
#include "processing/sound/sound_drum.h"
#include "storage/file_item.h"
#include "storage/preset_save_values.h"
#include "storage/storage_manager.h"
#include "util/d_string.h"
#include <algorithm>
#include <array>
#include <string>
#include <vector>

// Presets written to a card and read back from it, as the save and load screens write and read them, on a card held in
// memory (firmware_host::CardIn): the firmware's own file system, writer and reader.

namespace {
constexpr int32_t routeId(PatchSource source, int32_t param) {
	ParamDescriptor route;
	route.setToHaveParamAndSource(param, source);
	return static_cast<int32_t>(route.data);
}
constexpr int32_t kRoute = routeId(PatchSource::LFO_GLOBAL_2, params::LOCAL_LPF_FREQ);

// Writes the synth's preset to path, as the preset save screen does (SaveInstrumentPresetUI::performSave()), without
// giving the synth the preset's slot, so the preset is one no instrument in the song uses.
void savePreset(Instruments& world, char const* path) {
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(StorageManager::createXMLFile(path, smSerializer, false, false)));
	static_cast<Instrument*>(world.synth)->writeToFile(world.synth_clip, world.song);
	CHECK(GetSerializer().closeFileAfterWriting(path, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", "\n</sound>\n")
	      == Error::NONE);
}

// Looks for a synth preset as start-up does when it sets up a blank song (Song::setupDefault()), which sets up the
// browser's file types for the preset lookups that follow (LoadInstrumentPresetUI's), as on the Deluge.
void browseAsStartUpDoes() {
	CHECK(Browser::currentDir.set("SYNTHS") == Error::NONE);
	CHECK(loadInstrumentPresetUI
	          .findAnUnlaunchedPresetIncludingWithinSubfolders(nullptr, OutputType::SYNTH, Availability::ANY)
	          .has_value());
	Browser::emptyFileItems();
}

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
	return {manager.getUnpatchedParamSet()->params[params::UNPATCHED_PORTAMENTO].getCurrentValue(),
	        manager.getPatchedParamSet()->params[params::LOCAL_LPF_FREQ].getCurrentValue(),
	        route != nullptr ? route->getValue() : 0};
}
SimpleString StringFrom(Values const& values) {
	return StringFromFormat("unpatched %d, patched %d, route %d", static_cast<int>(values.unpatched),
	                        static_cast<int>(values.patched), static_cast<int>(values.route));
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

// A synth's preset written to the card loads back, as the load screen loads one into the song, with the values it was
// saved with.
TEST(PresetFileTests, ASynthsPresetLoadsBackWithItsValues) {
	Instruments world;
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	Values saved = setValues(world);
	savePreset(world, "SYNTHS/SAVED.XML");

	FilePointer file{};
	CHECK(StorageManager::fileExists("SYNTHS/SAVED.XML", &file));
	String name;
	name.set("SAVED");
	String folder;
	folder.set("SYNTHS");
	Instrument* loaded = nullptr;
	CHECK(StorageManager::loadInstrumentFromFile(world.song, nullptr, OutputType::SYNTH, false, &loaded, &file, &name,
	                                             &folder)
	      == Error::NONE);
	CHECK(loaded != nullptr);
	// In the song, as a loaded instrument goes, which destroys it with the song.
	world.song->addOutput(loaded);
	ParamManager* manager = world.song->getBackedUpParamManagerPreferablyWithClip(
	    static_cast<ModControllableAudio*>(loaded->toModControllable()), nullptr);
	CHECK(manager != nullptr);

	CHECK_EQUAL(saved, valuesOf(*manager));
}
// A MIDI clip changed to a synth, as the load screen changes a clip's type (InstrumentClip::changeOutputType()), takes
// the first preset in the synths' folder no instrument in the song uses, with that preset's values. Changed back to
// MIDI, it gets back its CCs' automation, which it kept while it was a synth (backedUpParamManagerMIDI).
TEST(PresetFileTests, AMidiClipChangedToASynthLoadsAPresetAndChangedBackKeepsItsCCs) {
	Instruments world;
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	Values saved = setValues(world);
	savePreset(world, "SYNTHS/SAVED.XML");
	browseAsStartUpDoes();
	InstrumentClip* clip = world.addMidiClip();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	{
		ParamManagerForTimeline& manager = clip->paramManager;
		ModelStackWithAutoParam* cc = manager.getMIDIParamCollection()->getAutoParamFromId(
		    world.stack(memory)
		        ->addTimelineCounter(clip)
		        ->addOtherTwoThingsButNoNoteRow(clip->output->toModControllable(), &manager)
		        ->addParamCollectionAndId(manager.getMIDIParamCollection(), manager.getMIDIParamCollectionSummary(),
		                                  74),
		    true);
		CHECK(cc->autoParam != nullptr);
		CHECK(cc->autoParam->setNodeAtPos(0, 1 << 28, false) >= 0);
		CHECK(cc->autoParam->setNodeAtPos(48, -(1 << 28), false) >= 0);
		cc->paramCollection->notifyParamModifiedInSomeWay(cc, 0, true, false, true);
	}
	auto ccNodes = [&] {
		ParamManagerForTimeline& manager = clip->paramManager;
		std::array<char, MODEL_STACK_MAX_SIZE> cc_memory{};
		ModelStackWithAutoParam* cc = manager.getMIDIParamCollection()->getAutoParamFromId(
		    world.stack(cc_memory)
		        ->addTimelineCounter(clip)
		        ->addOtherTwoThingsButNoNoteRow(clip->output->toModControllable(), &manager)
		        ->addParamCollectionAndId(manager.getMIDIParamCollection(), manager.getMIDIParamCollectionSummary(),
		                                  74),
		    false);
		return cc != nullptr && cc->autoParam != nullptr ? cc->autoParam->nodeCount() : 0;
	};

	Instrument* synth = clip->changeOutputType(world.stack(memory)->addTimelineCounter(clip), OutputType::SYNTH);
	CHECK(synth != nullptr);
	CHECK(clip->output == synth);
	CHECK(synth != world.synth);
	CHECK(synth->type == OutputType::SYNTH);
	STRCMP_EQUAL("SAVED", synth->name.get());
	CHECK_EQUAL(saved, valuesOf(clip->paramManager));

	Instrument* midi = clip->changeOutputType(world.stack(memory)->addTimelineCounter(clip), OutputType::MIDI_OUT);
	CHECK(midi != nullptr);
	CHECK(clip->output->type == OutputType::MIDI_OUT);
	LONGS_EQUAL(2, ccNodes());
	// The browser's folder, which the preset lookups set, is the firmware's to keep; the test began without it.
	Browser::currentDir.clear();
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

// Saves an instrument's preset to path from its clip, as the preset save screen does
// (SaveInstrumentPresetUI::performSave()): the file, then the instrument takes the preset's slot and the saved values
// become its parameters' baselines (Output::captureSavedPreset()).
void savePresetAsTheSaveScreenDoes(Song* song, Instrument* instrument, Clip* clip, char const* folder, char const* name,
                                   char const* endString) {
	std::string path = std::string(folder) + "/" + name + ".XML";
	PresetSaveValues saved_values;
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(StorageManager::createXMLFile(path.c_str(), smSerializer, false, false)));
	instrument->writeToFile(clip, song);
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(GetSerializer().closeFileAfterWriting(
	                path.c_str(), "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", endString)));
	instrument->name.set(name);
	instrument->dirPath.set(folder);
	instrument->mightExistOnCard = true;
	LONGS_EQUAL(static_cast<int>(Error::NONE), static_cast<int>(saved_values.error()));
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(instrument->captureSavedPreset(song, clip, saved_values)));
}

// Loads the preset at folder/name from the card as the load screen loads one into the song, as an instrument no clip
// uses yet.
Instrument* loadPreset(Song* song, OutputType type, char const* folder, char const* name) {
	std::string path = std::string(folder) + "/" + name + ".XML";
	FilePointer file{};
	CHECK(StorageManager::fileExists(path.c_str(), &file));
	String name_string;
	name_string.set(name);
	String folder_string;
	folder_string.set(folder);
	Instrument* loaded = nullptr;
	LONGS_EQUAL(static_cast<int>(Error::NONE),
	            static_cast<int>(StorageManager::loadInstrumentFromFile(song, nullptr, type, false, &loaded, &file,
	                                                                    &name_string, &folder_string)));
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

// A preset doesn't hold a synth's latch, which only a song's automation of it sets: it's left off.
void latchOff(ParamManager& manager) {
	if (SequencerParamSet* sequencer = manager.getSequencerParamSet()) {
		sequencer->params[params::SEQUENCER_LATCH].setCurrentValueBasicForSetup(-2147483648);
	}
}

void addRoutes(ParamManager& manager) {
	param_contents::addRoute(manager, PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST);
	param_contents::addRoute(manager, PatchSource::ENVELOPE_1, params::LOCAL_LPF_FREQ);
	param_contents::addRoute(manager, PatchSource::VELOCITY, params::GLOBAL_VOLUME_POST_FX);
}
} // namespace

// A synth with every parameter set apart from the others, and routes, saved as a preset: its clip keeps each value as
// the saved values become the synth's baselines, and the preset loads back from the card with each value and route.
TEST(PresetFileTests, EverySynthParameterLoadsBackFromItsPreset) {
	Instruments world;
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	ParamManager& manager = world.synth_clip->paramManager;
	addRoutes(manager);
	uint32_t next = 0;
	param_contents::setAll(manager, next);
	latchOff(manager);
	const std::vector<std::string> saved = presetContents("synth", manager);

	savePresetAsTheSaveScreenDoes(world.song, world.synth, world.synth_clip, "SYNTHS", "EVERY", "\n</sound>\n");
	checkSame(saved, presetContents("synth", manager), "the clip changed as its values became the baselines");

	Instrument* loaded = loadPreset(world.song, OutputType::SYNTH, "SYNTHS", "EVERY");
	checkSame(
	    saved,
	    presetContents("synth", backedUp(world.song, static_cast<ModControllableAudio*>(loaded->toModControllable()))),
	    "loaded otherwise than saved");
}

// A kit with every parameter of its own and of its row's drum set apart from the others, and routes on the drum, saved
// as a preset: its clip and row keep each value, and the preset loads back from the card with each, the kit's and the
// drum's.
TEST(PresetFileTests, EveryKitParameterLoadsBackFromItsPreset) {
	Instruments world;
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	addRoutes(world.row->paramManager);
	uint32_t next = 0;
	param_contents::setAll(world.kit_clip->paramManager, next);
	param_contents::setAll(world.row->paramManager, next);
	latchOff(world.kit_clip->paramManager);
	latchOff(world.row->paramManager);
	auto kitContents = [](ParamManager& kit, ParamManager& drum) {
		std::vector<std::string> lines = presetContents("kit", kit);
		std::ranges::copy(presetContents("drum", drum), std::back_inserter(lines));
		std::ranges::sort(lines);
		return lines;
	};
	const std::vector<std::string> saved = kitContents(world.kit_clip->paramManager, world.row->paramManager);

	savePresetAsTheSaveScreenDoes(world.song, world.kit, world.kit_clip, "KITS", "EVERY", "\n</kit>\n");
	checkSame(saved, kitContents(world.kit_clip->paramManager, world.row->paramManager),
	          "the clip changed as its values became the baselines");

	auto* loaded = static_cast<Kit*>(loadPreset(world.song, OutputType::KIT, "KITS", "EVERY"));
	CHECK(loaded->firstDrum != nullptr);
	CHECK(loaded->firstDrum->type == DrumType::SOUND);
	checkSame(saved,
	          kitContents(backedUp(world.song, static_cast<ModControllableAudio*>(loaded->toModControllable())),
	                      backedUp(world.song, static_cast<SoundDrum*>(loaded->firstDrum))),
	          "loaded otherwise than saved");
}

// A kit row's drum with every parameter set apart from the others, and routes, saved as a preset of its own, as the
// kit row save screen does (SaveKitRowUI::performSave()): its row keeps each value as they become the drum's
// baselines, and the preset loads back from the card into a drum, as loading a preset to a kit row does
// (StorageManager::loadSynthToDrum()), with each value and route.
TEST(PresetFileTests, EveryDrumParameterLoadsBackFromItsKitRowPreset) {
	Instruments world;
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	ParamManager& manager = world.row->paramManager;
	addRoutes(manager);
	uint32_t next = 0;
	param_contents::setAll(manager, next);
	latchOff(manager);
	const std::vector<std::string> saved = presetContents("drum", manager);

	{
		PresetSaveValues saved_values;
		LONGS_EQUAL(static_cast<int>(Error::NONE),
		            static_cast<int>(StorageManager::createXMLFile("SYNTHS/DRUM.XML", smSerializer, false, false)));
		world.drum->writeToFileAsInstrument(false, &manager);
		LONGS_EQUAL(static_cast<int>(Error::NONE),
		            static_cast<int>(GetSerializer().closeFileAfterWriting(
		                "SYNTHS/DRUM.XML", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", "\n</sound>\n")));
		world.drum->drumName = "DRUM";
		world.drum->path.set("SYNTHS");
		LONGS_EQUAL(static_cast<int>(Error::NONE), static_cast<int>(saved_values.error()));
		LONGS_EQUAL(static_cast<int>(Error::NONE), static_cast<int>(world.kit->captureSavedDrumPreset(
		                                               world.song, world.drum, &manager, saved_values)));
	}
	checkSame(saved, presetContents("drum", manager), "the row changed as its values became the baselines");

	FilePointer file{};
	CHECK(StorageManager::fileExists("SYNTHS/DRUM.XML", &file));
	String name;
	name.set("DRUM");
	String folder;
	folder.set("SYNTHS");
	SoundDrum* loaded = nullptr;
	LONGS_EQUAL(static_cast<int>(Error::NONE), static_cast<int>(StorageManager::loadSynthToDrum(
	                                               world.song, world.kit_clip, false, &loaded, &file, &name, &folder)));
	CHECK(loaded != nullptr);
	const std::vector<std::string> read = presetContents("drum", backedUp(world.song, loaded));
	// A drum no kit has: its backed-up parameters go with it.
	world.song->deleteBackedUpParamManagersForModControllable(loaded);
	loaded->~SoundDrum();
	delugeDealloc(loaded);
	checkSame(saved, read, "loaded otherwise than saved");
}

// A MIDI clip's CCs, each at a value set apart from the others, saved as a preset: its clip keeps each value as they
// become the instrument's baselines (its preset MIDI values), and the preset loads back from the card with each.
TEST(PresetFileTests, EveryMidiCCsValueLoadsBackFromItsPreset) {
	Instruments world;
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	InstrumentClip* clip = world.addMidiClip();
	MIDIParamCollection* ccs = clip->paramManager.getMIDIParamCollection();
	uint32_t next = 0;
	for (int32_t cc = 0; cc < kNumRealCCNumbers; ++cc) {
		MIDIParam* param = ccs->params.getOrCreateParamFromCC(cc);
		CHECK(param != nullptr);
		param->param.setCurrentValueBasicForSetup(param_contents::distinct(next));
	}
	auto clipValues = [&] {
		std::vector<std::string> lines;
		for (int32_t cc = 0; cc < kNumRealCCNumbers; ++cc) {
			MIDIParam* param = ccs->params.getParamFromCC(cc);
			lines.push_back("CC " + std::to_string(cc) + " "
			                + (param != nullptr ? std::to_string(param->param.getCurrentValue()) : "none"));
		}
		std::ranges::sort(lines);
		return lines;
	};
	const std::vector<std::string> saved = clipValues();

	auto* midi = static_cast<MIDIInstrument*>(clip->output);
	savePresetAsTheSaveScreenDoes(world.song, midi, clip, "MIDI", "EVERY", "\n</midi>\n");
	checkSame(saved, clipValues(), "the clip changed as its values became the baselines");

	auto* loaded = static_cast<MIDIInstrument*>(loadPreset(world.song, OutputType::MIDI_OUT, "MIDI", "EVERY"));
	std::vector<std::string> read;
	for (int32_t cc = 0; cc < kNumRealCCNumbers; ++cc) {
		read.push_back("CC " + std::to_string(cc) + " " + std::to_string(loaded->getPresetMidiValue(cc)));
	}
	std::ranges::sort(read);
	checkSame(saved, read, "loaded otherwise than saved");
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
