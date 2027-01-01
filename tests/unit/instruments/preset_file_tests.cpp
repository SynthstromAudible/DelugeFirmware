#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/load/load_instrument_preset_ui.h"
#include "instruments.h"
#include "modulation/automation/auto_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_descriptor.h"
#include "storage/file_item.h"
#include "storage/storage_manager.h"
#include "util/d_string.h"
#include <array>
#include <format>
#include <string>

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
		if (cc == nullptr || cc->autoParam == nullptr) {
			FAIL("the MIDI clip has no CC 74");
			return;
		}
		CHECK(cc->autoParam->setNodeAtPos(0, 1 << 28, false) >= 0);
		CHECK(cc->autoParam->setNodeAtPos(48, -(1 << 28), false) >= 0);
		cc->paramCollection->notifyParamModifiedInSomeWay(cc, 0, true, false, true);
	}
	auto cc_nodes = [&] {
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
	if (synth == nullptr) {
		FAIL("the clip changed to no synth");
		return;
	}
	CHECK(clip->output == synth);
	CHECK(synth != world.synth);
	CHECK(synth->type == OutputType::SYNTH);
	STRCMP_EQUAL("SAVED", synth->name.get());
	CHECK_EQUAL(saved, valuesOf(clip->paramManager));

	Instrument* midi = clip->changeOutputType(world.stack(memory)->addTimelineCounter(clip), OutputType::MIDI_OUT);
	CHECK(midi != nullptr);
	CHECK(clip->output->type == OutputType::MIDI_OUT);
	LONGS_EQUAL(2, cc_nodes());
	// The browser's folder, which the preset lookups set, is the firmware's to keep; the test began without it.
	Browser::currentDir.clear();
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
