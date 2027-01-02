#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_descriptor.h"
#include "song_files.h"
#include <array>
#include <format>
#include <string>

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
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
