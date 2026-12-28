#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "io/midi/midi_device.h"
#include "memory/general_memory_allocator.h"
#include "mocks/attribute_io.h"
#include "mocks/memory.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_param_change.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/sound_template.h"
#include "storage/flash_storage.h"
#include "storage/preset_save_values.h"
#include "storage/storage_manager.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace params = deluge::modulation::params;
using params::Kind;

namespace {
[[noreturn]] void unexpected(char const* what) {
	FAIL(what);
	std::abort();
}

// An object in the firmware's memory, as the firmware creates its songs, clips and instruments.
template <typename T, typename... Args>
T& create(Args&&... args) {
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(T));
	CHECK(memory != nullptr);
	return *new (memory) T(std::forward<Args>(args)...);
}

// Makes clip its output's active one, as launching it does, or leaves the output with none.
void makeActive(Song& song, Output& output, Clip* clip) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStack* stack = setupModelStackWithSong(memory.data(), &song);
	output.setActiveClip(clip != nullptr ? stack->addTimelineCounter(clip) : nullptr, PgmChangeSend::NEVER);
}

// The current song, made and destroyed as the firmware makes and replaces one, with the instruments and clips the
// firmware makes for them (StorageManager::createNewInstrument(), InstrumentClip::setInstrument()). Its undo history
// goes before it, as the firmware's does, and the song destroys its clips and instruments.
class FirmwareSong {
public:
	Song& song = create<Song>();

	FirmwareSong() { currentSong = &song; }
	FirmwareSong(const FirmwareSong&) = delete;
	FirmwareSong& operator=(const FirmwareSong&) = delete;
	FirmwareSong(FirmwareSong&&) = delete;
	FirmwareSong& operator=(FirmwareSong&&) = delete;
	~FirmwareSong() {
		actionLogger.deleteAllLogs();
		// The song deletes the clips it holds.
		for (Clip* clip : loose_) {
			if (song.sessionClips.getIndexForClip(clip) < 0 && song.arrangementOnlyClips.getIndexForClip(clip) < 0) {
				clip->~Clip();
				delugeDealloc(clip);
			}
		}
		song.~Song();
		delugeDealloc(&song);
		currentSong = nullptr;
	}

	// A new synth, as a new song's first clip gets (Song::ensureAtLeastOneSessionClip()), with no routes, and with the
	// parameters its first clip takes.
	SoundInstrument& addSynth() {
		auto params = std::make_unique<ParamManagerForTimeline>();
		auto& synth =
		    *static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, params.get()));
		synth.setupAsBlankSynth(params.get());
		// The tests move the filter from where it starts, so it starts in range whatever the init patch sets it to
		params->getPatchedParamSet()->params[params::LOCAL_LPF_FREQ].setCurrentValueBasicForSetup(
		    getParamFromUserValue(params::LOCAL_LPF_FREQ, 40));
		// No routes, as a preset saved without any has: the tests add the ones they need. Cleared as a new DX synth's
		// are, before any clip takes the parameters (Sound::setupAsBlankSynth()).
		params->getPatchCableSet()->numPatchCables = 0;
		song.addOutput(&synth);
		new_params_.emplace_back(&synth, std::move(params));
		return synth;
	}
	// A new MIDI instrument, with the parameters its first clip takes.
	MIDIInstrument& addMidi() {
		auto params = std::make_unique<ParamManagerForTimeline>();
		auto& midi =
		    *static_cast<MIDIInstrument*>(StorageManager::createNewInstrument(OutputType::MIDI_OUT, params.get()));
		song.addOutput(&midi);
		new_params_.emplace_back(&midi, std::move(params));
		return midi;
	}
	// A clip of the instrument in the song's session, of a 32-tick loop. The instrument's first clip takes the
	// parameters made with it; another's come from the song's backups or another of its clips
	// (Clip::solicitParamManager()).
	InstrumentClip& addClip(Instrument& instrument) {
		auto& clip = create<InstrumentClip>(&song);
		clip.loopLength = 32;
		CHECK(song.sessionClips.insertClipAtIndex(&clip, song.sessionClips.getNumElements()) == Error::NONE);
		ParamManagerForTimeline* made = nullptr;
		for (auto& [owner, params] : new_params_) {
			if (owner == &instrument && params->containsAnyMainParamCollections()) {
				made = params.get();
			}
		}
		CHECK(clip.setInstrument(&instrument, &song, made) == Error::NONE);
		return clip;
	}
	// A clip of no instrument, for a test to set up by hand. The song deletes it if the test puts it in the song.
	template <typename ClipType = InstrumentClip>
	ClipType& addLooseClip() {
		ClipType* clip = nullptr;
		if constexpr (std::is_same_v<ClipType, InstrumentClip>) {
			clip = &create<InstrumentClip>(&song);
		}
		else {
			clip = &create<ClipType>();
		}
		clip->loopLength = 32;
		loose_.push_back(clip);
		return *clip;
	}

private:
	std::vector<std::pair<Instrument*, std::unique_ptr<ParamManagerForTimeline>>> new_params_;
	std::vector<Clip*> loose_;
};

// The production JSON writer, discarding what it writes, for a preset write's record of what it saved.
class DiscardingJsonSerializer final : public JsonSerializer {
public:
	void write(char const* /*output*/) override {}
};

// The production JSON writer, keeping what it writes. Each write runs on_write, as file output runs MIDI input.
class CapturingJsonSerializer final : public JsonSerializer {
public:
	std::string bytes;
	std::function<void()> on_write;
	void write(char const* output) override {
		bytes += output;
		if (on_write) {
			on_write();
		}
	}
};

constexpr int32_t routeId(PatchSource source, int32_t param) {
	ParamDescriptor route;
	route.setToHaveParamAndSource(param, source);
	return static_cast<int32_t>(route.data);
}

constexpr int32_t kRoute = routeId(PatchSource::LFO_GLOBAL_2, params::LOCAL_LPF_FREQ);
constexpr int32_t kStrength = 1 << 28;

// The current song, whose three clips play one synth with Track Link on. Linked edits record into the action
// logger, which undoes and redoes them.
class LinkedWorld : public FirmwareSong {
public:
	// The synth is its clips' output and the sound owning their shared baselines.
	SoundInstrument& output = addSynth();
	Sound& sound = output;
	InstrumentClip& a = addClip(output);
	InstrumentClip& b = addClip(output);
	InstrumentClip& c = addClip(output);

	LinkedWorld() { output.setTrackLink(true); }

	void makeActive(Clip* clip) { ::makeActive(song, output, clip); }
	// Whether the sound has recalculated its patching to the route's destination, which marks the destination's
	// sources changed, so the next render, and a held note, hear the route (Sound::recalculatePatchingToParam()).
	bool patchingRecalculated(int32_t id) const {
		PatchSource source = PatchSource::NOT_AVAILABLE;
		ParamDescriptor destination;
		PatchCableSet::dissectParamId(id, &destination, &source);
		return (sound.sourcesChanged & (1U << util::to_underlying(source))) != 0;
	}
	std::array<InstrumentClip*, 3> clips() { return {&a, &b, &c}; }

	// A backed-up manager of the sound, as a removed kit row or instrument keeps.
	ParamManager& addBackup() {
		int32_t i = song.backedUpParamManagers.getNumElements();
		CHECK(song.backedUpParamManagers.insertAtIndex(i) == Error::NONE);
		// The song's array holds the element, which the song destroys with it.
		// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
		auto* backup = new (song.backedUpParamManagers.getElementAddress(i))
		    BackedUpParamManager{.modControllable = &sound, .clip = nullptr, .paramManager{}};
		CHECK(backup->paramManager.setupWithPatching() == Error::NONE);
		sound.bindPresetValues(&backup->paramManager);
		return backup->paramManager;
	}

	static PatchCableSet& cables(ParamManager& manager) { return *manager.getPatchCableSet(); }
	static bool hasRoute(ParamManager& manager, int32_t id) {
		return cables(manager).getClipValueStorage(id) != nullptr;
	}
	static PatchCable& cable(ParamManager& manager, int32_t id) {
		PatchSource source = PatchSource::NOT_AVAILABLE;
		ParamDescriptor destination;
		PatchCableSet::dissectParamId(id, &destination, &source);
		int32_t c = cables(manager).getPatchCableIndex(source, destination);
		CHECK(std::cmp_less(c, cables(manager).numPatchCables));
		return std::span(cables(manager).patchCables).subspan(std::min(c, kMaxNumPatchCables - 1)).front();
	}
	static Polarity polarity(ParamManager& manager, int32_t id) { return cable(manager, id).polarity; }
	static void setPolarity(ParamManager& manager, int32_t id, Polarity value) { cable(manager, id).polarity = value; }

	ModelStackWithParamId* stack(std::array<char, MODEL_STACK_MAX_SIZE>& memory, InstrumentClip& clip, int32_t id) {
		return setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &song, &sound, &clip, &clip.paramManager)
		    ->addParamCollectionAndId(&cables(clip.paramManager), clip.paramManager.getPatchCableSetSummary(), id);
	}
	// A route a clip's own edit creates, with that clip's strength.
	void addRoute(InstrumentClip& clip, int32_t id, int32_t value) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		CHECK(cables(clip.paramManager).getAutoParamFromId(stack(memory, clip, id), true)->autoParam != nullptr);
		cables(clip.paramManager).getClipValueStorage(id)->setValue(value);
	}
	// The routes a clip has, as their IDs.
	static std::vector<int32_t> routesOf(ParamManager& manager) {
		std::vector<int32_t> ids;
		PatchCableSet& set = cables(manager);
		ids.reserve(set.numPatchCables);
		for (uint8_t c = 0; c < set.numPatchCables; ++c) {
			ids.push_back(
			    PatchCableSet::getParamId(set.patchCables[c].destinationParamDescriptor, set.patchCables[c].from));
		}
		return ids;
	}
	void deleteRoute(InstrumentClip& clip, int32_t id) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		cables(clip.paramManager).deleteRoute(stack(memory, clip, id), id);
		CHECK_FALSE(hasRoute(clip.paramManager, id));
	}
	// Uses every patch cable slot of a clip, with routes other than kRoute.
	void fill(InstrumentClip& clip) {
		for (int32_t p = params::LOCAL_OSC_A_VOLUME;
		     static_cast<int32_t>(cables(clip.paramManager).numPatchCables) < kMaxNumPatchCables; ++p) {
			for (int32_t s = 0; s < kNumPatchSources
			                    && static_cast<int32_t>(cables(clip.paramManager).numPatchCables) < kMaxNumPatchCables;
			     ++s) {
				addRoute(clip, routeId(static_cast<PatchSource>(s), p), kStrength);
			}
		}
	}

	Error setLinked(int32_t id, int32_t value) {
		return output.setPresetParameter(&song, &sound, Kind::PATCH_CABLE, id, value);
	}
	int32_t linkedValue(int32_t id) {
		const PatchCablePresetValues& values = sound.getPresetPatchCableValues();
		for (const auto& entry : std::span(values.entries).first(values.count)) {
			if (std::bit_cast<int32_t>(entry.id) == id) {
				return entry.value;
			}
		}
		return 0;
	}
	[[nodiscard]] static int32_t numUndoRecords() {
		Action* action = actionLogger.firstAction[BEFORE];
		int32_t count = 0;
		for (auto* cons = action != nullptr ? action->firstConsequence : nullptr; cons != nullptr; cons = cons->next) {
			++count;
		}
		return count;
	}
	// As undo and redo do, without redrawing or navigating, as no UI is shown.
	static void undo() { CHECK(actionLogger.revert(BEFORE, false, false)); }
	static void redo() { CHECK(actionLogger.revert(AFTER, false, false)); }
	// The next edit starts a new action.
	static void forgetUndo() { actionLogger.deleteAllLogs(); }
};
} // namespace

// CppUTest macros generate owning factories, static registration, and assertion
// branches. These diagnostics describe framework expansion rather than test logic.
// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(TrackLinkTests){};

// A Track Link edit of a route sets its shared strength and creates the route in every clip of the output, as one
// undoable record, so all the clips play the route.
TEST(TrackLinkTests, LinkedEditCreatesTheRouteInEveryClip) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	for (InstrumentClip* clip : world.clips()) {
		CHECK(LinkedWorld::hasRoute(clip->paramManager, kRoute));
		CHECK_EQUAL(kStrength, LinkedWorld::cables(clip->paramManager).getClipValueStorage(kRoute)->getValue());
	}
	CHECK_EQUAL(1, LinkedWorld::numUndoRecords());
}

// Without Track Link, a control's edit of a route its clip lacks creates it in the clip, which needs a free cable slot:
// with every slot used, the edit shows too many patch cables and creates nothing.
TEST(TrackLinkTests, AnEditCreatingARouteInAFullClipShowsTooManyPatchCables) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.fill(world.a);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	firmware_host::shownError() = Error::NONE;
	LinkedWorld::cables(world.a.paramManager).setValueFromControl(kStrength, world.stack(memory, world.a, kRoute));
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	firmware_host::shownError() = Error::NONE;
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
}
// A linked edit giving a route a shared strength needs a slot in the sound's table, which other routes' nonzero
// strengths can fill: the edit is refused as too many patch cables, creating no route.
TEST(TrackLinkTests, ALinkedEditWithoutASharedStrengthSlotIsTooManyPatchCables) {
	LinkedWorld world;
	for (int32_t p = params::LOCAL_OSC_A_VOLUME; world.sound.getPresetPatchCableValues().count < kMaxNumPatchCables;
	     ++p) {
		int32_t* baseline = world.sound.getPresetValueStorage(Kind::PATCH_CABLE, routeId(PatchSource::VELOCITY, p));
		CHECK(baseline != nullptr);
		if (baseline == nullptr) {
			return;
		}
		*baseline = kStrength;
	}
	CHECK(world.setLinked(kRoute, kStrength) == Error::TOO_MANY_PATCH_CABLES);
	CHECK_EQUAL(0, world.linkedValue(kRoute));
	for (InstrumentClip* clip : world.clips()) {
		CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, kRoute));
	}
}
// A control addressing a route its clip lacks leaves creating it to the linked edit (Output::linkedEditCreatesRoute()),
// which creates it everywhere only once all clips have room; an edit of a region, or without Track Link, edits the
// clip's own route.
TEST(TrackLinkTests, AControlOfAMissingRouteLeavesItToTheLinkedEdit) {
	LinkedWorld world;
	world.addRoute(world.a, kRoute, kStrength);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	CHECK_FALSE(Output::linkedEditCreatesRoute(world.stack(memory, world.a, kRoute), false));
	CHECK(Output::linkedEditCreatesRoute(world.stack(memory, world.b, kRoute), false));
	// A region edit stays in its clip, and without Track Link the clip's own route is edited.
	CHECK_FALSE(Output::linkedEditCreatesRoute(world.stack(memory, world.b, kRoute), true));
	world.output.setTrackLink(false);
	CHECK_FALSE(Output::linkedEditCreatesRoute(world.stack(memory, world.b, kRoute), false));
}

// The knob indicator reads a lookup's collection, so an owner without knob parameters, e.g. a CV instrument, must
// clear the one a lookup for an earlier clip left on the shared stack.
TEST(TrackLinkTests, AnOwnerWithoutKnobParametersLeavesNoCollection) {
	LinkedWorld world;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithParamId* previous = world.stack(memory, world.a, kRoute);
	CVInstrument cv;
	ModelStackWithAutoParam* lookup = cv.getParamFromModEncoder(0, previous, true);
	CHECK(lookup->paramCollection == nullptr);
	CHECK(lookup->autoParam == nullptr);
	CHECK_EQUAL(0, lookup->paramId);
}

// A linked edit which would need a slot in a clip with every route slot used fails before changing anything, as too
// many patch cables, so no clip gets the route alone and no undo is recorded; clearing the route needs no slot and
// succeeds.
TEST(TrackLinkTests, ALinkedEditNeedingAFullClipsSlotChangesNothingButClearingNeedsNone) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	LinkedWorld::forgetUndo();
	// The clip visited first lacks the route too, so the check must come before creating it anywhere.
	world.deleteRoute(world.a, kRoute);
	world.deleteRoute(world.b, kRoute);
	world.fill(world.b);

	CHECK(world.setLinked(kRoute, kStrength / 2) == Error::TOO_MANY_PATCH_CABLES);
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(kMaxNumPatchCables, LinkedWorld::cables(world.b.paramManager).numPatchCables);
	CHECK_EQUAL(0, LinkedWorld::numUndoRecords());

	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK_EQUAL(0, world.linkedValue(kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.c.paramManager, kRoute));
}

// Setting a route's shared strength to the value it already has still creates the route in a clip which lacks it,
// recording one undo, so the clips don't stay out of step.
TEST(TrackLinkTests, AnUnchangedSharedValueRestoresARouteAClipLacks) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);

	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	CHECK_EQUAL(1, LinkedWorld::numUndoRecords());
}

// Undo removes the routes a linked edit created from backed-up managers as well as clips, and clearing a route removes
// it from them too; otherwise each edit and undo would leave a route behind until a backup filled.
TEST(TrackLinkTests, UndoingLinkedEditsLeavesNoRoutesInBackups) {
	LinkedWorld world;
	ParamManager& backup = world.addBackup();
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	CHECK(LinkedWorld::hasRoute(backup, kRoute));
	LinkedWorld::undo();
	CHECK_EQUAL(0, world.linkedValue(kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(backup, kRoute));
	for (InstrumentClip* clip : world.clips()) {
		CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, kRoute));
	}
	LinkedWorld::redo();
	CHECK(LinkedWorld::hasRoute(backup, kRoute));
	LinkedWorld::forgetUndo();

	// Creating and undoing more routes than a manager holds never fills the backup.
	for (int32_t s = 0; s < kNumPatchSources; ++s) {
		for (int32_t p : {params::LOCAL_PITCH_ADJUST, params::LOCAL_OSC_A_VOLUME, params::LOCAL_OSC_B_VOLUME}) {
			int32_t id = routeId(static_cast<PatchSource>(s), p);
			CHECK(world.setLinked(id, kStrength) == Error::NONE);
			LinkedWorld::undo();
			LinkedWorld::forgetUndo();
		}
	}
	CHECK_EQUAL(1, LinkedWorld::cables(backup).numPatchCables);

	// Clearing the shared strength removes the route the backup has, as it does from clips.
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK_EQUAL(0, LinkedWorld::cables(backup).numPatchCables);
}

// Redo recreates the routes undo deleted with the polarities they had, in clips and backups, and each cycle restores
// the polarities from its own deletion rather than an earlier one's.
TEST(TrackLinkTests, EachUndoAndRedoRestoresThePolaritiesItsDeletionLeft) {
	LinkedWorld world;
	ParamManager& backup = world.addBackup();
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	Polarity other = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR ? Polarity::UNIPOLAR
	                                                                                                : Polarity::BIPOLAR;
	for (InstrumentClip* clip : world.clips()) {
		LinkedWorld::setPolarity(clip->paramManager, kRoute, other);
	}
	LinkedWorld::setPolarity(backup, kRoute, other);

	// Undo deletes the routes it created; redo recreates them with the polarity they had.
	LinkedWorld::undo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	LinkedWorld::redo();
	for (InstrumentClip* clip : world.clips()) {
		CHECK(other == LinkedWorld::polarity(clip->paramManager, kRoute));
	}
	CHECK(other == LinkedWorld::polarity(backup, kRoute));

	// Back at the default, the next cycle doesn't bring back the earlier polarity.
	Polarity standard = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2);
	for (InstrumentClip* clip : world.clips()) {
		LinkedWorld::setPolarity(clip->paramManager, kRoute, standard);
	}
	LinkedWorld::setPolarity(backup, kRoute, standard);
	LinkedWorld::undo();
	LinkedWorld::redo();
	for (InstrumentClip* clip : world.clips()) {
		CHECK(standard == LinkedWorld::polarity(clip->paramManager, kRoute));
	}
	CHECK(standard == LinkedWorld::polarity(backup, kRoute));
}

// Undoing a linked clear restores each clip's route with the polarity it had, so a clip whose route had a polarity
// other than the default doesn't get the default back.
TEST(TrackLinkTests, UndoingALinkedClearRestoresTheDeletedPolarities) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	LinkedWorld::forgetUndo();
	Polarity other = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR ? Polarity::UNIPOLAR
	                                                                                                : Polarity::BIPOLAR;
	LinkedWorld::setPolarity(world.b.paramManager, kRoute, other);

	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	LinkedWorld::undo();
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK(other == LinkedWorld::polarity(world.b.paramManager, kRoute));
	CHECK(PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2)
	      == LinkedWorld::polarity(world.a.paramManager, kRoute));
}
// Undo recreates a cleared route only where it was, so a clip which lacked it doesn't gain it.
TEST(TrackLinkTests, UndoingALinkedClearDoesntGiveTheRouteToAClipWhichLackedIt) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);

	LinkedWorld::undo();
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::hasRoute(world.c.paramManager, kRoute));
	LinkedWorld::redo();
	CHECK_EQUAL(0, world.linkedValue(kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.c.paramManager, kRoute));
}

// A full clip which lacked a cleared route doesn't stop the undo, which would discard the history.
TEST(TrackLinkTests, UndoingALinkedClearSucceedsWhenAClipWhichLackedTheRouteIsFull) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	world.fill(world.b);
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);

	LinkedWorld::undo();
	CHECK(actionLogger.firstAction[AFTER] != nullptr);
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// Reapplying the shared strength, as a sound template does, restores a route a clip lacks; undo removes it again.
TEST(TrackLinkTests, RestoringAMissingRouteAtAnUnchangedStrengthIsUndoable) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	LinkedWorld::forgetUndo();

	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(1, LinkedWorld::numUndoRecords());
	LinkedWorld::undo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	LinkedWorld::redo();
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// A preset saved without a route clears its shared strength, which removes the route from backups too.
TEST(TrackLinkTests, SavingAPresetWithoutARouteRemovesItFromBackups) {
	LinkedWorld world;
	ParamManager& backup = world.addBackup();
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	LinkedWorld::forgetUndo();
	world.deleteRoute(world.a, kRoute);

	PresetSaveValues saved;
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(0, world.linkedValue(kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(backup, kRoute));
}

// A preset which replaces one route with another needs no extra slot in a full clip: the old route goes first.
TEST(TrackLinkTests, SavingAPresetWhichReplacesARouteFitsAFullClip) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	LinkedWorld::forgetUndo();
	world.fill(world.b);
	const int32_t replacement = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	world.deleteRoute(world.a, kRoute);
	world.addRoute(world.a, replacement, kStrength);

	PresetSaveValues saved;
	PresetSaveValues::record(&LinkedWorld::cables(world.a.paramManager), replacement, kStrength);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(kStrength, world.linkedValue(replacement));
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, replacement));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::hasRoute(world.c.paramManager, replacement));
}
// A preset save gives every clip the routes the preset has, each needing a cable slot. A clip lacking one, with every
// slot used, refuses the save as too many patch cables, before any clip or baseline changes.
TEST(TrackLinkTests, SavingAPresetWhoseRouteAFullClipLacksIsTooManyPatchCables) {
	LinkedWorld world;
	world.fill(world.b);
	const int32_t added = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	world.addRoute(world.a, added, kStrength);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, added));

	PresetSaveValues saved;
	PresetSaveValues::record(&LinkedWorld::cables(world.a.paramManager), added, kStrength);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::TOO_MANY_PATCH_CABLES);
	CHECK_EQUAL(0, world.linkedValue(added));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, added));
	CHECK_FALSE(LinkedWorld::hasRoute(world.c.paramManager, added));
}
// Later edits which reuse a cleared route's baseline slot don't stop undoing the clear, which reclaims a slot and
// recreates the route only where it was.
TEST(TrackLinkTests, UndoingALinkedClearAfterItsBaselineSlotWasReused) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	world.fill(world.b);
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	// Linking each of the full clip's routes fills the baseline table, the last one reusing the cleared slot.
	for (int32_t id : LinkedWorld::routesOf(world.b.paramManager)) {
		CHECK(world.setLinked(id, kStrength) == Error::NONE);
	}
	LinkedWorld::undo();

	LinkedWorld::undo();
	CHECK(actionLogger.firstAction[AFTER] != nullptr);
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::hasRoute(world.c.paramManager, kRoute));
}

// A strength turned through zero deletes and recreates the routes in one action; undo restores their polarities.
TEST(TrackLinkTests, UndoingAStrengthChangeThroughZeroRestoresPolarities) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	Polarity other = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR ? Polarity::UNIPOLAR
	                                                                                                : Polarity::BIPOLAR;
	LinkedWorld::setPolarity(world.b.paramManager, kRoute, other);
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK(world.setLinked(kRoute, -kStrength) == Error::NONE);

	LinkedWorld::undo();
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK(other == LinkedWorld::polarity(world.b.paramManager, kRoute));
}

// A route created or recreated without its shared strength moving updates the active clip's sound, as deleting one
// does, so a held note hears it.
TEST(TrackLinkTests, RestoringARouteAtAnUnchangedStrengthUpdatesTheActiveClip) {
	LinkedWorld world;
	world.makeActive(&world.a);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.a, kRoute);
	LinkedWorld::forgetUndo();

	world.sound.sourcesChanged = 0;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK(world.patchingRecalculated(kRoute));
	LinkedWorld::undo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	world.sound.sourcesChanged = 0;
	LinkedWorld::redo();
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK(world.patchingRecalculated(kRoute));
	world.makeActive(nullptr);
}

// A preset which saves a route at zero and adds a replacement needs no extra slot in a full clip.
TEST(TrackLinkTests, SavingAPresetWhichZeroesARouteAndAddsAnotherFitsAFullClip) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	LinkedWorld::forgetUndo();
	world.fill(world.b);
	const int32_t replacement = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	world.addRoute(world.a, replacement, kStrength);

	PresetSaveValues saved;
	PresetSaveValues::record(&LinkedWorld::cables(world.a.paramManager), kRoute, 0);
	PresetSaveValues::record(&LinkedWorld::cables(world.a.paramManager), replacement, kStrength);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(0, world.linkedValue(kRoute));
	CHECK_EQUAL(kStrength, world.linkedValue(replacement));
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, replacement));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// A preset saving a route at its unchanged shared strength still gives it to a clip which lacks it.
TEST(TrackLinkTests, SavingARouteAtItsUnchangedStrengthGivesItToAClipWhichLacksIt) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	LinkedWorld::forgetUndo();
	world.deleteRoute(world.b, kRoute);

	PresetSaveValues saved;
	PresetSaveValues::record(&LinkedWorld::cables(world.a.paramManager), kRoute, kStrength);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
}
// When undo can't take a snapshot of the routes, the strength and the routes go back together, so redo restores
// the route along with its strength.
TEST(TrackLinkTests, RedoAfterAnUndoWithoutMemoryForASnapshotRestoresTheRoute) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	// Undo first reserves patching for the clips losing the route: its list, then two tables for each of three clips.
	parameter_test::failAllocationAfter(1 + (2 * 3));
	LinkedWorld::undo();
	CHECK_EQUAL(0, world.linkedValue(kRoute));

	LinkedWorld::redo();
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	for (InstrumentClip* clip : world.clips()) {
		CHECK(LinkedWorld::hasRoute(clip->paramManager, kRoute));
	}
}

// Undo which gives a route back its polarity, with its strength unchanged, updates the active clip's sound.
TEST(TrackLinkTests, RestoringAPolarityUpdatesTheActiveClip) {
	LinkedWorld world;
	world.makeActive(&world.a);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	Polarity other = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR ? Polarity::UNIPOLAR
	                                                                                                : Polarity::BIPOLAR;
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, other);
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);

	world.sound.sourcesChanged = 0;
	LinkedWorld::undo();
	CHECK(other == LinkedWorld::polarity(world.a.paramManager, kRoute));
	CHECK(world.patchingRecalculated(kRoute));
	world.makeActive(nullptr);
}

// A MIDI preset save allocates the CCs other clips lack before changing any baseline, so running out of memory
// leaves every baseline as it was.
TEST(TrackLinkTests, AMidiPresetSaveWithoutMemoryChangesNoBaseline) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	InstrumentClip& a = firmware.addClip(output);
	InstrumentClip& b = firmware.addClip(output);
	auto& saved_ccs = a.paramManager.getMIDIParamCollection()->params;
	CHECK(saved_ccs.getOrCreateParamFromCC(1) != nullptr);
	CHECK(saved_ccs.getOrCreateParamFromCC(2) != nullptr);
	// Clip b's CCs fill the storage it has, so gaining another allocates.
	for (int32_t cc : {1, 10, 11, 12, 13, 14, 15, 16}) {
		CHECK(b.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(cc) != nullptr);
	}

	// CC 1 changes baseline. CC 2 keeps its baseline, but clip b lacks it.
	PresetSaveValues saved;
	PresetSaveValues::record(a.paramManager.getMIDIParamCollection(), 1, 5);
	PresetSaveValues::record(a.paramManager.getMIDIParamCollection(), 2, 0);
	parameter_test::failAllocationsAfter(0, 2);
	CHECK(output.captureSavedPreset(&song, &a, saved) == Error::INSUFFICIENT_RAM);
	CHECK_EQUAL(0, owner.getPresetMidiValue(1));
	CHECK(b.paramManager.getMIDIParamCollection()->params.getParamFromCC(2) == nullptr);

	CHECK(output.captureSavedPreset(&song, &a, saved) == Error::NONE);
	CHECK_EQUAL(5, owner.getPresetMidiValue(1));
	CHECK(b.paramManager.getMIDIParamCollection()->params.getParamFromCC(2) != nullptr);
}
// Undoing an action which cleared routes and added others in a full clip frees the added routes' slots before
// restoring the cleared ones, so neither undo nor redo runs out of room.
TEST(TrackLinkTests, UndoingAnActionWhichSwappedRoutesInAFullClip) {
	LinkedWorld world;
	const int32_t second = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	const int32_t added = routeId(PatchSource::ENVELOPE_1, params::LOCAL_HPF_FREQ);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	CHECK(world.setLinked(second, kStrength) == Error::NONE);
	world.fill(world.a);
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK(world.setLinked(added, kStrength) == Error::NONE);
	CHECK(world.setLinked(second, 0) == Error::NONE);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);

	LinkedWorld::undo();
	CHECK(actionLogger.firstAction[AFTER] != nullptr);
	CHECK_EQUAL(kStrength, world.linkedValue(second));
	CHECK_EQUAL(0, world.linkedValue(added));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, second));
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, added));
	LinkedWorld::redo();
	CHECK(actionLogger.firstAction[BEFORE] != nullptr);
	CHECK_EQUAL(kStrength, world.linkedValue(added));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, added));
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, second));
}

// A route which kept a local offset through a linked clear follows the baseline slot undo reclaims for it.
TEST(TrackLinkTests, UndoingALinkedClearRebindsARouteWhichKeptItsOffset) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->setValue(kStrength + (kStrength / 2));
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	// Zeroed baselines fill the table, so the next route takes the first zero slot: the cleared route's.
	for (int32_t p = params::LOCAL_OSC_A_VOLUME; world.sound.getPresetPatchCableValues().count < kMaxNumPatchCables;
	     ++p) {
		const int32_t id = routeId(PatchSource::ENVELOPE_1, p);
		CHECK(world.setLinked(id, kStrength) == Error::NONE);
		CHECK(world.setLinked(id, 0) == Error::NONE);
	}
	CHECK(world.setLinked(routeId(PatchSource::ENVELOPE_2, params::LOCAL_OSC_A_VOLUME), kStrength) == Error::NONE);
	LinkedWorld::undo();

	LinkedWorld::undo();
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK_EQUAL(kStrength + (kStrength / 2),
	            LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
}

// Undo without memory to note the routes for redo still deletes a route the edit created.
TEST(TrackLinkTests, UndoWithoutMemoryForANoteStillDeletesACreatedRoute) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);

	// Undo first reserves patching for the clip losing the route: its list, then its two tables.
	parameter_test::failAllocationAfter(1 + 2);
	LinkedWorld::undo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	LinkedWorld::redo();
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// Loading a MIDI clip leaves each CC at its clip value, not its curve's start, so the first value playback reaches
// differs and goes out: an external synth may still be at the clip value.
TEST(TrackLinkTests, AMidiCcLoadsAtItsClipValueSoItsFirstValueIsSent) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	InstrumentClip& clip = firmware.addClip(output);
	MIDIParam* cc = clip.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(74);
	if (cc == nullptr) {
		FAIL("No CC");
		return;
	}
	cc->clipValue.setValue(64 << 24);
	CHECK(cc->param.setNodeAtPos(0, 100 << 24, false) >= 0);
	CHECK(cc->param.setNodeAtPos(16, 110 << 24, false) >= 0);
	MemorySerializer written;
	cc->param.writeLayeredToFile(written);
	cc->param.deleteAutomationBasicForSetup();
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	MIDIParamCollection* ccs = clip.paramManager.getMIDIParamCollection();
	CHECK(ccs->readLayeredParam(cc->param, reader, 32) == Error::NONE);
	CHECK(cc->param.isAutomated());
	CHECK_EQUAL(64 << 24, cc->param.getCurrentValue());
	CHECK(cc->param.grabValueFromPos(0, 32));
	CHECK_EQUAL(100 << 24, cc->param.getCurrentValue());
	// Nothing has been sent since loading, so the first playback start sends every automated CC's value, even one
	// which hasn't changed, e.g. a first node equal to the clip value. A start which can't send, e.g. of a clip
	// whose output plays another, or a muted one, leaves them to the next. (Sending needs the MIDI instrument,
	// which the tests don't build.)
	CHECK(ccs->sendsEveryValueOnPlay());
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	{
		MIDIParamCollection::InactiveClipsSilent silent(true);
		ccs->setPlayPos(
		    0,
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &song, &owner, &clip, &clip.paramManager)
		        ->addParamCollectionSummary(clip.paramManager.getMIDIParamCollectionSummary()),
		    false);
	}
	CHECK(ccs->sendsEveryValueOnPlay());
	cc->param.deleteAutomationBasicForSetup();
}

// A MIDI preset save which can't give every clip lacking a CC the CC, without memory, gives it to none.
TEST(TrackLinkTests, AMidiPresetSaveWithoutMemoryForACcGivesItToNoClip) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	InstrumentClip& a = firmware.addClip(output);
	InstrumentClip& b = firmware.addClip(output);
	InstrumentClip& c = firmware.addClip(output);
	CHECK(a.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(74) != nullptr);
	CHECK(b.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(1) != nullptr);
	// Clip c's CCs fill the storage it has, so gaining another allocates.
	for (int32_t cc : {1, 10, 11, 12, 13, 14, 15, 16}) {
		CHECK(c.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(cc) != nullptr);
	}
	*owner.getPresetValueStorage(Kind::MIDI, 74) = 9;
	// Growing an array tries a smaller size when the first fails.
	parameter_test::failAllocationsAfter(0, 2);
	Error error = output.preparePresetParameter(&song, &owner, Kind::MIDI, 74, 100);
	parameter_test::resetAllocator();
	CHECK(error == Error::INSUFFICIENT_RAM);
	CHECK(b.paramManager.getMIDIParamCollection()->params.getParamFromCC(74) == nullptr);
	CHECK(c.paramManager.getMIDIParamCollection()->params.getParamFromCC(74) == nullptr);
}

// A MIDI preset save of several CCs makes room for all of them in every clip lacking them before creating any, so
// without memory for the last, a clip gains none.
TEST(TrackLinkTests, AMidiPresetSaveOfSeveralCcsWithoutMemoryGivesAClipNone) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	InstrumentClip& a = firmware.addClip(output);
	InstrumentClip& b = firmware.addClip(output);
	MIDIParamCollection* saved_ccs = a.paramManager.getMIDIParamCollection();
	MIDIParamCollection* other_ccs = b.paramManager.getMIDIParamCollection();
	for (int32_t cc : {74, 75}) {
		CHECK(saved_ccs->params.getOrCreateParamFromCC(cc) != nullptr);
	}
	// Clip b has room for one more CC, not two.
	for (int32_t cc : {1, 10, 11, 12, 13, 14, 15}) {
		CHECK(other_ccs->params.getOrCreateParamFromCC(cc) != nullptr);
	}
	PresetSaveValues saved;
	for (int32_t cc : {74, 75}) {
		PresetSaveValues::record(saved_ccs, cc, 1 << 29);
	}
	// Growing an array tries a smaller size when the first fails.
	parameter_test::failAllocationsAfter(0, 2);
	Error error = output.captureSavedPreset(&song, &a, saved);
	parameter_test::resetAllocator();
	CHECK(error == Error::INSUFFICIENT_RAM);
	CHECK(other_ccs->params.getParamFromCC(74) == nullptr);
	CHECK(other_ccs->params.getParamFromCC(75) == nullptr);
	CHECK_EQUAL(0, owner.getPresetMidiValue(74));
	CHECK_EQUAL(0, owner.getPresetMidiValue(75));
}

// A linked MIDI edit without memory for a clip's CC changes nothing, including the redo history.
TEST(TrackLinkTests, ALinkedMidiEditWithoutMemoryKeepsTheRedoHistory) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	output.setTrackLink(true);
	InstrumentClip& a = firmware.addClip(output);
	InstrumentClip& b = firmware.addClip(output);
	CHECK(a.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(1) != nullptr);
	// Clip b's CCs fill the storage it has, so gaining another allocates.
	for (int32_t cc : {1, 10, 11, 12, 13, 14, 15, 16}) {
		CHECK(b.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(cc) != nullptr);
	}
	CHECK(output.setPresetParameter(&song, &owner, Kind::MIDI, 1, 5) == Error::NONE);
	LinkedWorld::undo();
	CHECK_EQUAL(0, owner.getPresetMidiValue(1));

	parameter_test::failAllocationsAfter(0, 2);
	CHECK(output.setPresetParameter(&song, &owner, Kind::MIDI, 2, 7) == Error::INSUFFICIENT_RAM);
	CHECK_EQUAL(0, owner.getPresetMidiValue(2));
	CHECK(a.paramManager.getMIDIParamCollection()->params.getParamFromCC(2) == nullptr);
	CHECK(b.paramManager.getMIDIParamCollection()->params.getParamFromCC(2) == nullptr);
	LinkedWorld::redo();
	CHECK_EQUAL(5, owner.getPresetMidiValue(1));
}
// A full-loop edit of an automated route whose clip value is zero sets its automation over the whole loop, leaving its
// clip value as it was, and the route and the other routes with it. It set the clip value and deleted the automation,
// which left the route with no effect, so it was deleted.
TEST(TrackLinkTests, AFullLoopEditOfAnAutomatedRouteAutomatesItAndLeavesOtherRoutes) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.a.loopLength = 12;
	const int32_t velocity = routeId(PatchSource::VELOCITY, params::LOCAL_LPF_FREQ);
	world.addRoute(world.a, kRoute, 0);
	world.addRoute(world.a, velocity, kStrength);
	AutoParam* automated = LinkedWorld::cables(world.a.paramManager).getParam(kRoute);
	CHECK(automated->setNodeAtPos(0, kStrength, false) >= 0);
	CHECK(automated->setNodeAtPos(6, kStrength * 2, false) >= 0);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* lane = world.stack(memory, world.a, kRoute)->addAutoParam(automated);
	automated->setValueForRegion(0, 12, kStrength / 2, lane, ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK(automated->isAutomated());
	CHECK_EQUAL(kStrength / 2, automated->getValuePossiblyAtPos(0, lane));
	CHECK_EQUAL(kStrength / 2, automated->getValuePossiblyAtPos(6, lane));
	ClipParamValue* edited = LinkedWorld::cables(world.a.paramManager).getClipValueStorage(kRoute);
	CHECK(edited != nullptr);
	CHECK_EQUAL(0, edited != nullptr ? edited->getValue() : -1);
	ClipParamValue* other = LinkedWorld::cables(world.a.paramManager).getClipValueStorage(velocity);
	CHECK(other != nullptr);
	CHECK_EQUAL(kStrength, other != nullptr ? other->getValue() : 0);
}

// Creating a route rebuilds a clip's patching. Without memory for that, the clip keeps the patching it had and the
// linked edit fails, rather than one clip silently losing its modulation.
TEST(TrackLinkTests, ALinkedEditWithoutMemoryToPatchARouteKeepsEachClipsPatching) {
	const int32_t second = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_FREQ);
	for (size_t attempts = 0; attempts < 40; ++attempts) {
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		LinkedWorld::forgetUndo();
		parameter_test::failAllocationsAfter(attempts, 1);
		Error error = world.setLinked(second, kStrength);
		parameter_test::resetAllocator();
		for (InstrumentClip* clip : world.clips()) {
			CHECK(LinkedWorld::cables(clip->paramManager).doesParamHaveSomethingPatchedToIt(params::LOCAL_LPF_FREQ));
			CHECK(error != Error::NONE || LinkedWorld::hasRoute(clip->paramManager, second));
		}
	}
}

// A preset save gives clips lacking a saved route the polarity written to the file, even if an edit during the write
// changed the saved clip's route.
TEST(TrackLinkTests, SavingAPresetGivesACreatedRouteTheSavedPolarity) {
	LinkedWorld world;
	Polarity other = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR ? Polarity::UNIPOLAR
	                                                                                                : Polarity::BIPOLAR;
	world.addRoute(world.a, kRoute, kStrength);
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, other);

	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
	// As MIDI input during the write may: the route is deleted and recreated with its default polarity.
	world.deleteRoute(world.a, kRoute);
	world.addRoute(world.a, kRoute, kStrength);
	CHECK(other != LinkedWorld::polarity(world.a.paramManager, kRoute));

	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(other == LinkedWorld::polarity(world.b.paramManager, kRoute));
}

// Without Track Link, a route a clip creates, e.g. to show its automation lane, plays nothing until edited, as the
// clip without it did. With Track Link it follows the shared strength.
TEST(TrackLinkTests, ARouteAClipCreatesFollowsTheBaselineOnlyWithTrackLink) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	world.deleteRoute(world.c, kRoute);
	world.output.setTrackLink(false);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	CHECK(LinkedWorld::cables(world.b.paramManager)
	          .getAutoParamFromId(world.stack(memory, world.b, kRoute), true)
	          ->autoParam
	      != nullptr);
	CHECK_EQUAL(0, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());

	world.output.setTrackLink(true);
	CHECK(LinkedWorld::cables(world.c.paramManager)
	          .getAutoParamFromId(world.stack(memory, world.c, kRoute), true)
	          ->autoParam
	      != nullptr);
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.c.paramManager).getClipValueStorage(kRoute)->getValue());
}

// A control recalling a linked route's shared strength, as a learned MIDI knob sent its position does, creates
// the route in every clip lacking it at the full strength, whichever clip it's sent to.
TEST(TrackLinkTests, RecallingALinkedRouteRestoresItAtItsFullStrength) {
	constexpr int32_t fine = 0x00400000;
	for (bool from_lacking_clip : {false, true}) {
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, fine) == Error::NONE);
		world.deleteRoute(world.b, kRoute);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		CHECK(Output::recallLinkedRoute(world.stack(memory, from_lacking_clip ? world.b : world.a, kRoute))
		      == Error::NONE);
		CHECK_EQUAL(fine, world.linkedValue(kRoute));
		for (InstrumentClip* clip : world.clips()) {
			CHECK(LinkedWorld::hasRoute(clip->paramManager, kRoute));
			CHECK_EQUAL(fine, LinkedWorld::cables(clip->paramManager).getClipValueStorage(kRoute)->getValue());
		}
	}
}

namespace {
// Routes other than kRoute, to fill the baseline table.
int32_t otherRoute(int32_t i) {
	return routeId(i % 2 == 0 ? PatchSource::ENVELOPE_1 : PatchSource::ENVELOPE_2,
	               params::LOCAL_OSC_A_VOLUME + (i / 2));
}
} // namespace

// Undoing an action which swapped routes with every baseline slot in use frees the slot of a route the action
// added before restoring one it cleared.
TEST(TrackLinkTests, UndoingARouteSwapWithAFullBaselineTable) {
	LinkedWorld world;
	const int32_t cleared = otherRoute(0);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	for (int32_t i = 0; world.sound.getPresetPatchCableValues().count < kMaxNumPatchCables; ++i) {
		CHECK(world.setLinked(otherRoute(i), kStrength) == Error::NONE);
	}
	const int32_t added = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK(world.setLinked(added, kStrength) == Error::NONE);
	CHECK(world.setLinked(cleared, 0) == Error::NONE);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);

	LinkedWorld::undo();
	CHECK(actionLogger.firstAction[AFTER] != nullptr);
	CHECK_EQUAL(kStrength, world.linkedValue(cleared));
	CHECK_EQUAL(0, world.linkedValue(added));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, cleared));
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, added));
	LinkedWorld::redo();
	CHECK_EQUAL(kStrength, world.linkedValue(added));
	CHECK_EQUAL(0, world.linkedValue(cleared));
}

// Clearing a route with no baseline slot changes nothing, so it needs no slot, even with every one in use.
TEST(TrackLinkTests, ClearingARouteWithoutABaselineSlotNeedsNone) {
	LinkedWorld world;
	for (int32_t i = 0; world.sound.getPresetPatchCableValues().count < kMaxNumPatchCables; ++i) {
		CHECK(world.setLinked(otherRoute(i), kStrength) == Error::NONE);
	}
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
}

// A preset saving a CC the clip lacks, at the output's baseline, gives it to every clip lacking it.
TEST(TrackLinkTests, SavingAnInheritedMidiCCGivesItToClipsLackingIt) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	*owner.getPresetValueStorage(Kind::MIDI, 74) = 9;
	MIDIInstrument& output = owner;
	InstrumentClip& a = firmware.addClip(output);
	InstrumentClip& b = firmware.addClip(output);

	PresetSaveValues saved;
	PresetSaveValues::record(a.paramManager.getMIDIParamCollection(), 74, 9);
	CHECK(output.captureSavedPreset(&song, &a, saved) == Error::NONE);
	for (InstrumentClip* clip : {&a, &b}) {
		MIDIParam* cc = clip->paramManager.getMIDIParamCollection()->params.getParamFromCC(74);
		CHECK(cc != nullptr);
		CHECK_EQUAL(9, cc != nullptr ? cc->clipValue.getValue() : 0);
	}
}
// A preset saved while a parameter's automation plays, or after it played, saves the clip's value under the
// automation, which every clip following the baseline then takes, not wherever the curve was at the save.
TEST(TrackLinkTests, APresetSaveTakesAnAutomatedParametersClipValue) {
	LinkedWorld world;
	ParamSet& saved_params = *world.a.paramManager.getPatchedParamSet();
	constexpr int32_t clip_value = 1 << 26;
	constexpr int32_t curve_value = 1 << 29;
	saved_params.getClipValueStorage(params::LOCAL_LPF_FREQ)->setValue(clip_value);
	AutoParam& cutoff = saved_params.params[params::LOCAL_LPF_FREQ];
	CHECK(cutoff.setNodeAtPos(0, curve_value, false) >= 0);
	CHECK(cutoff.grabValueFromPos(0, 96));
	CHECK_EQUAL(curve_value, cutoff.getCurrentValue());

	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	saved_params.writeParamAsAttribute(writer, "lpfFrequency", params::LOCAL_LPF_FREQ, false, false, nullptr);
	CHECK_EQUAL(clip_value, saved.find(&saved_params, params::LOCAL_LPF_FREQ).value_or(0));
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(clip_value, world.sound.getPresetValue(Kind::PATCHED, params::LOCAL_LPF_FREQ));
	CHECK_EQUAL(clip_value,
	            world.b.paramManager.getPatchedParamSet()->getClipValueStorage(params::LOCAL_LPF_FREQ)->getValue());
	cutoff.deleteAutomationBasicForSetup();
}

// The same for a route: a preset save takes its strength under its automation.
TEST(TrackLinkTests, APresetSaveTakesAnAutomatedRoutesClipStrength) {
	LinkedWorld world;
	world.addRoute(world.a, kRoute, kStrength);
	AutoParam& strength = LinkedWorld::cable(world.a.paramManager, kRoute).param;
	CHECK(strength.setNodeAtPos(0, kStrength * 2, false) >= 0);
	CHECK(strength.grabValueFromPos(0, 96));
	CHECK_EQUAL(kStrength * 2, strength.getCurrentValue());

	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
	CHECK_EQUAL(kStrength, saved.find(&LinkedWorld::cables(world.a.paramManager), kRoute).value_or(0));
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	strength.deleteAutomationBasicForSetup();
}

// The same for a MIDI CC: a preset save takes its clip value under its automation.
TEST(TrackLinkTests, AMidiPresetSaveTakesAnAutomatedCcsClipValue) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	InstrumentClip& a = firmware.addClip(output);
	InstrumentClip& b = firmware.addClip(output);
	constexpr int32_t clip_value = 1 << 26;
	constexpr int32_t curve_value = 1 << 29;
	MIDIParam* cc = a.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(74);
	CHECK(cc != nullptr);
	if (cc == nullptr) {
		return;
	}
	cc->clipValue.setValue(clip_value);
	CHECK(cc->param.setNodeAtPos(0, curve_value, false) >= 0);
	CHECK(cc->param.grabValueFromPos(0, 96));
	CHECK_EQUAL(curve_value, cc->param.getCurrentValue());

	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	output.writeDataToFile(writer, &a, &song);
	CHECK_EQUAL(clip_value, saved.find(a.paramManager.getMIDIParamCollection(), 74).value_or(0));
	CHECK(output.captureSavedPreset(&song, &a, saved) == Error::NONE);
	CHECK_EQUAL(clip_value, owner.getPresetMidiValue(74));
	MIDIParam* other = b.paramManager.getMIDIParamCollection()->params.getParamFromCC(74);
	CHECK_EQUAL(clip_value, other != nullptr ? other->clipValue.getValue() : 0);
	cc->param.deleteAutomationBasicForSetup();
}

// Deleting the instruments a song swap won't play (Song::deleteSoundsWhichWontSound()) also deletes their backed-up
// parameters, as deleting any output does (Song::deleteOutput()). A backup left behind stays bound to the deleted
// instrument's baselines, which it would read, freed, the next time it was bound.
TEST(TrackLinkTests, DeletingHibernatingInstrumentsDeletesTheirBackups) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	ParamManagerForTimeline params;
	auto& synth = *static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	synth.setupAsBlankSynth(&params);
	// An instrument without a clip keeps its parameters in a backup, without a clip.
	auto* owner = static_cast<ModControllableAudio*>(&synth);
	song.backUpParamManager(owner, nullptr, &params, true);
	CHECK(song.getBackedUpParamManagerPreferablyWithClip(owner, nullptr) != nullptr);
	song.addOutput(&synth);
	song.moveInstrumentToHibernationList(&synth);

	song.deleteSoundsWhichWontSound();
	CHECK(song.firstHibernatingInstrument == nullptr);
	// Only the addresses are compared: the instrument is freed.
	for (int32_t i = 0; i < song.backedUpParamManagers.getNumElements(); ++i) {
		auto* backup = static_cast<BackedUpParamManager*>(song.backedUpParamManagers.getElementAddress(i));
		CHECK(backup->modControllable != owner);
	}
}

// Resetting a clip's values recreates a route it lacks at the shared strength; undo deletes it and redo recreates it
// at that strength again.
TEST(TrackLinkTests, RedoingAResetRecreatesARouteAtItsBaseline) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	LinkedWorld::forgetUndo();
	world.output.setTrackLink(false);

	actionLogger.closeAction(ActionType::MISC);
	Action* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	if (action == nullptr) {
		FAIL("No action for the reset");
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
	                                                             &world.b.paramManager);
	CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, false) == Error::NONE);
	CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, true) == Error::NONE);
	actionLogger.closeAction(ActionType::MISC);
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());

	LinkedWorld::undo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	LinkedWorld::redo();
	ClipParamValue* recreated = LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute);
	CHECK(recreated != nullptr);
	CHECK_EQUAL(kStrength, recreated != nullptr ? recreated->getValue() : 0);
}
// Resetting a sound's values to baselines it has no memory to hold fails, changing nothing, rather than resetting each
// value to the zero an unheld baseline reads as.
TEST(TrackLinkTests, ResettingWithoutMemoryForTheBaselinesChangesNothing) {
	LinkedWorld world;
	SoundInstrument& sound = world.addSynth();
	auto& clip = world.addLooseClip();
	clip.output = &sound;
	CHECK(clip.paramManager.setupWithPatching() == Error::NONE);
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	ClipParamValue* volume = clip.paramManager.getPatchedParamSet()->getClipValueStorage(p);
	volume->setValue(1 << 29);
	Action* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	if (action == nullptr) {
		FAIL("No action for the reset");
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &sound, &clip, &clip.paramManager);
	for (bool apply : {false, true}) {
		parameter_test::failAllocationAfter(0);
		CHECK(clip.paramManager.resetValuesToPreset(stack, *action, apply) == Error::INSUFFICIENT_RAM);
		parameter_test::resetAllocator();
	}
	actionLogger.closeAction(ActionType::MISC);
	CHECK_EQUAL(1 << 29, volume->getValue());
}

// Baselines taken after a bind failed for memory, e.g. setting up a new song, may be values edited since. Resetting
// to them would keep the edits, so the reset is refused instead.
TEST(TrackLinkTests, ResettingToBaselinesTakenLateIsRefused) {
	LinkedWorld world;
	SoundInstrument& owner = world.addSynth();
	auto& clip = world.addLooseClip();
	clip.output = &owner;
	CHECK(clip.paramManager.setupUnpatched() == Error::NONE);
	constexpr int32_t p = params::UNPATCHED_VOLUME;
	ClipParamValue* volume = clip.paramManager.getUnpatchedParamSet()->getClipValueStorage(p);
	volume->setValue(111);
	parameter_test::failAllocationAfter(0);
	CHECK_FALSE(owner.bindPresetValues(&clip.paramManager));
	parameter_test::resetAllocator();
	volume->setValue(222);

	Action* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	if (action == nullptr) {
		FAIL("No action for the reset");
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &owner, &clip, &clip.paramManager);
	CHECK(clip.paramManager.resetValuesToPreset(stack, *action, false) == Error::INSUFFICIENT_RAM);
	actionLogger.closeAction(ActionType::MISC);
	CHECK_EQUAL(222, volume->getValue());
}

// A clone of an output, e.g. one an audio overdub creates, takes the other's baselines with whether they may be late,
// and marks them late when it can't hold them.
TEST(TrackLinkTests, ACloneTakesWhetherItsBaselinesMayBeLate) {
	FirmwareSong firmware;
	SoundDrum owner;
	auto& clip = firmware.addLooseClip();
	CHECK(clip.paramManager.setupUnpatched() == Error::NONE);
	parameter_test::failAllocationAfter(0);
	CHECK_FALSE(owner.bindPresetValues(&clip.paramManager));
	parameter_test::resetAllocator();
	CHECK(owner.bindPresetValues(&clip.paramManager));
	CHECK(owner.presetValuesMayBeLate());
	SoundDrum clone;
	clone.clonePresetsFrom(owner);
	CHECK(clone.presetValuesMayBeLate());

	SoundDrum timely;
	auto& bound = firmware.addLooseClip();
	CHECK(bound.paramManager.setupUnpatched() == Error::NONE);
	CHECK(timely.bindPresetValues(&bound.paramManager));
	CHECK_FALSE(timely.presetValuesMayBeLate());
	SoundDrum unheld;
	parameter_test::failAllocationAfter(0);
	unheld.clonePresetsFrom(timely);
	parameter_test::resetAllocator();
	CHECK(unheld.presetValuesMayBeLate());
	SoundDrum held;
	held.clonePresetsFrom(timely);
	CHECK_FALSE(held.presetValuesMayBeLate());
}

// A linked edit after a bind failed for memory binds the clips first, capturing the baseline it replaces from their
// value, so undo restores that, not the zero an unbound baseline reads.
TEST(TrackLinkTests, UndoingALinkedEditAfterAFailedBindRestoresTheClipValue) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	SoundInstrument& owner = firmware.addSynth();
	SoundInstrument& output = owner;
	output.setTrackLink(true);
	auto& clip = firmware.addLooseClip();
	clip.output = &output;
	CHECK(clip.paramManager.setupWithPatching() == Error::NONE);
	CHECK(song.sessionClips.insertClipAtIndex(&clip, 0) == Error::NONE);
	currentSong = &song;
	constexpr int32_t p = params::LOCAL_LPF_FREQ;
	ClipParamValue* cutoff = clip.paramManager.getPatchedParamSet()->getClipValueStorage(p);
	cutoff->setValue(100);
	parameter_test::failAllocationAfter(0);
	CHECK_FALSE(owner.bindPresetValues(&clip.paramManager));
	parameter_test::resetAllocator();
	actionLogger.deleteAllLogs();

	CHECK(output.setPresetParameter(&song, &owner, Kind::PATCHED, p, 200) == Error::NONE);
	CHECK_EQUAL(200, owner.getPresetValue(Kind::PATCHED, p));
	CHECK_EQUAL(200, cutoff->getValue());
	CHECK(actionLogger.revert(BEFORE, false, false));
	CHECK_EQUAL(100, owner.getPresetValue(Kind::PATCHED, p));
	CHECK_EQUAL(100, cutoff->getValue());
	actionLogger.deleteAllLogs();
	song.sessionClips.deleteAtIndex(0);
	currentSong = nullptr;
}

// A preset save sets every baseline to a value saved, so the baselines are no longer late and Reset works again.
TEST(TrackLinkTests, APresetSaveAllowsResettingToBaselinesTakenLate) {
	LinkedWorld world;
	SoundInstrument& owner = world.addSynth();
	SoundInstrument& output = owner;
	auto& clip = world.addLooseClip();
	clip.output = &output;
	CHECK(clip.paramManager.setupWithPatching() == Error::NONE);
	CHECK(world.song.sessionClips.insertClipAtIndex(&clip, 0) == Error::NONE);
	ClipParamValue* cutoff = clip.paramManager.getPatchedParamSet()->getClipValueStorage(params::LOCAL_LPF_FREQ);
	parameter_test::failAllocationAfter(0);
	CHECK_FALSE(owner.bindPresetValues(&clip.paramManager));
	parameter_test::resetAllocator();
	CHECK(owner.presetValuesMayBeLate());

	cutoff->setValue(111);
	PresetSaveValues saved;
	for (auto* summary = clip.paramManager.summaries; summary != clip.paramManager.paramCollectionsEnd(); ++summary) {
		auto* collection = summary->paramCollection;
		if (collection->getParamKind() == Kind::PATCHED || collection->getParamKind() == Kind::UNPATCHED_SOUND) {
			for (int32_t i = 0; i < static_cast<ParamSet*>(collection)->getNumParams(); ++i) {
				PresetSaveValues::record(collection, i, collection->getClipValueStorage(i)->getValue());
			}
		}
	}
	CHECK(output.captureSavedPreset(&world.song, &clip, saved) == Error::NONE);
	CHECK_FALSE(owner.presetValuesMayBeLate());
	cutoff->setValue(222);

	Action* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	if (action == nullptr) {
		FAIL("No action for the reset");
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &owner, &clip, &clip.paramManager);
	CHECK(clip.paramManager.resetValuesToPreset(stack, *action, false) == Error::NONE);
	CHECK(clip.paramManager.resetValuesToPreset(stack, *action, true) == Error::NONE);
	actionLogger.closeAction(ActionType::MISC);
	CHECK_EQUAL(111, cutoff->getValue());
	world.song.sessionClips.deleteAtIndex(0);
}

// Undoing a reset which recreated a route deletes it again or, without memory to rebuild the clip's patching, fails
// and says so: never succeeds leaving the route at its full strength.
TEST(TrackLinkTests, UndoingAResetWithoutMemoryRemovesTheRouteOrFails) {
	for (size_t attempts = 0; attempts < 40; ++attempts) {
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		world.deleteRoute(world.b, kRoute);
		LinkedWorld::forgetUndo();
		world.output.setTrackLink(false);
		Action* action =
		    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
		if (action == nullptr) {
			FAIL("No action for the reset");
			return;
		}
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
		                                                             &world.b.paramManager);
		CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, false) == Error::NONE);
		CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, true) == Error::NONE);
		actionLogger.closeAction(ActionType::MISC);
		CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));

		firmware_host::shownError() = Error::NONE;
		parameter_test::failAllocationsAfter(attempts, 1);
		bool reverted = actionLogger.revert(BEFORE, false, false);
		parameter_test::resetAllocator();
		bool undone = reverted && firmware_host::shownError() == Error::NONE;
		CHECK(!undone || !LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	}
}
// Undoing a reset which deleted a clip's own route, with no shared strength, restores it, or without memory to rebuild
// the clip's patching fails and says so: never succeeds leaving the route gone.
TEST(TrackLinkTests, UndoingAResetWithoutMemoryRestoresADeletedRouteOrFails) {
	for (size_t attempts = 0; attempts < 40; ++attempts) {
		LinkedWorld world;
		world.output.setTrackLink(false);
		world.addRoute(world.b, kRoute, kStrength);
		LinkedWorld::forgetUndo();
		Action* action =
		    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
		if (action == nullptr) {
			FAIL("No action for the reset");
			return;
		}
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
		                                                             &world.b.paramManager);
		CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, false) == Error::NONE);
		CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, true) == Error::NONE);
		actionLogger.closeAction(ActionType::MISC);
		CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));

		firmware_host::shownError() = Error::NONE;
		parameter_test::failAllocationsAfter(attempts, 1);
		bool reverted = actionLogger.revert(BEFORE, false, false);
		parameter_test::resetAllocator();
		bool undone = reverted && firmware_host::shownError() == Error::NONE;
		ClipParamValue* restored = LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute);
		CHECK(!undone || restored != nullptr);
		CHECK(!undone || (restored != nullptr && restored->getValue() == kStrength));
	}
}
// Undoing a reset which deleted a clip's own route needs a free cable slot to restore it, which, e.g., a preset save
// may have filled since. Without one the undo is refused, showing too many patch cables, and keeping the history,
// rather than succeeding without the route.
TEST(TrackLinkTests, UndoingAResetWithoutASlotForADeletedRouteIsRefused) {
	LinkedWorld world;
	for (int32_t i = 0; i < kMaxNumPatchCables - 1; ++i) {
		CHECK(world.setLinked(otherRoute(i), kStrength) == Error::NONE);
	}
	world.output.setTrackLink(false);
	world.addRoute(world.a, kRoute, kStrength);
	const int32_t lost = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	world.addRoute(world.b, lost, kStrength);
	LinkedWorld::forgetUndo();
	Action* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	if (action == nullptr) {
		FAIL("No action for the reset");
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
	                                                             &world.b.paramManager);
	CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, false) == Error::NONE);
	CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, true) == Error::NONE);
	actionLogger.closeAction(ActionType::MISC);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, lost));
	Action* reset = actionLogger.firstAction[BEFORE];

	// Saving clip a's preset gives every clip its route, filling the slot the reset freed in clip b.
	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(kMaxNumPatchCables, LinkedWorld::cables(world.b.paramManager).numPatchCables);

	firmware_host::shownError() = Error::NONE;
	CHECK_FALSE(actionLogger.revert(BEFORE, false, false));
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	CHECK(actionLogger.firstAction[BEFORE] == reset);
	CHECK(actionLogger.firstAction[AFTER] == nullptr);
}
namespace {
// Resets a clip's values, as Reset Param Values does, in an action of its own, which it returns.
Action* resetClip(LinkedWorld& world, InstrumentClip& clip) {
	actionLogger.closeAction(ActionType::MISC);
	Action* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	CHECK(action != nullptr);
	if (action == nullptr) {
		return nullptr;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &clip,
	                                                             &clip.paramManager);
	CHECK(clip.paramManager.resetValuesToPreset(stack, *action, false) == Error::NONE);
	CHECK(clip.paramManager.resetValuesToPreset(stack, *action, true) == Error::NONE);
	actionLogger.closeAction(ActionType::MISC);
	return action;
}
} // namespace

// A reset of a full clip which exchanges its own route for a shared one it lacked can be undone and redone: undo
// deletes the shared route first, freeing the slot the clip's route returns to, and redo deletes the clip's route
// again, by restoring its snapshot, before recreating the shared one.
TEST(TrackLinkTests, UndoingAResetWhichExchangedRoutesInAFullClip) {
	LinkedWorld world;
	for (int32_t i = 0; i < kMaxNumPatchCables - 1; ++i) {
		CHECK(world.setLinked(otherRoute(i), kStrength) == Error::NONE);
	}
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.output.setTrackLink(false);
	world.deleteRoute(world.b, kRoute);
	const int32_t own = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	world.addRoute(world.b, own, kStrength);
	LinkedWorld::forgetUndo();
	resetClip(world, world.b);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, own));
	CHECK_EQUAL(kMaxNumPatchCables, LinkedWorld::cables(world.b.paramManager).numPatchCables);

	LinkedWorld::undo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, own));

	LinkedWorld::redo();
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, own));
	CHECK_EQUAL(kMaxNumPatchCables, LinkedWorld::cables(world.b.paramManager).numPatchCables);
}

// Redoing a reset which deleted a clip's own route restores the route's empty snapshot, which deletes it again, or
// without memory to rebuild the clip's patching fails and says so: never succeeds leaving the route in place.
TEST(TrackLinkTests, RedoingAResetWithoutMemoryDeletesTheRouteOrFails) {
	for (size_t attempts = 0; attempts < 40; ++attempts) {
		LinkedWorld world;
		world.output.setTrackLink(false);
		world.addRoute(world.b, kRoute, kStrength);
		LinkedWorld::forgetUndo();
		resetClip(world, world.b);
		CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
		LinkedWorld::undo();
		CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));

		firmware_host::shownError() = Error::NONE;
		parameter_test::failAllocationsAfter(attempts, 1);
		bool reverted = actionLogger.revert(AFTER, false, false);
		parameter_test::resetAllocator();
		bool redone = reverted && firmware_host::shownError() == Error::NONE;
		CHECK(!redone || !LinkedWorld::hasRoute(world.b.paramManager, kRoute));
		CHECK(redone || LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	}
}

// Redoing a reset which recreated a route needs a free cable slot for it, which, e.g., a preset save may have filled
// since. Without one the redo is refused, showing too many patch cables, and keeping it and the earlier history.
TEST(TrackLinkTests, RedoingAResetWithoutASlotForTheRouteIsRefused) {
	LinkedWorld world;
	for (int32_t i = 0; i < kMaxNumPatchCables - 1; ++i) {
		CHECK(world.setLinked(otherRoute(i), kStrength) == Error::NONE);
	}
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.output.setTrackLink(false);
	world.deleteRoute(world.b, kRoute);
	world.deleteRoute(world.a, kRoute);
	const int32_t own = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	world.addRoute(world.a, own, kStrength);
	actionLogger.closeAction(ActionType::MISC);
	Action* earlier = actionLogger.firstAction[BEFORE];
	CHECK(earlier != nullptr);
	Action* reset = resetClip(world, world.b);
	LinkedWorld::undo();
	CHECK(actionLogger.firstAction[AFTER] == reset);

	// Saving clip a's preset gives clip b its route, filling the slot the reset's route had.
	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(kMaxNumPatchCables, LinkedWorld::cables(world.b.paramManager).numPatchCables);

	firmware_host::shownError() = Error::NONE;
	CHECK_FALSE(actionLogger.revert(AFTER, false, false));
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	CHECK(actionLogger.firstAction[AFTER] == reset);
	CHECK(actionLogger.firstAction[BEFORE] == earlier);
}

// A sound template adds its routes through linked edits, after deleting the edited clip's cables. They're checked
// together before it changes anything: a clip with room for one of them but not both stops the template, rather than
// the edited clip losing its cables without getting the new ones. The edited clip, emptied first, needs no room.
TEST(TrackLinkTests, TemplateRoutesMustAllFitInEveryLinkedClip) {
	LinkedWorld world;
	const std::array<int32_t, 2> ids{routeId(PatchSource::AFTERTOUCH, params::LOCAL_VOLUME),
	                                 routeId(PatchSource::Y, params::LOCAL_LPF_FREQ)};
	world.fill(world.a);
	world.fill(world.b);
	world.deleteRoute(world.b, routeId(static_cast<PatchSource>(0), params::LOCAL_OSC_A_VOLUME));
	for (int32_t id : ids) {
		CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, id));
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	PatchCableSet* emptied = &LinkedWorld::cables(world.a.paramManager);
	{
		PatchingReservation reservation;
		CHECK(Output::linkedRoutesFit(stack, std::span(ids).first(1), emptied, reservation) == Error::NONE);
	}
	{
		PatchingReservation reservation;
		CHECK(Output::linkedRoutesFit(stack, ids, emptied, reservation) == Error::TOO_MANY_PATCH_CABLES);
	}
	world.output.setTrackLink(false);
	PatchingReservation reservation;
	CHECK(Output::linkedRoutesFit(stack, ids, emptied, reservation) == Error::NONE);
}
// A template's routes need slots in the sound's table of shared strengths too, which deleting the edited clip's cables
// doesn't free: without one for each, the template stops before changing anything.
TEST(TrackLinkTests, TemplateRoutesMustAllHaveSharedStrengthSlots) {
	LinkedWorld world;
	const std::array<int32_t, 2> ids{routeId(PatchSource::AFTERTOUCH, params::LOCAL_VOLUME),
	                                 routeId(PatchSource::Y, params::LOCAL_LPF_FREQ)};
	std::vector<int32_t*> baselines;
	for (int32_t p = params::LOCAL_OSC_A_VOLUME; std::ssize(baselines) < kMaxNumPatchCables - 1; ++p) {
		int32_t* baseline = world.sound.getPresetValueStorage(Kind::PATCH_CABLE, routeId(PatchSource::VELOCITY, p));
		CHECK(baseline != nullptr);
		if (baseline == nullptr) {
			return;
		}
		*baseline = kStrength;
		baselines.push_back(baseline);
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	PatchCableSet* emptied = &LinkedWorld::cables(world.a.paramManager);
	{
		PatchingReservation reservation;
		CHECK(Output::linkedRoutesFit(stack, std::span(ids).first(1), emptied, reservation) == Error::NONE);
	}
	{
		PatchingReservation reservation;
		CHECK(Output::linkedRoutesFit(stack, ids, emptied, reservation) == Error::TOO_MANY_PATCH_CABLES);
	}
	*baselines.front() = 0;
	PatchingReservation reservation;
	CHECK(Output::linkedRoutesFit(stack, ids, emptied, reservation) == Error::NONE);
}

namespace {
// A route's lane, as the automation editor and live recording edit it.
ModelStackWithAutoParam* routeLane(std::array<char, MODEL_STACK_MAX_SIZE>& memory, LinkedWorld& world,
                                   InstrumentClip& clip, int32_t id) {
	auto* stack = world.stack(memory, clip, id);
	return stack->addAutoParam(LinkedWorld::cables(clip.paramManager).getParam(id));
}
// A fixed parameter's lane.
ModelStackWithAutoParam* patchedLane(std::array<char, MODEL_STACK_MAX_SIZE>& memory, LinkedWorld& world,
                                     InstrumentClip& clip, int32_t p) {
	auto* patched = clip.paramManager.getPatchedParamSet();
	return setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &clip,
	                                                      &clip.paramManager)
	    ->addParamCollectionAndId(patched, clip.paramManager.getPatchedParamSetSummary(), p)
	    ->addAutoParam(&patched->params[p]);
}
} // namespace

namespace {
// A MIDI cable which sends nothing. Delivering input needs only the cable's identity and its ports.
class SilentCable final : public MIDICable {
public:
	void writeToFlash(uint8_t* /*memory*/) override {}
	char const* getDisplayName() override { return "test"; }
	void sendMessage(MIDIMessage /*message*/) override {}
	void sendSysex(const uint8_t* /*data*/, int32_t /*len*/) override {}
	[[nodiscard]] size_t sendBufferSpace() const override { return 0; }
	void writeReferenceAttributesToFile(Serializer& /*writer*/) override {}
};

// A CC and a pitch bend as the MIDI engine hands them to the firmware: PlaybackHandler::midiCCReceived() and
// pitchBendReceived() (playback/parameter_input.cpp), the learned commands (playback/learned_commands.cpp), the
// learned-knob handlers (mod_controllable_audio_midi.cpp) and MIDI Follow. Input which waits for a song's write
// comes back through the firmware's replayParameterInput().
void deliverCC(MIDICable& cable, uint8_t cc, uint8_t value, uint8_t channel = 0) {
	bool thru = false;
	playbackHandler.midiCCReceived(cable, channel, cc, value, &thru);
}
void deliverPitchBend(MIDICable& cable, uint8_t lsb, uint8_t msb, uint8_t channel = 0) {
	bool thru = false;
	playbackHandler.pitchBendReceived(cable, channel, lsb, msb, &thru);
}

// A synth's MIDI-learned knobs, learned and handled by the firmware. As in the firmware, a knob edits the
// parameter of the output's active clip, and a controller's CC is a position unless the knob is relative.
class LearnedKnobs {
public:
	// The synth offers a CC and pitch bend to its own sound's learned knobs (SoundInstrument).
	LearnedKnobs(Song& song, SoundInstrument& synth, InstrumentClip& clip)
	    : song_(song), output_(synth), sound_(synth) {
		makeActive(song, synth, &clip);
		midiEngine.midiTakeover = MIDITakeoverMode::JUMP;
	}
	explicit LearnedKnobs(LinkedWorld& world) : LearnedKnobs(world.song, world.output, world.a) {}
	~LearnedKnobs() {
		makeActive(song_, output_, nullptr);
		sound_.midi_knobs.clear();
	}
	LearnedKnobs(const LearnedKnobs&) = delete;
	LearnedKnobs& operator=(const LearnedKnobs&) = delete;
	LearnedKnobs(LearnedKnobs&&) = delete;
	LearnedKnobs& operator=(LearnedKnobs&&) = delete;

	// Learns cc to a patch route's strength.
	void learnRoute(uint8_t cc, int32_t route, bool relative = false) {
		ParamDescriptor descriptor;
		descriptor.data = static_cast<uint32_t>(route);
		learn(cc, descriptor, relative);
	}
	// Learns cc to a parameter: a patched one, or an unpatched one as params::UNPATCHED_START + its id.
	void learnParam(uint8_t cc, int32_t param, bool relative = false, uint8_t channel = 0) {
		ParamDescriptor descriptor;
		descriptor.setToHaveParamOnly(param);
		learn(cc, descriptor, relative, channel);
	}
	// Learns pitch bend to a parameter, which the firmware keeps as a knob of "CC" 128.
	void learnBend(int32_t param) {
		ParamDescriptor descriptor;
		descriptor.setToHaveParamOnly(param);
		CHECK(sound_.learnKnob(&cable_, descriptor, kBend, 0, 0, &song_));
	}
	void send(uint8_t cc, uint8_t value, uint8_t channel = 0) { deliverCC(cable_, cc, value, channel); }
	void bend(uint8_t lsb, uint8_t msb) { deliverPitchBend(cable_, lsb, msb); }
	// The parameter value a pitch bend sets.
	static int32_t bent(uint8_t lsb, uint8_t msb) {
		return static_cast<int32_t>((((static_cast<uint32_t>(msb) << 7) | lsb) << 18) - 2147483648U);
	}
	static constexpr uint8_t kBend = 128;
	// The clip the knobs edit from here on, as launching another of the output's clips makes it.
	void edits(InstrumentClip& clip) { makeActive(song_, output_, &clip); }
	// The CC value an absolute controller sends at a knob position.
	static uint8_t at(int32_t position) { return static_cast<uint8_t>(position >= 64 ? 127 : position + 64); }
	// The controller's cable, for a knob another synth learns to the same CC, or a command.
	SilentCable& cable() { return cable_; }

private:
	void learn(uint8_t cc, ParamDescriptor descriptor, bool relative, uint8_t channel = 0) {
		CHECK(sound_.learnKnob(&cable_, descriptor, cc, 0, channel, &song_));
		// The firmware guesses a new knob is relative until a CC says otherwise. The tests' controllers are known.
		sound_.midi_knobs.back().relative = relative;
	}
	SilentCable cable_;
	Song& song_;
	Output& output_;
	Sound& sound_;
};

// The firmware records while playback runs with RECORD on, into an armed clip which is playing.
std::optional<firmware_host::Playing> recording_playback;
void startRecording() {
	recording_playback.emplace(*currentSong);
	playbackHandler.recording = RecordingMode::NORMAL;
	playbackHandler.ticksLeftInCountIn = 0;
}
void stopRecording() {
	playbackHandler.recording = RecordingMode::OFF;
	recording_playback.reset();
}

// The knob position of a strength on the fixture's route.
int32_t strengthPosition(LinkedWorld& world, int32_t strength) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = world.stack(memory, world.a, kRoute)->addAutoParam(nullptr);
	return lane->paramCollection->paramValueToKnobPos(strength, lane);
}
} // namespace

// Zero written over the whole loop of an unautomated route automates it at zero, leaving its clip value as it was, so
// the route stays. It set the clip value to zero, which left the route with no effect, so it was deleted.
TEST(TrackLinkTests, WritingZeroOverTheWholeLoopAutomatesTheRoute) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.a.loopLength = 12;
	const int32_t velocity = routeId(PatchSource::VELOCITY, params::LOCAL_LPF_FREQ);
	world.addRoute(world.a, kRoute, kStrength);
	world.addRoute(world.a, velocity, kStrength);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = routeLane(memory, world, world.a, kRoute);
	CHECK(ParamCollection::setRegionValue(lane, 0, 12, 0));
	CHECK(lane->autoParam != nullptr);
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK(lane->autoParam->isAutomated());
	CHECK_EQUAL(0, lane->autoParam->getValuePossiblyAtPos(6, lane));
	ClipParamValue* edited = LinkedWorld::cables(world.a.paramManager).getClipValueStorage(kRoute);
	CHECK(edited != nullptr);
	CHECK_EQUAL(kStrength, edited != nullptr ? edited->getValue() : 0);
	ClipParamValue* other = LinkedWorld::cables(world.a.paramManager).getClipValueStorage(velocity);
	CHECK(other != nullptr);
	CHECK_EQUAL(kStrength, other != nullptr ? other->getValue() : 0);
}

// Recording live into a loop shorter than the recorder's clearing window replaces its automation. The value goes in
// place before the deletion is notified, so a route left without effect can't move another cable under it.
TEST(TrackLinkTests, RecordingIntoAShortLoopLeavesOtherRoutes) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.a.loopLength = 3;
	world.a.armedForRecording = true;
	const int32_t velocity = routeId(PatchSource::VELOCITY, params::LOCAL_LPF_FREQ);
	world.addRoute(world.a, kRoute, 0);
	world.addRoute(world.a, velocity, kStrength);
	AutoParam* automated = LinkedWorld::cables(world.a.paramManager).getParam(kRoute);
	CHECK(automated->setNodeAtPos(0, kStrength, false) >= 0);
	CHECK(automated->setNodeAtPos(1, kStrength * 2, false) >= 0);

	std::optional<firmware_host::Playing> playing;
	playing.emplace(world.song, 1000);
	playbackHandler.recording = RecordingMode::NORMAL;
	playbackHandler.ticksLeftInCountIn = 0;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	automated->setValueForLiveInput(kStrength / 2, routeLane(memory, world, world.a, kRoute), 0);
	playing.reset();
	playbackHandler.recording = RecordingMode::OFF;

	ClipParamValue* recorded = LinkedWorld::cables(world.a.paramManager).getClipValueStorage(kRoute);
	CHECK(recorded != nullptr);
	CHECK_EQUAL(kStrength / 2, recorded != nullptr ? recorded->getValue() : 0);
	ClipParamValue* other = LinkedWorld::cables(world.a.paramManager).getClipValueStorage(velocity);
	CHECK(other != nullptr);
	CHECK_EQUAL(kStrength, other != nullptr ? other->getValue() : 0);
}

// A curve past a parameter's range, e.g. a sweep reaching the maximum after its clip value was raised, keeps its shape
// through copy and paste into a clip with the same clip value.
TEST(TrackLinkTests, PastingACurvePastTheRangeKeepsItsShape) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	// The synth's volume, which a new synth starts at zero (Sound::initParams()).
	constexpr int32_t p = params::LOCAL_VOLUME;
	constexpr int32_t high = INT32_MAX - (1 << 28);
	std::array<char, MODEL_STACK_MAX_SIZE> source_memory{};
	std::array<char, MODEL_STACK_MAX_SIZE> dest_memory{};
	auto* source = patchedLane(source_memory, world, world.a, p);
	auto* dest = patchedLane(dest_memory, world, world.b, p);
	// A sweep from 2^29 above the clip value to 2^29 below it. Raising the clip value moves it past the maximum.
	CHECK(source->autoParam->setNodeAtPos(0, 1 << 29, false) >= 0);
	CHECK(source->autoParam->setNodeAtPos(16, -(1 << 29), true) >= 0);
	world.a.paramManager.getPatchedParamSet()->getClipValueStorage(p)->setValue(high);
	world.b.paramManager.getPatchedParamSet()->getClipValueStorage(p)->setValue(high);

	CopiedParamAutomation clipboard;
	source->autoParam->copy(0, 32, &clipboard, false, source);
	dest->autoParam->paste(0, 32, 1.0F, dest, &clipboard, false);
	delugeDealloc(clipboard.nodes);
	for (int32_t pos : {0, 4, 8, 12}) {
		CHECK_EQUAL(source->autoParam->getValueAtPos(pos, 32), dest->autoParam->getValueAtPos(pos, 32));
	}
	CHECK_EQUAL(INT32_MAX, dest->autoParam->getValueAtPos(4, 32));
	source->autoParam->deleteAutomationBasicForSetup();
	dest->autoParam->deleteAutomationBasicForSetup();
}

// Clearing a linked route without memory to rebuild a clip's patching keeps that clip's cables as they were, rather
// than deleting another.
TEST(TrackLinkTests, ClearingARouteWithoutMemoryKeepsOtherRoutes) {
	const int32_t velocity = routeId(PatchSource::VELOCITY, params::LOCAL_LPF_RESONANCE);
	for (size_t attempts = 0; attempts < 40; ++attempts) {
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		world.addRoute(world.a, velocity, kStrength);
		LinkedWorld::forgetUndo();
		parameter_test::failAllocationsAfter(attempts, 1);
		static_cast<void>(world.setLinked(kRoute, 0));
		parameter_test::resetAllocator();
		ClipParamValue* other = LinkedWorld::cables(world.a.paramManager).getClipValueStorage(velocity);
		CHECK(other != nullptr);
		CHECK_EQUAL(kStrength, other != nullptr ? other->getValue() : 0);
	}
}

// Recalling a linked route without memory for some clip's patching creates it in none.
TEST(TrackLinkTests, RecallingARouteWithoutMemoryCreatesItInNoClip) {
	for (size_t attempts = 0; attempts < 40; ++attempts) {
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		world.deleteRoute(world.b, kRoute);
		world.deleteRoute(world.c, kRoute);
		LinkedWorld::forgetUndo();
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		parameter_test::failAllocationsAfter(attempts, 1);
		Error error = Output::recallLinkedRoute(world.stack(memory, world.a, kRoute));
		parameter_test::resetAllocator();
		bool b = LinkedWorld::hasRoute(world.b.paramManager, kRoute);
		bool c = LinkedWorld::hasRoute(world.c.paramManager, kRoute);
		CHECK(b == c);
		CHECK(error == Error::NONE || !b);
	}
}

// A preset save without memory for a clip's patching changes no baseline, so no clip plays part of the preset.
TEST(TrackLinkTests, SavingAPresetWithoutMemoryForPatchingChangesNothing) {
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	for (size_t attempts = 0; attempts < 40; ++attempts) {
		LinkedWorld world;
		world.a.paramManager.getPatchedParamSet()->getClipValueStorage(p)->setValue(kStrength);
		world.addRoute(world.a, kRoute, kStrength);
		int32_t before = world.b.paramManager.getPatchedParamSet()->getClipValueStorage(p)->getValue();

		PresetSaveValues saved;
		PresetSaveValues::record(world.a.paramManager.getPatchedParamSet(), p, kStrength);
		PresetSaveValues::record(&LinkedWorld::cables(world.a.paramManager), kRoute, kStrength);
		parameter_test::failAllocationsAfter(attempts, 1);
		Error error = world.output.captureSavedPreset(&world.song, &world.a, saved);
		parameter_test::resetAllocator();
		int32_t after = world.b.paramManager.getPatchedParamSet()->getClipValueStorage(p)->getValue();
		bool routed = LinkedWorld::hasRoute(world.b.paramManager, kRoute);
		if (error == Error::NONE) {
			CHECK_EQUAL(kStrength, after);
			CHECK(routed);
		}
		else {
			CHECK_EQUAL(before, after);
			CHECK_FALSE(routed);
		}
		actionLogger.deleteAllLogs();
	}
}

// A song's synth baselines which can't be held fail the load, rather than loading as zero.
TEST(TrackLinkTests, LoadingSynthBaselinesWithoutMemoryFails) {
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	std::string json =
	    std::string(R"({"presetPatchedParams":{")") + params::paramKeyForFile(Kind::PATCHED, p) + R"(":123}})";
	for (bool memory : {false, true}) {
		SoundDrum sound;
		// The reader takes the bytes as unsigned.
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
		CHECK(reader.match('{'));
		char const* tag = reader.readNextTagOrAttributeName();
		if (!memory) {
			parameter_test::failAllocationsAfter(0, 1);
		}
		Error error = sound.readPresetValuesTag(reader, tag);
		parameter_test::resetAllocator();
		CHECK(error == (memory ? Error::NONE : Error::INSUFFICIENT_RAM));
		CHECK_EQUAL(memory ? 123 : 0, sound.getPresetValue(Kind::PATCHED, p));
	}
}
// A sound template deletes cables in a loop which retries from the start after each. Without memory to rebuild the
// patching a deletion fails, leaving the cable, so the template reserves that memory first: held, every deletion
// succeeds even with no memory left.
TEST(TrackLinkTests, DeletingCablesWithReservedPatchingCantFail) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.fill(world.a);
	PatchCableSet& cables = LinkedWorld::cables(world.a.paramManager);
	auto stack = [&](std::array<char, MODEL_STACK_MAX_SIZE>& memory) {
		return setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
		                                                      &world.a.paramManager)
		    ->addParamCollectionSummary(world.a.paramManager.getPatchCableSetSummary());
	};
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	parameter_test::failAllocationsAfter(0, 1);
	CHECK_FALSE(cables.deletePatchCable(stack(memory), 0));
	parameter_test::resetAllocator();
	CHECK_EQUAL(kMaxNumPatchCables, cables.numPatchCables);
	{
		PatchingReservation reservation;
		CHECK(reservation.add(&cables));
		parameter_test::failAllocationsAfter(0, 1000);
		while (cables.numPatchCables > 0) {
			CHECK(cables.deletePatchCable(stack(memory), 0));
		}
		parameter_test::resetAllocator();
	}
	CHECK_EQUAL(0, cables.numPatchCables);
}

// Editing an automation pad re-creates the nodes either side of it. Each keeps the whole of its value, so lowering a
// clip value which had taken them past the parameter's range brings them back as they were.
TEST(TrackLinkTests, HoldingARegionKeepsItsValuePastTheRange) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	// The synth's volume, which a new synth starts at zero (Sound::initParams()).
	constexpr int32_t p = params::LOCAL_VOLUME;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, p);
	ClipParamValue* clip = world.a.paramManager.getPatchedParamSet()->getClipValueStorage(p);
	for (int32_t pos : {0, 12, 24}) {
		CHECK(lane->autoParam->setNodeAtPos(pos, 0x60000000, false) >= 0);
	}
	clip->setValue(0x40000000);
	CHECK(ParamCollection::holdRegionValue(lane, 9, 3));
	CHECK(ParamCollection::holdRegionValue(lane, 15, 3));
	clip->setValue(0);
	for (int32_t pos : {0, 9, 15, 24}) {
		CHECK_EQUAL(0x60000000, lane->autoParam->getValueAtPos(pos, 32));
	}
	lane->autoParam->deleteAutomationBasicForSetup();
}

// Holding the region the live value comes from gives the live value the node's whole offset too, so playback keeps
// matching the stored step when the clip value comes back down.
TEST(TrackLinkTests, HoldingARegionKeepsTheLiveValuePastTheRange) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	// The synth's volume, which a new synth starts at zero (Sound::initParams()).
	constexpr int32_t p = params::LOCAL_VOLUME;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, p);
	ClipParamValue* clip = world.a.paramManager.getPatchedParamSet()->getClipValueStorage(p);
	for (int32_t pos : {0, 12, 24}) {
		CHECK(lane->autoParam->setNodeAtPos(pos, 0x60000000, false) >= 0);
	}
	clip->setValue(0x40000000);
	lane->autoParam->grabValueFromPos(13, lane);
	CHECK(ParamCollection::holdRegionValue(lane, 12, 3));
	clip->setValue(0);
	CHECK_EQUAL(0x60000000, lane->autoParam->getValueAtPos(12, 32));
	CHECK_EQUAL(0x60000000, lane->autoParam->getCurrentValue());
	// Also when the live value already plays the maximum the write gives it, held at an offset short of the node's.
	clip->setValue(0x40000000);
	lane->autoParam->setCurrentValueBasicForSetup(INT32_MAX);
	CHECK(ParamCollection::holdRegionValue(lane, 12, 3));
	clip->setValue(0);
	CHECK_EQUAL(0x60000000, lane->autoParam->getCurrentValue());
	lane->autoParam->deleteAutomationBasicForSetup();
}

// A region write ramps into and out of its region only when its caller asks: the automation editor does, for what its
// grid and gold knobs write. Every other region write steps, whatever screen is shown.
TEST(TrackLinkTests, ARegionWriteRampsOnlyWhenAsked) {
	for (bool asked : {false, true}) {
		LinkedWorld world;
		world.output.setTrackLink(false);
		constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* lane = patchedLane(memory, world, world.a, p);
		CHECK(lane->autoParam->setNodeAtPos(0, 0, false) >= 0);
		CHECK(lane->autoParam->setNodeAtPos(24, 0, false) >= 0);
		CHECK(ParamCollection::setRegionValue(lane, 12, 3, 0x40000000, {.before = asked, .after = asked}));
		// Ramping in reaches the region's value at its start; ramping out leaves it there for the value after it.
		int32_t in = lane->autoParam->getValueAtPos(6, 32);
		int32_t out = lane->autoParam->getValueAtPos(13, 32);
		CHECK_EQUAL(0x40000000, lane->autoParam->getValueAtPos(12, 32));
		CHECK_EQUAL(0, lane->autoParam->getValueAtPos(20, 32));
		if (asked) {
			CHECK_TEXT(in > 0 && in < 0x40000000, "ramps in");
			CHECK_TEXT(out > 0 && out < 0x40000000, "ramps out");
		}
		else {
			CHECK_EQUAL(0, in);
			CHECK_EQUAL(0x40000000, out);
		}
		lane->autoParam->deleteAutomationBasicForSetup();
	}
}

// Shortening a clip past all but one of a curve's nodes deletes the curve. The value playing stays, as the clip value,
// rather than the clip value from before the curve taking over.
TEST(TrackLinkTests, TrimmingACurveToOneNodeKeepsItsValue) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	// The synth's volume, which a new synth starts at zero (Sound::initParams()).
	constexpr int32_t p = params::LOCAL_VOLUME;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, p);
	CHECK(lane->autoParam->setNodeAtPos(0, 1 << 29, false) >= 0);
	CHECK(lane->autoParam->setNodeAtPos(24, 1 << 27, false) >= 0);
	lane->autoParam->grabValueFromPos(4, lane);
	CHECK_EQUAL(1 << 29, lane->autoParam->getCurrentValue());
	LinkedWorld::forgetUndo();
	Action* action = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
	if (action == nullptr) {
		FAIL("No action for the trim");
		return;
	}
	lane->autoParam->trimToLength(16, action, lane);
	actionLogger.closeAction(ActionType::MISC);
	CHECK_FALSE(lane->autoParam->isAutomated());
	CHECK_EQUAL(1 << 29, lane->autoParam->getCurrentValue());
	LinkedWorld::undo();
	CHECK(lane->autoParam->isAutomated());
	CHECK_EQUAL(0, world.a.paramManager.getPatchedParamSet()->getClipValueStorage(p)->getValue());
	CHECK_EQUAL(1 << 27, lane->autoParam->getValueAtPos(24, 32));
	lane->autoParam->deleteAutomationBasicForSetup();
}

// A route's control shows the strength rendering plays, which a curve raised past the range by its clip value
// exceeds.
TEST(TrackLinkTests, ARoutesKnobShowsTheStrengthPlayed) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.a, kRoute, kStrength);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = routeLane(memory, world, world.a, kRoute);
	CHECK(lane->autoParam->setNodeAtPos(0, PatchCable::kMaxStrength / 2, false) >= 0);
	LinkedWorld::cables(world.a.paramManager).getClipValueStorage(kRoute)->setValue(PatchCable::kMaxStrength);
	int32_t value = lane->autoParam->getValueAtPos(0, 32);
	CHECK(value > PatchCable::kMaxStrength);
	CHECK_EQUAL(lane->paramCollection->paramValueToKnobPos(PatchCable::kMaxStrength, lane),
	            lane->paramCollection->paramValueToKnobPos(value, lane));
	lane->autoParam->deleteAutomationBasicForSetup();
}

// A route cleared while a song saves, e.g. by MIDI input the write runs, is saved as a route the clip lost, so the
// routes controlling its depth keep their curves when the song loads.
TEST(TrackLinkTests, ARouteClearedDuringASongSaveKeepsItsDepthRoutes) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.a, kRoute, kStrength);
	ParamDescriptor depth_destination;
	depth_destination.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	const int32_t depth = PatchCableSet::getParamId(depth_destination, PatchSource::ENVELOPE_1);
	world.addRoute(world.a, depth, kStrength);
	AutoParam* curve = LinkedWorld::cables(world.a.paramManager).getParam(depth);
	CHECK(curve != nullptr);
	if (curve == nullptr) {
		return;
	}
	CHECK(curve->setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(curve->setNodeAtPos(16, 1 << 29, true) >= 0);

	CapturingJsonSerializer written;
	bool cleared = false;
	written.on_write = [&] {
		if (!cleared) {
			cleared = true;
			world.deleteRoute(world.a, kRoute);
		}
	};
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(written, true);
	CHECK(cleared);
	std::string json = "{" + written.bytes + "}";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("patchCables", reader.readNextTagOrAttributeName());
	ParamManager loaded;
	CHECK(loaded.setupWithPatching() == Error::NONE);
	loaded.getPatchCableSet()->readPatchCablesFromFile(reader, 32);
	AutoParam* read = loaded.getPatchCableSet()->getParam(depth);
	CHECK(read != nullptr);
	CHECK_EQUAL(2, read != nullptr ? read->nodeCount() : 0);
	CHECK(loaded.getPatchCableSet()->getClipValueStorage(kRoute) == nullptr);
	curve = LinkedWorld::cables(world.a.paramManager).getParam(depth);
	if (curve != nullptr) {
		curve->deleteAutomationBasicForSetup();
	}
}

// Duplicating a clip copies the curve of every route, including one controlling the depth of a route a linked clear
// removed, which patching can't use until the route returns.
TEST(TrackLinkTests, DuplicatingAClipKeepsTheDepthCurveOfAClearedRoute) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	ParamDescriptor depth_destination;
	depth_destination.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	const int32_t depth = PatchCableSet::getParamId(depth_destination, PatchSource::ENVELOPE_1);
	world.addRoute(world.a, depth, kStrength);
	PatchCableSet& source = LinkedWorld::cables(world.a.paramManager);
	CHECK(source.getParam(depth)->setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(source.getParam(depth)->setNodeAtPos(16, 1 << 29, true) >= 0);
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));

	CHECK(world.b.paramManager.cloneParamCollectionsFrom(&world.a.paramManager, true, true) == Error::NONE);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	AutoParam* copied = LinkedWorld::cables(world.b.paramManager).getParam(depth);
	CHECK(copied != nullptr);
	CHECK_EQUAL(2, copied != nullptr ? copied->nodeCount() : 0);
	CHECK_EQUAL(2, source.getParam(depth)->nodeCount());
}

// A route controlling another's depth which is deleted while a song saves, e.g. by MIDI input the write runs, isn't
// saved: written from what was taken before, it would load without its curve.
TEST(TrackLinkTests, ADepthRouteDeletedDuringASongSaveIsntSaved) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.a, kRoute, kStrength);
	ParamDescriptor depth_destination;
	depth_destination.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	const int32_t depth = PatchCableSet::getParamId(depth_destination, PatchSource::ENVELOPE_1);
	world.addRoute(world.a, depth, kStrength);
	AutoParam* curve = LinkedWorld::cables(world.a.paramManager).getParam(depth);
	CHECK(curve != nullptr);
	if (curve == nullptr) {
		return;
	}
	CHECK(curve->setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(curve->setNodeAtPos(16, 1 << 29, true) >= 0);

	CapturingJsonSerializer written;
	bool deleted = false;
	written.on_write = [&] {
		if (!deleted) {
			deleted = true;
			world.deleteRoute(world.a, depth);
		}
	};
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(written, true);
	CHECK(deleted);
	std::string json = "{" + written.bytes + "}";
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	STRCMP_EQUAL("patchCables", reader.readNextTagOrAttributeName());
	ParamManager loaded;
	CHECK(loaded.setupWithPatching() == Error::NONE);
	loaded.getPatchCableSet()->readPatchCablesFromFile(reader, 32);
	CHECK(loaded.getPatchCableSet()->getClipValueStorage(depth) == nullptr);
	CHECK(loaded.getPatchCableSet()->getClipValueStorage(kRoute) != nullptr);
}

// Doubling a clip repeats the curve of every route, including one controlling the depth of a route a linked clear
// removed, which patching can't use until the route returns.
TEST(TrackLinkTests, DoublingAClipRepeatsTheDepthCurveOfAClearedRoute) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	ParamDescriptor depth_destination;
	depth_destination.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	const int32_t depth = PatchCableSet::getParamId(depth_destination, PatchSource::ENVELOPE_1);
	world.addRoute(world.a, depth, kStrength);
	PatchCableSet& cables = LinkedWorld::cables(world.a.paramManager);
	CHECK(cables.getParam(depth)->setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(cables.getParam(depth)->setNodeAtPos(16, 1 << 29, false) >= 0);
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	world.a.paramManager.generateRepeats(stack, 32, 64, false);
	world.a.loopLength = 64;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	AutoParam* curve = cables.getParam(depth);
	CHECK_EQUAL(4, curve->nodeCount());
	CHECK_EQUAL(1 << 27, curve->getValueAtPos(40, 64));
	CHECK_EQUAL(1 << 29, curve->getValueAtPos(56, 64));
}

// Restoring a route during playback has playback follow the automation of the routes controlling its depth from the
// next tick: their next node can come before the event playback expected next.
TEST(TrackLinkTests, RestoringARouteDuringPlaybackPlaysItsDepthAutomation) {
	LinkedWorld world;
	world.makeActive(&world.a);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	ParamDescriptor depth_destination;
	depth_destination.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	const int32_t depth = PatchCableSet::getParamId(depth_destination, PatchSource::ENVELOPE_1);
	world.addRoute(world.a, depth, kStrength);
	PatchCableSet& cables = LinkedWorld::cables(world.a.paramManager);
	CHECK(cables.getParam(depth)->setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(cables.getParam(depth)->setNodeAtPos(16, 1 << 29, false) >= 0);
	cables.getParam(depth)->grabValueFromPos(0, 32);
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	// Another lane's next event is at tick 24.
	auto* fixed = world.a.paramManager.getPatchedParamSet();
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	CHECK(fixed->params[p].setNodeAtPos(0, 0, false) >= 0);
	CHECK(fixed->params[p].setNodeAtPos(24, 0, false) >= 0);
	fixed->paramHasAutomationNow(world.a.paramManager.getPatchedParamSetSummary(), p);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	world.a.lastProcessedPos = 0;
	world.a.paramManager.setPlayPos(0, stack, false);
	world.a.paramManager.processCurrentPos(stack, 0, false);
	CHECK_EQUAL(24, world.a.paramManager.ticksTilNextEvent);
	firmware_host::Playing playback(world.song);
	// Playback is at the last event the clip processed.
	world.a.lastProcessedPos = 8;
	world.a.paramManager.processCurrentPos(stack, 8, false);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.a.lastProcessedPos = 16;
	world.a.paramManager.processCurrentPos(stack, 8, false);
	CHECK_EQUAL(1 << 29, cables.getParam(depth)->getCurrentValue());
	cables.getParam(depth)->deleteAutomationBasicForSetup();
	fixed->params[p].deleteAutomationBasicForSetup();
}

// Pasting over every node of a curve frees the nodes, which hold the curve's current value. The value is kept, so a
// curve pasted back onto itself plays as it did.
TEST(TrackLinkTests, PastingOverEveryNodeKeepsTheCurrentValue) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, p);
	CHECK(lane->autoParam->setNodeAtPos(0, kStrength, false) >= 0);
	CHECK(lane->autoParam->setNodeAtPos(16, kStrength * 2, false) >= 0);
	lane->autoParam->grabValueFromPos(4, lane);
	int32_t before = lane->autoParam->getCurrentValue();
	CHECK_EQUAL(kStrength, before);

	CopiedParamAutomation clipboard;
	lane->autoParam->copy(0, 32, &clipboard, false, lane);
	lane->autoParam->paste(0, 32, 1.0F, lane, &clipboard, false);
	delugeDealloc(clipboard.nodes);
	CHECK_EQUAL(before, lane->autoParam->getCurrentValue());
	lane->autoParam->deleteAutomationBasicForSetup();
}

// Undo which removes a route a linked edit recreated in a clip either does so or fails, changing nothing: never
// succeeds leaving the route, without memory to rebuild that clip's patching.
TEST(TrackLinkTests, UndoingARecreatedRouteWithoutMemoryRemovesItOrFails) {
	for (size_t attempts = 0; attempts < 40; ++attempts) {
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		world.deleteRoute(world.b, kRoute);
		LinkedWorld::forgetUndo();
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		firmware_host::shownError() = Error::NONE;
		parameter_test::failAllocationsAfter(attempts, 1);
		bool reverted = actionLogger.revert(BEFORE, false, false);
		parameter_test::resetAllocator();
		// A failed undo shows its error.
		bool undone = reverted && firmware_host::shownError() == Error::NONE;
		CHECK(!undone || !LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	}
}
// Undoing an action which cleared two linked routes restores both or, without memory for some clip's patching,
// neither: the reservation made before the first change reverts holds for every change of the action.
TEST(TrackLinkTests, UndoingTwoLinkedClearsWithoutMemoryRestoresBothOrNeither) {
	const int32_t second = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	for (size_t attempts = 0; attempts < 60; ++attempts) {
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		CHECK(world.setLinked(second, kStrength) == Error::NONE);
		LinkedWorld::forgetUndo();
		CHECK(world.setLinked(kRoute, 0) == Error::NONE);
		CHECK(world.setLinked(second, 0) == Error::NONE);
		firmware_host::shownError() = Error::NONE;
		parameter_test::failAllocationsAfter(attempts, 1);
		bool reverted = actionLogger.revert(BEFORE, false, false);
		parameter_test::resetAllocator();
		int32_t restored = 0;
		for (InstrumentClip* clip : world.clips()) {
			restored += static_cast<int32_t>(LinkedWorld::hasRoute(clip->paramManager, kRoute));
			restored += static_cast<int32_t>(LinkedWorld::hasRoute(clip->paramManager, second));
		}
		bool undone = reverted && firmware_host::shownError() == Error::NONE;
		CHECK_EQUAL(undone ? 6 : 0, restored);
		CHECK_EQUAL(undone ? kStrength : 0, world.linkedValue(kRoute));
		CHECK_EQUAL(undone ? kStrength : 0, world.linkedValue(second));
	}
}
// An undo without memory for the patching its edits rebuild is refused before anything changes, leaving it and the
// earlier edits to undo once there's memory, and nothing to redo.
TEST(TrackLinkTests, AnUndoRefusedForMemoryKeepsTheHistory) {
	LinkedWorld world;
	const int32_t second = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	Action* earlier = actionLogger.firstAction[BEFORE];
	CHECK(world.setLinked(second, kStrength) == Error::NONE);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	Action* latest = actionLogger.firstAction[BEFORE];
	CHECK(latest != earlier);

	firmware_host::shownError() = Error::NONE;
	parameter_test::failAllocationAfter(0);
	CHECK_FALSE(actionLogger.revert(BEFORE, false, false));
	parameter_test::resetAllocator();
	CHECK(firmware_host::shownError() == Error::INSUFFICIENT_RAM);
	CHECK(actionLogger.firstAction[BEFORE] == latest);
	CHECK(latest->nextAction == earlier);
	CHECK(actionLogger.firstAction[AFTER] == nullptr);
	for (InstrumentClip* clip : world.clips()) {
		CHECK(LinkedWorld::hasRoute(clip->paramManager, second));
	}

	LinkedWorld::undo();
	LinkedWorld::undo();
	for (InstrumentClip* clip : world.clips()) {
		CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, second));
		CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, kRoute));
	}
}
// Restoring a route during playback takes its depth curve up from where playback is, as starting playback does, so
// a node it passed while the route was gone plays at once, not only from the next node.
TEST(TrackLinkTests, RestoringARouteDuringPlaybackTakesItsDepthUpFromThePlayPosition) {
	LinkedWorld world;
	world.makeActive(&world.a);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	ParamDescriptor depth_destination;
	depth_destination.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	const int32_t depth = PatchCableSet::getParamId(depth_destination, PatchSource::ENVELOPE_1);
	world.addRoute(world.a, depth, kStrength);
	PatchCableSet& cables = LinkedWorld::cables(world.a.paramManager);
	CHECK(cables.getParam(depth)->setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(cables.getParam(depth)->setNodeAtPos(16, 1 << 29, false) >= 0);
	cables.getParam(depth)->grabValueFromPos(0, 32);
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	// Another lane's next event is at tick 24.
	auto* fixed = world.a.paramManager.getPatchedParamSet();
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	CHECK(fixed->params[p].setNodeAtPos(0, 0, false) >= 0);
	CHECK(fixed->params[p].setNodeAtPos(24, 0, false) >= 0);
	fixed->paramHasAutomationNow(world.a.paramManager.getPatchedParamSetSummary(), p);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	world.a.lastProcessedPos = 0;
	world.a.paramManager.setPlayPos(0, stack, false);
	world.a.paramManager.processCurrentPos(stack, 0, false);
	CHECK_EQUAL(24, world.a.paramManager.ticksTilNextEvent);
	firmware_host::Playing playback(world.song);
	// Playback is at the last event the clip processed.
	world.a.lastProcessedPos = 18;
	world.a.paramManager.processCurrentPos(stack, 18, false);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.a.lastProcessedPos = 19;
	world.a.paramManager.processCurrentPos(stack, 1, false);
	CHECK_EQUAL(1 << 29, cables.getParam(depth)->getValueAtPos(19, 32));
	CHECK_EQUAL(1 << 29, cables.getParam(depth)->getCurrentValue());
	cables.getParam(depth)->deleteAutomationBasicForSetup();
	fixed->params[p].deleteAutomationBasicForSetup();
}

namespace {
// Notes when it reverts, and when its action has finished reverting.
class RecordingConsequence final : public Consequence {
public:
	RecordingConsequence(std::vector<int32_t>& events, int32_t id) : events_(&events), id_(id) {}
	Error revert(TimeType /*time*/, ModelStack* /*modelStack*/) override {
		events_->push_back(id_);
		return Error::NONE;
	}
	void actionReverted(TimeType /*time*/, ModelStack* /*modelStack*/) override { events_->push_back(-id_); }

private:
	std::vector<int32_t>* events_;
	int32_t id_;
};
} // namespace

// Undo and redo reserve patching for a row's parameters held in the song's backed-up managers, e.g. a deleted kit
// clip's rows', which redoing the clip's creation gives back to the rows before the action's later records revert.
TEST(TrackLinkTests, ABackedUpManagersCollectionsCountAsPresentForUndo) {
	LinkedWorld world;
	ParamManager& backup = world.addBackup();
	CHECK(ConsequenceParamChange::isBackedUp(&world.song, backup.getPatchCableSet()));
	CHECK_FALSE(ConsequenceParamChange::isBackedUp(&world.song, world.a.paramManager.getPatchCableSet()));
}

// State derived from several consequences, e.g. the tempo clock from the tempo's value and curve, updates once all
// of them have reverted, in either direction, wherever its own consequence is in the action.
TEST(TrackLinkTests, AConsequenceHearsItsActionFinishRevertingInEachDirection) {
	LinkedWorld world;
	LinkedWorld::forgetUndo();
	Action* action = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
	if (action == nullptr) {
		FAIL("No action");
		return;
	}
	std::vector<int32_t> events;
	for (int32_t id : {1, 2}) {
		void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(RecordingConsequence));
		CHECK(memory != nullptr);
		// Ownership passes to the action.
		action->addConsequence(new (memory)
		                           RecordingConsequence(events, id)); // NOLINT(cppcoreguidelines-owning-memory)
	}
	actionLogger.closeAction(ActionType::MISC);
	auto all_reverted_first = [&] {
		CHECK_EQUAL(4, static_cast<int32_t>(events.size()));
		CHECK(std::ranges::all_of(std::span(events).first(2), [](int32_t e) { return e > 0; }));
		CHECK(std::ranges::all_of(std::span(events).subspan(2), [](int32_t e) { return e < 0; }));
		events.clear();
	};
	LinkedWorld::undo();
	all_reverted_first();
	LinkedWorld::redo();
	all_reverted_first();
}

// A route a linked edit creates, e.g. setting its strength in the patch cable menu, takes the polarity the menu
// shows in every clip it's created in, so switching clips doesn't change the modulation. One a clip has keeps its own.
TEST(TrackLinkTests, ARouteALinkedEditCreatesTakesTheMenusPolarityInEveryClip) {
	LinkedWorld world;
	world.addRoute(world.a, kRoute, kStrength);
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, Polarity::BIPOLAR);
	{
		Output::CreatedRoutePolarity polarity(Polarity::UNIPOLAR);
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	}
	CHECK(LinkedWorld::polarity(world.a.paramManager, kRoute) == Polarity::BIPOLAR);
	for (InstrumentClip* clip : {&world.b, &world.c}) {
		CHECK(LinkedWorld::polarity(clip->paramManager, kRoute) == Polarity::UNIPOLAR);
	}
	CHECK_FALSE(Output::CreatedRoutePolarity::current().has_value());
}

// A linked edit of a route the edited clip has, e.g. its strength in the patch cable menu or a gold knob, gives the
// clips lacking it the edited route's polarity, whatever the default.
TEST(TrackLinkTests, ARouteALinkedEditCreatesTakesTheEditedRoutesPolarity) {
	LinkedWorld world;
	world.addRoute(world.a, kRoute, kStrength);
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, Polarity::UNIPOLAR);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithParamId* stack = world.stack(memory, world.a, kRoute);
	{
		// Only a route the edited clip lacks takes a polarity the caller chooses.
		Output::CreatedRoutePolarity chosen(Polarity::BIPOLAR);
		LinkedWorld::cables(world.a.paramManager).setValueFromControl(2 * kStrength, stack);
	}
	CHECK_EQUAL(2 * kStrength, world.linkedValue(kRoute));
	for (InstrumentClip* clip : world.clips()) {
		CHECK(LinkedWorld::polarity(clip->paramManager, kRoute) == Polarity::UNIPOLAR);
	}
}

// Undoing a linked clear needs a free cable slot for the route in each clip it restores it to. A clip whose slots a
// preset save has filled since refuses the undo, showing too many patch cables, and keeping the action and the earlier
// history.
TEST(TrackLinkTests, UndoingALinkedClearWithoutASlotForTheRouteIsRefused) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.fill(world.b);
	const int32_t replacement = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, replacement));
	world.addRoute(world.a, replacement, kStrength);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	Action* earlier = actionLogger.firstAction[BEFORE];
	CHECK(earlier != nullptr);
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK(actionLogger.firstAction[BEFORE] != earlier);
	CHECK(actionLogger.firstAction[BEFORE]->nextAction == earlier);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(kMaxNumPatchCables, LinkedWorld::cables(world.b.paramManager).numPatchCables);
	firmware_host::shownError() = Error::NONE;
	Action* clear = actionLogger.firstAction[BEFORE];
	CHECK_FALSE(actionLogger.revert(BEFORE, false, false));
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	CHECK(actionLogger.firstAction[BEFORE] == clear);
	CHECK(clear->nextAction == earlier);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// A curve patching can't use now, which undoing the deletion of the clip's automation flags as automated, is
// shifted with the clip once, by the flagged cables' pass, not again as a dormant curve.
TEST(TrackLinkTests, ShiftingAClipMovesARestoredDormantCurveOnce) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	ParamDescriptor dest;
	dest.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	const int32_t depth = PatchCableSet::getParamId(dest, PatchSource::ENVELOPE_1);
	world.addRoute(world.a, depth, kStrength);
	auto& cables = LinkedWorld::cables(world.a.paramManager);
	CHECK(cables.getParam(depth)->setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(cables.getParam(depth)->setNodeAtPos(16, 1 << 29, false) >= 0);
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	LinkedWorld::forgetUndo();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	Action* action = actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, ActionAddition::NOT_ALLOWED);
	CHECK(action != nullptr);
	world.a.paramManager.deleteAllAutomation(action, stack);
	CHECK_EQUAL(0, cables.getParam(depth)->nodeCount());
	LinkedWorld::undo();
	CHECK_EQUAL(2, cables.getParam(depth)->nodeCount());
	world.a.paramManager.shiftHorizontally(stack, 4, 32);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	// Shifting four ticks moves the low step from tick zero to tick four.
	CHECK_EQUAL(1 << 27, cables.getParam(depth)->getValueAtPos(6, 32));
	CHECK_EQUAL(1 << 27, cables.getParam(depth)->getValueAtPos(8, 32));
}

// A linked clear deletes the route from every clip it leaves without effect, or, without memory to rebuild their
// patching, changes nothing: never leaves a clip's slot taken by a route at zero strength.
TEST(TrackLinkTests, ALinkedClearWithoutMemoryDeletesTheRouteEverywhereOrNowhere) {
	for (size_t after = 0; after < 24; ++after) {
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		world.fill(world.b);
		actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
		parameter_test::failAllocationAfter(after);
		Error cleared = world.setLinked(kRoute, 0);
		parameter_test::resetAllocator();
		const bool should_remain = cleared != Error::NONE;
		for (InstrumentClip* clip : world.clips()) {
			CHECK_EQUAL(should_remain, LinkedWorld::hasRoute(clip->paramManager, kRoute));
		}
		CHECK_EQUAL(should_remain ? kStrength : 0, world.linkedValue(kRoute));
	}
}

// A route a clip created on its own, before Track Link, is bound to a zero baseline. The first linked edit of it
// gives it a baseline slot and binds it there, so it moves with the edit, keeping its local offset.
TEST(TrackLinkTests, TheFirstLinkedEditMovesARouteAClipCreatedOnItsOwn) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.a, kRoute, kStrength);
	world.output.setTrackLink(true);
	CHECK(world.setLinked(kRoute, 2 * kStrength) == Error::NONE);
	CHECK_EQUAL(2 * kStrength, world.linkedValue(kRoute));
	CHECK_EQUAL(2 * kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	CHECK_EQUAL(3 * kStrength, LinkedWorld::cables(world.a.paramManager).getClipValueStorage(kRoute)->getValue());
}

// Restoring a route during playback takes its depth curve up from the live play position, which can be past the
// last event the clip processed, so a node passed since then plays at once.
TEST(TrackLinkTests, RestoringARouteBetweenEventsTakesItsDepthUpFromTheLivePosition) {
	LinkedWorld world;
	world.makeActive(&world.a);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	ParamDescriptor depth_destination;
	depth_destination.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::LFO_GLOBAL_2);
	const int32_t depth = PatchCableSet::getParamId(depth_destination, PatchSource::ENVELOPE_1);
	world.addRoute(world.a, depth, kStrength);
	PatchCableSet& cables = LinkedWorld::cables(world.a.paramManager);
	CHECK(cables.getParam(depth)->setNodeAtPos(0, 1 << 27, false) >= 0);
	CHECK(cables.getParam(depth)->setNodeAtPos(16, 1 << 29, false) >= 0);
	cables.getParam(depth)->grabValueFromPos(0, 32);
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	// Another lane's next event is at tick 24.
	auto* fixed = world.a.paramManager.getPatchedParamSet();
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	CHECK(fixed->params[p].setNodeAtPos(0, 0, false) >= 0);
	CHECK(fixed->params[p].setNodeAtPos(24, 0, false) >= 0);
	fixed->paramHasAutomationNow(world.a.paramManager.getPatchedParamSetSummary(), p);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	world.a.lastProcessedPos = 0;
	world.a.paramManager.setPlayPos(0, stack, false);
	world.a.paramManager.processCurrentPos(stack, 0, false);
	CHECK_EQUAL(24, world.a.paramManager.ticksTilNextEvent);
	firmware_host::Playing playback(world.song);
	// Tick 18 has elapsed, but there has been no scheduled event since tick zero.
	firmware_host::Playing::ticksIn(18);
	CHECK_EQUAL(18, world.a.getLivePos());
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	firmware_host::Playing::ticksIn(0);
	world.a.lastProcessedPos = 19;
	world.a.paramManager.processCurrentPos(stack, 19, false);
	CHECK_EQUAL(1 << 29, cables.getParam(depth)->getValueAtPos(19, 32));
	CHECK_EQUAL(1 << 29, cables.getParam(depth)->getCurrentValue());
	cables.getParam(depth)->deleteAutomationBasicForSetup();
	fixed->params[p].deleteAutomationBasicForSetup();
}

// A linked clear without memory for its route snapshot is undone by setting the value as a linked edit does, which
// needs a free slot in each clip lacking the route. One a preset save has filled since refuses the undo, showing too
// many patch cables, and keeping the action and the earlier history.
TEST(TrackLinkTests, UndoingALinkedClearWithoutARouteSnapshotOrASlotIsRefused) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.fill(world.b);
	const int32_t replacement = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, replacement));
	world.addRoute(world.a, replacement, kStrength);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	Action* earlier = actionLogger.firstAction[BEFORE];
	CHECK(earlier != nullptr);
	// Fail only the optional per-clip route snapshot. Patching and the undo record have storage.
	parameter_test::failAllocationAfter(10);
	const Error cleared = world.setLinked(kRoute, 0);
	parameter_test::resetAllocator();
	CHECK(cleared == Error::NONE);
	CHECK(actionLogger.firstAction[BEFORE] != nullptr);
	CHECK(actionLogger.firstAction[BEFORE] != earlier);
	CHECK(actionLogger.firstAction[BEFORE]->firstConsequence != nullptr);
	CHECK(actionLogger.firstAction[BEFORE]->nextAction == earlier);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK_EQUAL(kMaxNumPatchCables, LinkedWorld::cables(world.b.paramManager).numPatchCables);
	firmware_host::shownError() = Error::NONE;
	Action* clear = actionLogger.firstAction[BEFORE];
	const bool reverted = actionLogger.revert(BEFORE, false, false);
	CHECK_TEXT(actionLogger.firstAction[BEFORE] != nullptr, "A refused undo must preserve earlier edits");
	CHECK_FALSE(reverted);
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	CHECK(actionLogger.firstAction[BEFORE] == clear);
	CHECK(clear->nextAction == earlier);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// A learned MIDI knob sent its current position recalls a route in every clip lacking it. The routes it recreates
// take the polarity of the receiving clip's route, as any linked edit's do.
TEST(TrackLinkTests, RecallingARouteGivesItTheEditedRoutesPolarity) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, Polarity::UNIPOLAR);
	world.deleteRoute(world.b, kRoute);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	CHECK(Output::recallLinkedRoute(world.stack(memory, world.a, kRoute)) == Error::NONE);
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == Polarity::UNIPOLAR);
}

// Undoing a linked clear restores the route's shared strength, which needs a slot in the owner's table. One a preset
// save has filled with other routes' nonzero strengths refuses the undo, showing too many patch cables, and keeping the
// action and the earlier history.
TEST(TrackLinkTests, UndoingALinkedClearWithoutASharedStrengthSlotIsRefused) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	Action* earlier = actionLogger.firstAction[BEFORE];
	CHECK(earlier != nullptr);
	// A template can remove the route locally while the output still has its baseline.
	for (InstrumentClip* clip : world.clips()) {
		world.deleteRoute(*clip, kRoute);
	}
	for (int32_t i = 0; i < kMaxNumPatchCables; ++i) {
		world.addRoute(world.a, otherRoute(i), kStrength);
	}
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	Action* clear = actionLogger.firstAction[BEFORE];
	CHECK(clear != nullptr && clear->nextAction == earlier);
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	PresetSaveValues saved;
	DiscardingJsonSerializer writer;
	LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
	CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	CHECK(world.sound.getPresetPatchCableValues().find(kRoute) == &PatchCablePresetValues::zero);
	for (int32_t i = 0; i < kMaxNumPatchCables; ++i) {
		CHECK_EQUAL(kStrength, world.linkedValue(otherRoute(i)));
	}
	firmware_host::shownError() = Error::NONE;
	const bool reverted = actionLogger.revert(BEFORE, false, false);
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	CHECK(actionLogger.firstAction[BEFORE] == clear);
	CHECK_FALSE(reverted);
	CHECK(clear->nextAction == earlier);
}

// An action which cleared a route and added another in a full clip, the second without memory for its route
// snapshot, is undone by clearing the added route first. Undo counts the slot that frees for the route it restores.
TEST(TrackLinkTests, UndoingARouteSwapCountsTheSlotAnUnsnapshottedClearFrees) {
	const int32_t added = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.fill(world.b);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, added));
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	auto* action = actionLogger.firstAction[BEFORE];
	auto* first = action->firstConsequence;
	// Refuse the optional topology snapshot while allowing the linked edit to complete.
	parameter_test::failAllocationAfter(8);
	const Error edited = world.setLinked(added, kStrength);
	parameter_test::resetAllocator();
	CHECK(edited == Error::NONE);
	CHECK(action->firstConsequence != first);
	CHECK_EQUAL(kMaxNumPatchCables, LinkedWorld::cables(world.b.paramManager).numPatchCables);
	CHECK(action->firstConsequence->next == first);
	firmware_host::shownError() = Error::NONE;
	bool undone = actionLogger.revert(BEFORE, false, false);
	CHECK_TEXT(undone, "Undo refused the swap even though removing the second route frees a slot");
	CHECK(firmware_host::shownError() == Error::NONE);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, added));
}

// Recording an audio clip into the arrangement copies its values to the next clip at each loop. An unautomated value
// a linked edit pushed past its range is copied whole, so returning the shared value gives every repeat the same
// gain.
TEST(TrackLinkTests, RecordingIntoTheArrangementCopiesAClipValuePastItsRangeWhole) {
	FirmwareSong firmware;
	AudioOutput& owner = *firmware.song.createNewAudioOutput();
	ParamManagerForTimeline source;
	ParamManagerForTimeline next;
	CHECK(source.setupUnpatched() == Error::NONE);
	source.getUnpatchedParamSet()->kind = params::Kind::UNPATCHED_GLOBAL;
	CHECK(owner.bindPresetValues(&source));
	constexpr int32_t id = params::UNPATCHED_VOLUME;
	auto* src = source.getUnpatchedParamSet();
	auto* baseline = owner.getPresetValueStorage(src->getParamKind(), id);
	if (baseline == nullptr) {
		FAIL("No baseline");
		return;
	}
	*baseline = 0;
	src->getClipValueStorage(id)->setValue(INT32_MAX);
	// A linked gain edit pushes this clip beyond the audible maximum.
	*baseline = kStrength;
	parameterBaselinesChanged();
	CHECK(next.cloneParamCollectionsFrom(&source, true) == Error::NONE);
	CHECK(owner.bindPresetValues(&next));
	auto* dst = next.getUnpatchedParamSet();
	CHECK_EQUAL(src->getClipValueStorage(id)->getUnclampedValue(), dst->getClipValueStorage(id)->getUnclampedValue());
	// AudioClip::posReachedEnd carries overrides onto the next arrangement-only clip.
	dst->copyOverridingFrom(src);
	*baseline = 0;
	parameterBaselinesChanged();
	CHECK_EQUAL(INT32_MAX, src->params[id].getCurrentValue());
	CHECK_EQUAL(src->params[id].getCurrentValue(), dst->params[id].getCurrentValue());
}

// An arrangement repeat copies the automated value it plays from the clip it repeats. A linked edit can push that
// value past the range, so the repeat must copy it whole: clamped, lowering the shared value again would leave the
// repeat quieter than its source until the next node.
TEST(TrackLinkTests, ArrangementRepeatCopiesAnAutomatedValuePastItsRangeWhole) {
	FirmwareSong firmware;
	AudioOutput& owner = *firmware.song.createNewAudioOutput();
	ParamManagerForTimeline source;
	ParamManagerForTimeline next;
	CHECK(source.setupUnpatched() == Error::NONE);
	auto* src = source.getUnpatchedParamSet();
	src->kind = params::Kind::UNPATCHED_GLOBAL;
	CHECK(owner.bindPresetValues(&source));
	constexpr int32_t id = params::UNPATCHED_VOLUME;
	auto* baseline = owner.getPresetValueStorage(src->getParamKind(), id);
	CHECK(baseline != nullptr);
	if (baseline == nullptr) {
		return;
	}
	*baseline = 0;
	src->getClipValueStorage(id)->setValue(0);
	CHECK(src->params[id].setNodeAtPos(8, 0x70000000, false) >= 0);
	CHECK(src->params[id].setNodeAtPos(16, 0x70000000, false) >= 0);
	src->params[id].grabValueFromPos(0, 32);
	*baseline = 0x20000000;
	parameterBaselinesChanged();
	CHECK_EQUAL(INT32_MAX, src->params[id].getCurrentValue());
	CHECK(next.cloneParamCollectionsFrom(&source, true) == Error::NONE);
	CHECK(owner.bindPresetValues(&next));
	auto* dst = next.getUnpatchedParamSet();
	dst->params[id].grabValueFromPos(0, 32);
	dst->copyOverridingFrom(src);
	auto& timeline = firmware.addLooseClip<AudioClip>();
	timeline.output = &owner;
	timeline.lastProcessedPos = 0;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* position = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), nullptr, &owner, &timeline, &next)
	                     ->addParamCollectionAndId(dst, next.getUnpatchedParamSetSummary(), id)
	                     ->addAutoParam(&dst->params[id]);
	CHECK_EQUAL(8, dst->params[id].processCurrentPos(position, false, false, true, false));
	*baseline = 0;
	parameterBaselinesChanged();
	CHECK_EQUAL(0x70000000, dst->params[id].getValueAtPos(0, 32));
	CHECK_EQUAL(src->params[id].getCurrentValue(), dst->params[id].getCurrentValue());
}

// A route the preset saved with a polarity other than the default comes back with that polarity when Reset
// recreates it in a clip which lost it, so the modulation sounds as the preset does.
TEST(TrackLinkTests, ResetRecreatesARouteWithThePolarityThePresetSaved) {
	LinkedWorld world;
	world.addRoute(world.a, kRoute, kStrength);
	const Polarity saved_polarity = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR
	                                    ? Polarity::UNIPOLAR
	                                    : Polarity::BIPOLAR;
	auto save = [&] {
		PresetSaveValues saved;
		DiscardingJsonSerializer writer;
		LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
		CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	};
	// A save before the polarity changed gave the baseline the old one, which the later save replaces.
	save();
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, saved_polarity);
	save();
	world.output.setTrackLink(false);
	world.deleteRoute(world.b, kRoute);
	CHECK(resetClip(world, world.b) != nullptr);
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == saved_polarity);
}

// A Reset which runs out of memory creating a route keeps its action, holding only what it changed: redo, once
// memory is back, mustn't create the route the Reset never did.
TEST(TrackLinkTests, RedoLeavesARouteAFailedResetNeverCreated) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	LinkedWorld::forgetUndo();
	world.output.setTrackLink(false);
	auto* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	CHECK(action != nullptr);
	if (action == nullptr) {
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
	                                                             &world.b.paramManager);
	CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, false) == Error::NONE);
	parameter_test::failAllocationsAfter(0, 100);
	const Error error = world.b.paramManager.resetValuesToPreset(stack, *action, true);
	parameter_test::resetAllocator();
	CHECK(error == Error::INSUFFICIENT_RAM);
	actionLogger.closeAction(ActionType::MISC);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	LinkedWorld::undo();
	LinkedWorld::redo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// Undoing a Reset which deleted a route gives it back the polarity it had, even one equal to the default when
// deleted, after the default changed.
TEST(TrackLinkTests, ResetUndoRestoresADeletedRoutesPolarityAfterTheDefaultChanges) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.b, kRoute, kStrength);
	const Polarity initial = FlashStorage::defaultPatchCablePolarity;
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == initial);
	CHECK(resetClip(world, world.b) != nullptr);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	FlashStorage::defaultPatchCablePolarity = initial == Polarity::BIPOLAR ? Polarity::UNIPOLAR : Polarity::BIPOLAR;
	const bool reverted = actionLogger.revert(BEFORE, false, false);
	FlashStorage::defaultPatchCablePolarity = initial;
	CHECK(reverted);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == initial);
}

// With Track Link, the Sample template checks its velocity-to-volume route fits the sound's shared strengths
// before changing anything. A bind which failed for memory leaves the baselines to be captured by the first edit,
// filling the table with the clip's routes, so the check must capture them first, or the template deletes every
// local route and then fails to add its own.
TEST(TrackLinkTests, SampleTemplateFitCountsTheRoutesALateBindCaptures) {
	LinkedWorld world;
	SoundInstrument& owner = world.addSynth();
	SoundInstrument& output = owner;
	output.setTrackLink(true);
	world.fill(world.a);
	world.a.output = &output;
	auto& manager = world.a.paramManager;
	auto& cables = LinkedWorld::cables(manager);
	parameter_test::failAllocationAfter(0);
	const bool bound = owner.bindPresetValues(&manager);
	parameter_test::resetAllocator();
	CHECK_FALSE(bound);
	constexpr int32_t velocity = routeId(PatchSource::VELOCITY, params::LOCAL_VOLUME);
	CHECK_FALSE(LinkedWorld::hasRoute(manager, velocity));
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &owner, &world.a, &manager);
	PatchingReservation reservation;
	CHECK(reservation.add(&cables));
	// The clip's routes fill the table of shared strengths, leaving no slot for velocity to volume.
	CHECK(Output::linkedRoutesFit(stack, std::array{velocity}, &cables, reservation) == Error::TOO_MANY_PATCH_CABLES);
	CHECK_EQUAL(kMaxNumPatchCables, owner.getPresetPatchCableValues().count);
	CHECK_EQUAL(kMaxNumPatchCables, cables.numPatchCables);
}

// Redoing a Reset which recreated a route gives it the polarity the Reset did, even after the default changed.
TEST(TrackLinkTests, ResetRedoRecreatesARouteWithThePolarityTheResetGaveIt) {
	LinkedWorld world;
	const Polarity initial = FlashStorage::defaultPatchCablePolarity;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.output.setTrackLink(false);
	world.deleteRoute(world.b, kRoute);
	LinkedWorld::forgetUndo();
	CHECK(resetClip(world, world.b) != nullptr);
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == initial);
	LinkedWorld::undo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	FlashStorage::defaultPatchCablePolarity = initial == Polarity::BIPOLAR ? Polarity::UNIPOLAR : Polarity::BIPOLAR;
	LinkedWorld::redo();
	FlashStorage::defaultPatchCablePolarity = initial;
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == initial);
}

// An arrangement repeat without the automation recorded into the one before it copies that one's value as its clip
// value. A linked edit can have pushed the clip value under the automation past its range, so the repeat must copy it
// whole: clamped, lowering the shared value again would leave the repeat quieter than the one before it.
TEST(TrackLinkTests, ArrangementRepeatWithoutTheAutomationCopiesTheWholeValueUnderIt) {
	FirmwareSong firmware;
	AudioOutput& owner = *firmware.song.createNewAudioOutput();
	ParamManagerForTimeline session;
	ParamManagerForTimeline first_repeat;
	ParamManagerForTimeline next_repeat;
	CHECK(session.setupUnpatched() == Error::NONE);
	auto* original = session.getUnpatchedParamSet();
	original->kind = Kind::UNPATCHED_GLOBAL;
	CHECK(owner.bindPresetValues(&session));
	constexpr auto volume = params::UNPATCHED_VOLUME;
	auto* shared = owner.getPresetValueStorage(Kind::UNPATCHED_GLOBAL, volume);
	CHECK(shared != nullptr);
	if (shared == nullptr) {
		return;
	}
	// From a shared volume of zero, which an audio output doesn't start at.
	*shared = 0;
	parameterBaselinesChanged();
	original->getClipValueStorage(volume)->setValue(INT32_MAX);
	*shared = kStrength;
	parameterBaselinesChanged();
	CHECK(first_repeat.cloneParamCollectionsFrom(&session, true) == Error::NONE);
	CHECK(next_repeat.cloneParamCollectionsFrom(&session, true) == Error::NONE);
	CHECK(owner.bindPresetValues(&first_repeat));
	CHECK(owner.bindPresetValues(&next_repeat));
	auto* first = first_repeat.getUnpatchedParamSet();
	auto* next = next_repeat.getUnpatchedParamSet();
	// Automation recorded into the first repeat only.
	CHECK(first->params[volume].setNodeAtPos(8, 0, false) >= 0);
	CHECK(first->params[volume].setNodeAtPos(16, INT32_MAX, false) >= 0);
	first->params[volume].grabValueFromPos(0, 32);
	CHECK_FALSE(next->params[volume].isAutomated());
	next->copyOverridingFrom(first);
	*shared = 0;
	parameterBaselinesChanged();
	CHECK_EQUAL(INT32_MAX, first->params[volume].getCurrentValue());
	CHECK_EQUAL(first->params[volume].getCurrentValue(), next->params[volume].getCurrentValue());
}

// An automated arrangement repeat keeps its curve against its own clip value, so from an unautomated clip it takes
// the value that clip plays. Taking the part a linked edit pushed past the range into its curve would play it once the
// shared value comes back into range.
TEST(TrackLinkTests, AnAutomatedArrangementRepeatTakesTheValueAnUnautomatedSourcePlays) {
	FirmwareSong firmware;
	AudioOutput& owner = *firmware.song.createNewAudioOutput();
	ParamManagerForTimeline session;
	ParamManagerForTimeline first_repeat;
	ParamManagerForTimeline next_repeat;
	CHECK(session.setupUnpatched() == Error::NONE);
	auto* original = session.getUnpatchedParamSet();
	original->kind = Kind::UNPATCHED_GLOBAL;
	CHECK(owner.bindPresetValues(&session));
	constexpr auto volume = params::UNPATCHED_VOLUME;
	auto* shared = owner.getPresetValueStorage(Kind::UNPATCHED_GLOBAL, volume);
	CHECK(shared != nullptr);
	if (shared == nullptr) {
		return;
	}
	// From a shared volume of zero, which an audio output doesn't start at.
	*shared = 0;
	parameterBaselinesChanged();
	original->getClipValueStorage(volume)->setValue(INT32_MAX);
	*shared = kStrength;
	parameterBaselinesChanged();
	CHECK(first_repeat.cloneParamCollectionsFrom(&session, true) == Error::NONE);
	CHECK(next_repeat.cloneParamCollectionsFrom(&session, true) == Error::NONE);
	CHECK(owner.bindPresetValues(&first_repeat));
	CHECK(owner.bindPresetValues(&next_repeat));
	auto* first = first_repeat.getUnpatchedParamSet();
	auto* next = next_repeat.getUnpatchedParamSet();
	CHECK(next->params[volume].setNodeAtPos(8, 0, false) >= 0);
	CHECK(next->params[volume].setNodeAtPos(16, INT32_MAX, false) >= 0);
	next->params[volume].grabValueFromPos(0, 32);
	CHECK_FALSE(first->params[volume].isAutomated());
	next->copyOverridingFrom(first);
	*shared = -kStrength;
	parameterBaselinesChanged();
	CHECK_EQUAL(INT32_MAX - kStrength, first->params[volume].getCurrentValue());
	CHECK_EQUAL(first->params[volume].getCurrentValue(), next->params[volume].getCurrentValue());
}

// Reset reserves the memory to rebuild the clip's patching before changing anything, so without it, it fails with
// nothing changed rather than zeroing a route it then can't delete, which would keep its slot playing nothing.
TEST(TrackLinkTests, ResetWithoutMemoryToRemoveARouteChangesNothing) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.b, kRoute, kStrength);
	auto* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	CHECK(action != nullptr);
	if (action == nullptr) {
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
	                                                             &world.b.paramManager);
	CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, false) == Error::NONE);
	bool changed = true;
	parameter_test::failAllocationsAfter(0, 100);
	const Error result = world.b.paramManager.resetValuesToPreset(stack, *action, true, &changed);
	parameter_test::resetAllocator();
	actionLogger.closeAction(ActionType::MISC);
	CHECK(result == Error::INSUFFICIENT_RAM);
	CHECK_FALSE(changed);
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
}

// A template adding no routes, as MPE, still sets parameters through Track Link. Its check binds every clip to the
// baselines, which a bind that failed for memory left to capture, so without the memory the template is refused
// before it changes anything, rather than switching envelope modes and then failing its parameter edits.
TEST(TrackLinkTests, ATemplateAddingNoRoutesBindsTheBaselinesItsEditsNeed) {
	LinkedWorld world;
	SoundInstrument& owner = world.addSynth();
	SoundInstrument& output = owner;
	output.setTrackLink(true);
	world.a.output = &output;
	auto& manager = world.a.paramManager;
	parameter_test::failAllocationAfter(0);
	const bool bound = owner.bindPresetValues(&manager);
	parameter_test::resetAllocator();
	CHECK_FALSE(bound);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &owner, &world.a, &manager);
	PatchingReservation reservation;
	CHECK(reservation.add(manager.getPatchCableSet()));
	parameter_test::failAllocationsAfter(0, 100);
	const Error without_memory = Output::linkedRoutesFit(stack, {}, nullptr, reservation);
	parameter_test::resetAllocator();
	CHECK(without_memory == Error::INSUFFICIENT_RAM);
	CHECK(Output::linkedRoutesFit(stack, {}, nullptr, reservation) == Error::NONE);
	CHECK(owner.isBoundToPresetValues(&manager));
}

// A route the patch cable menu creates with Track Link takes the polarity the menu shows in every clip, and its
// baseline keeps it, so Reset recreating it in a clip which lost it gives it the same polarity.
TEST(TrackLinkTests, ResetRecreatesALinkedMenuRouteWithTheMenusPolarity) {
	LinkedWorld world;
	const Polarity selected = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR
	                              ? Polarity::UNIPOLAR
	                              : Polarity::BIPOLAR;
	{
		Output::CreatedRoutePolarity menu(selected);
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	}
	for (auto* clip : world.clips()) {
		CHECK(LinkedWorld::polarity(clip->paramManager, kRoute) == selected);
	}
	world.output.setTrackLink(false);
	world.deleteRoute(world.b, kRoute);
	CHECK(resetClip(world, world.b) != nullptr);
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == selected);
}

// A linked edit recreating a route without a polarity of its own to give it, e.g. from a gold knob, gives it its
// baseline's, as Reset would, rather than the default.
TEST(TrackLinkTests, ALinkedEditRecreatesARouteWithItsBaselinesPolarity) {
	LinkedWorld world;
	const Polarity selected = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR
	                              ? Polarity::UNIPOLAR
	                              : Polarity::BIPOLAR;
	{
		Output::CreatedRoutePolarity menu(selected);
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	}
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	for (auto* clip : world.clips()) {
		CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, kRoute));
	}
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	for (auto* clip : world.clips()) {
		CHECK(LinkedWorld::polarity(clip->paramManager, kRoute) == selected);
	}
}

// Reset deletes a route left at zero strength with a zero baseline. Undo gives it back, with its polarity: restoring
// its snapshot alone would delete it again, as a route without automation, offset or baseline. Redo deletes it again.
TEST(TrackLinkTests, ResetUndoRestoresAZeroStrengthRouteItDeleted) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.b, kRoute, 0);
	const Polarity kept = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR
	                          ? Polarity::UNIPOLAR
	                          : Polarity::BIPOLAR;
	LinkedWorld::setPolarity(world.b.paramManager, kRoute, kept);
	CHECK(resetClip(world, world.b) != nullptr);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	LinkedWorld::undo();
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == kept);
	LinkedWorld::redo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// A reset whose only change, recreating a route, fails for want of a slot, as too many patch cables, changes nothing,
// so it keeps the redo history, which an unrelated edit left, as a reset with nothing to change does.
TEST(TrackLinkTests, AResetWhichFailsBeforeChangingAnythingKeepsTheRedoHistory) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	world.fill(world.b);
	auto& cables = LinkedWorld::cables(world.b.paramManager);
	// Automation keeps each of the clip's own routes through the reset.
	for (const int32_t id : LinkedWorld::routesOf(world.b.paramManager)) {
		cables.getClipValueStorage(id)->setValue(0);
		CHECK(cables.getParam(id)->setNodeAtPos(8, kStrength, false) >= 0);
	}
	LinkedWorld::forgetUndo();
	CHECK(
	    world.output.setPresetParameter(&world.song, &world.sound, Kind::PATCHED, params::LOCAL_ENV_0_ATTACK, kStrength)
	    == Error::NONE);
	LinkedWorld::undo();
	CHECK(actionLogger.firstAction[AFTER] != nullptr);
	world.output.setTrackLink(false);
	actionLogger.closeAction(ActionType::MISC);
	auto* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	CHECK(action != nullptr);
	if (action == nullptr) {
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
	                                                             &world.b.paramManager);
	bool changed = true;
	CHECK(world.b.paramManager.resetValuesAsAction(stack, *action, changed) == Error::TOO_MANY_PATCH_CABLES);
	CHECK_FALSE(changed);
	actionLogger.discardNewestAction();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(kMaxNumPatchCables, cables.numPatchCables);
	CHECK(actionLogger.firstAction[AFTER] != nullptr);
}

// A song saves each route baseline's polarity, so after reloading it Reset recreates a route every clip lost with
// the polarity the preset saved, as before.
TEST(TrackLinkTests, ASongKeepsThePolarityOfEachRoutesBaseline) {
	const Polarity saved_polarity = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR
	                                    ? Polarity::UNIPOLAR
	                                    : Polarity::BIPOLAR;
	std::string json;
	{
		LinkedWorld before;
		before.output.setTrackLink(false);
		before.addRoute(before.a, kRoute, kStrength);
		LinkedWorld::setPolarity(before.a.paramManager, kRoute, saved_polarity);
		{
			PresetSaveValues saved;
			DiscardingJsonSerializer writer;
			LinkedWorld::cables(before.a.paramManager).writePatchCablesToFile(writer, false);
			CHECK(before.output.captureSavedPreset(&before.song, &before.a, saved) == Error::NONE);
		}
		for (auto* clip : before.clips()) {
			before.deleteRoute(*clip, kRoute);
		}
		CapturingJsonSerializer writer;
		before.sound.writePresetValuesToFile(writer);
		json = "{" + writer.bytes + "}";
	}
	LinkedWorld after;
	after.output.setTrackLink(false);
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	JsonDeserializer reader(reinterpret_cast<uint8_t*>(json.data()), json.size());
	CHECK(reader.match('{'));
	for (const auto* tag = reader.readNextTagOrAttributeName(); *tag != 0; tag = reader.readNextTagOrAttributeName()) {
		CHECK(after.sound.readPresetValuesTag(reader, tag) == Error::NONE);
		reader.exitTag(tag);
	}
	CHECK_EQUAL(kStrength, after.linkedValue(kRoute));
	CHECK(resetClip(after, after.b) != nullptr);
	CHECK(LinkedWorld::polarity(after.b.paramManager, kRoute) == saved_polarity);
}

namespace {
// Whether the newest action records any parameter whole, nodes included, rather than its clip value alone.
bool newestActionSnapshotsAParameter() {
	for (auto* cons = actionLogger.firstAction[BEFORE]->firstConsequence; cons != nullptr; cons = cons->next) {
		if (cons->type == Consequence::PARAM_CHANGE) {
			return true;
		}
	}
	return false;
}
} // namespace

// A reset changes clip values alone, leaving curves as they are, so it records each value alone. Memory for one record
// is enough to reset an automated parameter, with none for a copy of its nodes, and undo gives back the clip value
// under the same curve.
TEST(TrackLinkTests, AResetRecordsAnAutomatedParametersClipValueAlone) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.b, kRoute, kStrength);
	auto& cables = LinkedWorld::cables(world.b.paramManager);
	CHECK(cables.getParam(kRoute)->setNodeAtPos(8, 0, false) >= 0);
	CHECK(cables.getParam(kRoute)->setNodeAtPos(16, kStrength, false) >= 0);
	const int32_t at_8 = cables.getParam(kRoute)->getValueAtPos(8, 32);
	const int32_t at_16 = cables.getParam(kRoute)->getValueAtPos(16, 32);
	CHECK(world.sound.bindPresetValues(&world.b.paramManager));
	LinkedWorld::forgetUndo();
	auto* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	CHECK(action != nullptr);
	if (action == nullptr) {
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
	                                                             &world.b.paramManager);
	parameter_test::failAllocationsAfter(1, 100);
	const Error recorded = world.b.paramManager.resetValuesToPreset(stack, *action, false);
	parameter_test::resetAllocator();
	CHECK(recorded == Error::NONE);
	CHECK(world.b.paramManager.resetValuesToPreset(stack, *action, true) == Error::NONE);
	actionLogger.closeAction(ActionType::MISC);
	CHECK_FALSE(newestActionSnapshotsAParameter());
	CHECK_EQUAL(0, cables.getClipValueStorage(kRoute)->getValue());
	CHECK_EQUAL(2, cables.getParam(kRoute)->nodeCount());
	LinkedWorld::undo();
	CHECK_EQUAL(kStrength, cables.getClipValueStorage(kRoute)->getValue());
	CHECK_EQUAL(at_8, cables.getParam(kRoute)->getValueAtPos(8, 32));
	CHECK_EQUAL(at_16, cables.getParam(kRoute)->getValueAtPos(16, 32));
	LinkedWorld::redo();
	CHECK_EQUAL(0, cables.getClipValueStorage(kRoute)->getValue());
	CHECK_EQUAL(2, cables.getParam(kRoute)->nodeCount());
}

// A control's edit of an automated parameter's clip value leaves its curve as it is, so its undo record holds the
// value alone, with no copy of the nodes, and undo gives back the value under the same curve.
TEST(TrackLinkTests, AClipValueEditRecordsTheValueAlone) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.b, kRoute, kStrength);
	auto& cables = LinkedWorld::cables(world.b.paramManager);
	CHECK(cables.getParam(kRoute)->setNodeAtPos(8, 0, false) >= 0);
	CHECK(cables.getParam(kRoute)->setNodeAtPos(16, kStrength, false) >= 0);
	const int32_t at_16 = cables.getParam(kRoute)->getValueAtPos(16, 32);
	LinkedWorld::forgetUndo();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	cables.setValueFromControl(2 * kStrength, world.stack(memory, world.b, kRoute));
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	CHECK(actionLogger.firstAction[BEFORE] != nullptr);
	CHECK_FALSE(newestActionSnapshotsAParameter());
	CHECK_EQUAL(2 * kStrength, cables.getClipValueStorage(kRoute)->getValue());
	LinkedWorld::undo();
	CHECK_EQUAL(kStrength, cables.getClipValueStorage(kRoute)->getValue());
	CHECK_EQUAL(at_16, cables.getParam(kRoute)->getValueAtPos(16, 32));
	LinkedWorld::redo();
	CHECK_EQUAL(2 * kStrength, cables.getClipValueStorage(kRoute)->getValue());
}

// The song's tempo automation is absolute, so a reset of its clip value keeps the tempos the curve plays, rebasing its
// nodes. Its record, of the value alone, gives back the clip value the same way, so undo and redo keep them too.
TEST(TrackLinkTests, UndoingAResetOfTheAutomatedSongTempoKeepsItsTempos) {
	LinkedWorld world;
	auto& manager = world.song.paramManager;
	CHECK(manager.setupUnpatched() == Error::NONE);
	auto* unpatched = manager.getUnpatchedParamSet();
	unpatched->kind = Kind::UNPATCHED_GLOBAL;
	ModControllable* owner = &world.song.globalEffectable;
	CHECK(owner->bindPresetValues(&manager));
	constexpr int32_t tempo = params::UNPATCHED_TEMPO;
	ClipParamValue* clip = unpatched->getClipValueStorage(tempo);
	const int32_t baseline = clip->getPresetValue();
	clip->setValue(baseline + kStrength);
	auto& param = unpatched->params[tempo];
	CHECK(param.setNodeAtPos(8, kStrength, false) >= 0);
	CHECK(param.setNodeAtPos(16, 2 * kStrength, false) >= 0);
	const int32_t at_8 = param.getValueAtPos(8, 32);
	const int32_t at_16 = param.getValueAtPos(16, 32);
	LinkedWorld::forgetUndo();
	auto* action =
	    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
	CHECK(action != nullptr);
	if (action == nullptr) {
		return;
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, owner, &world.song, &manager);
	CHECK(manager.resetValuesToPreset(stack, *action, false) == Error::NONE);
	CHECK(manager.resetValuesToPreset(stack, *action, true) == Error::NONE);
	actionLogger.closeAction(ActionType::MISC);
	CHECK_FALSE(newestActionSnapshotsAParameter());
	auto check = [&](int32_t clip_value) {
		CHECK_EQUAL(clip_value, clip->getValue());
		CHECK_EQUAL(at_8, param.getValueAtPos(8, 32));
		CHECK_EQUAL(at_16, param.getValueAtPos(16, 32));
	};
	check(baseline);
	LinkedWorld::undo();
	check(baseline + kStrength);
	LinkedWorld::redo();
	check(baseline);
}

// A preset save moving a baseline shifts the earlier undo records of every other clip, which keeps its offset, so
// undoing a clip value edit there gives back its offset against the new baseline.
TEST(TrackLinkTests, APresetSaveShiftsAnEarlierClipValueEditsRecord) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.output.setTrackLink(false);
	LinkedWorld::forgetUndo();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	LinkedWorld::cables(world.b.paramManager).setValueFromControl(2 * kStrength, world.stack(memory, world.b, kRoute));
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	LinkedWorld::cables(world.a.paramManager).getClipValueStorage(kRoute)->setValue(3 * kStrength);
	{
		PresetSaveValues saved;
		PresetSaveValues::record(&LinkedWorld::cables(world.a.paramManager), kRoute, 3 * kStrength);
		CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	}
	CHECK_EQUAL(4 * kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	LinkedWorld::undo();
	CHECK_EQUAL(3 * kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
}

// Editing a route's clip value to zero, over a zero baseline and without automation, deletes the route. Undo of the
// value alone recreates it at the value it had.
TEST(TrackLinkTests, UndoingAClipValueEditWhichDeletedARouteRecreatesIt) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.b, kRoute, kStrength);
	LinkedWorld::forgetUndo();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	LinkedWorld::cables(world.b.paramManager).setValueFromControl(0, world.stack(memory, world.b, kRoute));
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	LinkedWorld::undo();
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	LinkedWorld::redo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// A clip value pushed past the range by a linked edit, with automation lowering it in the repeat recorded into, carries
// into the next repeat as it plays: the whole value with the automation over it would play at the maximum.
TEST(TrackLinkTests, AnArrangementRepeatStartsWhereTheLastOneEnded) {
	FirmwareSong firmware;
	AudioOutput& owner = *firmware.song.createNewAudioOutput();
	ParamManagerForTimeline session;
	ParamManagerForTimeline first_repeat;
	ParamManagerForTimeline next_repeat;
	CHECK(session.setupUnpatched() == Error::NONE);
	auto* original = session.getUnpatchedParamSet();
	original->kind = Kind::UNPATCHED_GLOBAL;
	CHECK(owner.bindPresetValues(&session));
	constexpr auto volume = params::UNPATCHED_VOLUME;
	auto* shared = owner.getPresetValueStorage(Kind::UNPATCHED_GLOBAL, volume);
	CHECK(shared != nullptr);
	if (shared == nullptr) {
		return;
	}
	// From a shared volume of zero, which an audio output doesn't start at.
	*shared = 0;
	parameterBaselinesChanged();
	original->getClipValueStorage(volume)->setValue(INT32_MAX);
	*shared = kStrength;
	parameterBaselinesChanged();
	CHECK(first_repeat.cloneParamCollectionsFrom(&session, true) == Error::NONE);
	CHECK(next_repeat.cloneParamCollectionsFrom(&session, true) == Error::NONE);
	CHECK(owner.bindPresetValues(&first_repeat));
	CHECK(owner.bindPresetValues(&next_repeat));
	auto* first = first_repeat.getUnpatchedParamSet();
	auto* next = next_repeat.getUnpatchedParamSet();
	CHECK(first->params[volume].setNodeAtPos(8, 0, false) >= 0);
	CHECK(first->params[volume].setNodeAtPos(16, INT32_MAX - kStrength, false) >= 0);
	first->params[volume].grabValueFromPos(0, 32);
	CHECK_EQUAL(INT32_MAX - kStrength, first->params[volume].getCurrentValue());
	CHECK_FALSE(next->params[volume].isAutomated());
	next->copyOverridingFrom(first);
	CHECK_EQUAL(first->params[volume].getCurrentValue(), next->params[volume].getCurrentValue());
	// The next repeat, unautomated, then follows a later shared edit as any unautomated clip does, while the first,
	// whose curve plays over its clip value clamped at the maximum, can't follow it until that comes back into range.
	*shared = 0;
	parameterBaselinesChanged();
	CHECK_EQUAL(INT32_MAX - kStrength, first->params[volume].getCurrentValue());
	CHECK_EQUAL(INT32_MAX - (2 * kStrength), next->params[volume].getCurrentValue());
}

namespace {
// A preset saved with a unipolar route, which clip A then makes bipolar and clip B lacks.
void saveUnipolarRouteMissingFromB(LinkedWorld& world) {
	world.addRoute(world.a, kRoute, kStrength);
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, Polarity::UNIPOLAR);
	{
		PresetSaveValues saved;
		DiscardingJsonSerializer writer;
		LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
		CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	}
	CHECK(world.sound.getPresetPatchCableValues().polarity(kRoute) == Polarity::UNIPOLAR);
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, Polarity::BIPOLAR);
	world.deleteRoute(world.b, kRoute);
	LinkedWorld::forgetUndo();
}
// A linked edit of the route's strength from clip A, creating it in B with A's polarity, which the baseline takes.
void editLinkedStrengthFromA(LinkedWorld& world) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	LinkedWorld::cables(world.a.paramManager).setValueFromControl(2 * kStrength, world.stack(memory, world.a, kRoute));
	CHECK_EQUAL(2 * kStrength, world.linkedValue(kRoute));
	CHECK(world.sound.getPresetPatchCableValues().polarity(kRoute) == Polarity::BIPOLAR);
}
} // namespace
// Undoing the linked edit gives the baseline back the polarity the preset saved, which a reset recreating the route
// gives it.
TEST(TrackLinkTests, UndoingALinkedEditRestoresTheBaselinePolarity) {
	LinkedWorld world;
	saveUnipolarRouteMissingFromB(world);
	editLinkedStrengthFromA(world);
	LinkedWorld::undo();
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	world.output.setTrackLink(false);
	CHECK(resetClip(world, world.b) != nullptr);
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == Polarity::UNIPOLAR);
}

namespace {
// Collects what is written, calling on_write after each piece, as SD output can service MIDI input mid-write.
class ObservedXmlWriter final : public XMLSerializer {
public:
	std::string bytes;
	std::function<void()> on_write;
	void write(const char* output) override {
		bytes += output;
		if (on_write) {
			on_write();
		}
	}
};
void readSongBaselines(LinkedWorld& world, std::string& xml) {
	XMLDeserializer reader;
	reader.fileClusterBuffer = xml.data();
	reader.fileReadBufferCurrentPos = 0;
	reader.currentReadBufferEndPos = static_cast<int32_t>(xml.size());
	for (const auto* tag = reader.readNextTagOrAttributeName(); *tag != 0; tag = reader.readNextTagOrAttributeName()) {
		CHECK(world.sound.readPresetValuesTag(reader, tag) == Error::NONE);
	}
}
} // namespace
// A linked edit made while the song's baselines are being written, between the strengths and the polarities, can't
// pair one route's old strength with its new polarity: both tags write one copy of the table.
TEST(TrackLinkTests, ASongSaveKeepsEachRoutesStrengthAndPolarityTogether) {
	std::string xml;
	{
		LinkedWorld world;
		saveUnipolarRouteMissingFromB(world);
		ObservedXmlWriter writer;
		bool edited = false;
		writer.on_write = [&] {
			if (!edited && writer.bytes.contains("presetPatchCablePolarities")) {
				edited = true;
				editLinkedStrengthFromA(world);
			}
		};
		world.sound.writePresetValuesToFile(writer);
		CHECK(edited);
		xml = writer.bytes;
	}
	LinkedWorld after;
	readSongBaselines(after, xml);
	const auto strength = after.linkedValue(kRoute);
	const auto polarity = after.sound.getPresetPatchCableValues().polarity(kRoute);
	CHECK(polarity.has_value());
	CHECK(strength == kStrength || strength == 2 * kStrength);
	LONGS_EQUAL(static_cast<int>(strength == kStrength ? Polarity::UNIPOLAR : Polarity::BIPOLAR),
	            static_cast<int>(polarity.value_or(Polarity::BIPOLAR)));
}

// Turning an unlinked route with a zero baseline down to zero deletes it. Undo recreates it with the polarity it had,
// not its source's default.
TEST(TrackLinkTests, UndoingAnEditWhichDeletedARouteRestoresItsPolarity) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.b, kRoute, kStrength);
	const auto original = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR
	                          ? Polarity::UNIPOLAR
	                          : Polarity::BIPOLAR;
	LinkedWorld::setPolarity(world.b.paramManager, kRoute, original);
	LinkedWorld::forgetUndo();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	LinkedWorld::cables(world.b.paramManager).setValueFromControl(0, world.stack(memory, world.b, kRoute));
	actionLogger.closeAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	LinkedWorld::undo();
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == original);
}

// A reset which neither deletes nor recreates a route needs no memory to rebuild patching, so with only enough for its
// undo record it resets a clip with an unchanged route as it does one without.
TEST(TrackLinkTests, AResetChangingNoRouteNeedsNoPatchingMemory) {
	for (bool has_route : {false, true}) {
		LinkedWorld world;
		if (has_route) {
			CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		}
		world.output.setTrackLink(false);
		LinkedWorld::forgetUndo();
		constexpr auto id = params::LOCAL_ENV_0_ATTACK;
		auto* attack = world.b.paramManager.getPatchedParamSet()->getClipValueStorage(id);
		const int32_t baseline = attack->getPresetValue();
		attack->setValue(baseline == 0 ? kStrength : 0);
		auto* action =
		    actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED, ActionOrigin::RESET_PARAM_VALUES);
		CHECK(action != nullptr);
		if (action == nullptr) {
			return;
		}
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.b,
		                                                             &world.b.paramManager);
		bool changed = false;
		parameter_test::failAllocationsAfter(1, 100);
		const Error result = world.b.paramManager.resetValuesAsAction(stack, *action, changed);
		parameter_test::resetAllocator();
		if (result != Error::NONE) {
			CHECK(result == Error::INSUFFICIENT_RAM);
			CHECK_FALSE(changed);
		}
		CHECK_TEXT(result == Error::NONE, has_route ? "with an unchanged route" : "without a route");
		CHECK(changed);
		CHECK_EQUAL(baseline, attack->getValue());
		if (has_route) {
			CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
		}
	}
}

// A song whose route polarities come before their strengths, as an edited or regenerated file can have, reads the
// same as one in the order the firmware writes.
TEST(TrackLinkTests, ReorderedBaselineFieldsKeepRoutePolarities) {
	std::string strengths;
	std::string polarities;
	{
		LinkedWorld world;
		saveUnipolarRouteMissingFromB(world);
		ObservedXmlWriter writer;
		world.sound.writePresetValuesToFile(writer);
		const auto field = [&](const char* name) {
			const auto start = writer.bytes.find(std::string("<") + name);
			CHECK(start != std::string::npos);
			const auto end = writer.bytes.find("/>", start);
			CHECK(end != std::string::npos);
			return writer.bytes.substr(start, end + 2 - start);
		};
		strengths = field("presetPatchCables");
		polarities = field("presetPatchCablePolarities");
	}
	for (bool reversed : {false, true}) {
		LinkedWorld world;
		std::string xml = reversed ? polarities + strengths : strengths + polarities;
		readSongBaselines(world, xml);
		CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
		CHECK_TEXT(world.sound.getPresetPatchCableValues().polarity(kRoute) == Polarity::UNIPOLAR,
		           reversed ? "polarities first" : "strengths first");
	}
}

// A live input, e.g. a learned CC, changes one parameter. Only its own resolved render value changes, so other playing
// clips, which may be on other tracks, don't resolve all of theirs again.
TEST(TrackLinkTests, ALiveInputUpdatesOnlyItsOwnResolvedValue) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	static_cast<void>(world.a.paramManager.patchedRenderValues());
	static_cast<void>(world.b.paramManager.patchedRenderValues());
	uint32_t version = parameter_value_epoch;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, p);
	lane->autoParam->setValueForLiveInput(kStrength, lane);
	CHECK_EQUAL(version, parameter_value_epoch);
	CHECK_EQUAL(kStrength, world.a.paramManager.patchedRenderValues().get(p));
	CHECK_EQUAL(kStrength, lane->autoParam->getCurrentValue());

	// An automated parameter's live value overrides its curve, which also changes only its own resolved value.
	CHECK(lane->autoParam->setNodeAtPos(0, kStrength, false) >= 0);
	CHECK(lane->autoParam->setNodeAtPos(8, 3 * kStrength, false) >= 0);
	// As the firmware does when a parameter gains automation, so the set's summary agrees with the curve.
	world.a.paramManager.getPatchedParamSet()->paramHasAutomationNow(world.a.paramManager.getPatchedParamSetSummary(),
	                                                                 p);
	lane->autoParam->grabValueFromPos(0, 16);
	static_cast<void>(world.a.paramManager.patchedRenderValues());
	static_cast<void>(world.b.paramManager.patchedRenderValues());
	version = parameter_value_epoch;
	lane->autoParam->setCurrentValueWithNoReversionOrRecording(lane, 2 * kStrength);
	CHECK_EQUAL(version, parameter_value_epoch);
	CHECK_EQUAL(2 * kStrength, world.a.paramManager.patchedRenderValues().get(p));
	CHECK_EQUAL(2 * kStrength, lane->autoParam->getCurrentValue());
}

// A live input to a route's strength updates only the strength its set resolved for that cable.
TEST(TrackLinkTests, ALiveInputToARouteUpdatesOnlyItsOwnResolvedStrength) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.a, kRoute, kStrength);
	static_cast<void>(world.b.paramManager.patchedRenderValues());
	auto& cables = LinkedWorld::cables(world.a.paramManager);
	const int32_t* resolved = cables.resolvedValueSlot(kRoute);
	CHECK(resolved != nullptr);
	if (resolved == nullptr) {
		return;
	}
	CHECK_EQUAL(kStrength, cables.patchCables[0].param.getValueForRender());
	const uint32_t version = parameter_value_epoch;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = routeLane(memory, world, world.a, kRoute);
	lane->autoParam->setValueForLiveInput(2 * kStrength, lane);
	CHECK_EQUAL(version, parameter_value_epoch);
	CHECK_EQUAL(2 * kStrength, *resolved);
}

// A reset deleting a clip's own route records its value alone, which keeps the route's polarity, so undo brings it back
// as it was. Only a zero-strength route, which restoring its value would delete again, needs an entry of its own.
TEST(TrackLinkTests, AResetDeletingARouteRecordsOnlyItsValue) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.addRoute(world.b, kRoute, kStrength);
	const auto original = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2) == Polarity::BIPOLAR
	                          ? Polarity::UNIPOLAR
	                          : Polarity::BIPOLAR;
	LinkedWorld::setPolarity(world.b.paramManager, kRoute, original);
	LinkedWorld::forgetUndo();
	Action* action = resetClip(world, world.b);
	CHECK(action != nullptr);
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	int32_t entries = 0;
	for (auto* cons = action != nullptr ? action->firstConsequence : nullptr; cons != nullptr; cons = cons->next) {
		entries += static_cast<int32_t>(cons->type == Consequence::RESET_PARAM_ENTRY);
	}
	CHECK_EQUAL(0, entries);
	LinkedWorld::undo();
	CHECK(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
	CHECK_EQUAL(kStrength, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getValue());
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == original);
	LinkedWorld::redo();
	CHECK_FALSE(LinkedWorld::hasRoute(world.b.paramManager, kRoute));
}

// A linked strength edit which leaves the baseline's polarity as it is doesn't restore it on undo, so undo leaves the
// polarity a later preset save gave it, which a reset recreating the route uses.
TEST(TrackLinkTests, UndoingAStrengthEditLeavesAPolaritySavedSince) {
	LinkedWorld world;
	{
		Output::CreatedRoutePolarity menu(Polarity::UNIPOLAR);
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	}
	LinkedWorld::forgetUndo();
	CHECK(world.setLinked(kRoute, 2 * kStrength) == Error::NONE);
	CHECK(world.sound.getPresetPatchCableValues().polarity(kRoute) == Polarity::UNIPOLAR);
	LinkedWorld::setPolarity(world.a.paramManager, kRoute, Polarity::BIPOLAR);
	{
		PresetSaveValues saved;
		DiscardingJsonSerializer writer;
		LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(writer, false);
		CHECK(world.output.captureSavedPreset(&world.song, &world.a, saved) == Error::NONE);
	}
	CHECK(world.sound.getPresetPatchCableValues().polarity(kRoute) == Polarity::BIPOLAR);
	LinkedWorld::undo();
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	world.output.setTrackLink(false);
	world.deleteRoute(world.b, kRoute);
	CHECK(resetClip(world, world.b) != nullptr);
	CHECK(LinkedWorld::polarity(world.b.paramManager, kRoute) == Polarity::BIPOLAR);
}

// Undo without memory to note the routes for redo leaves redo creating the route wherever it's missing. Redo gives the
// baseline back the polarity the edit chose first, so the routes it creates take it.
TEST(TrackLinkTests, RedoWithoutARouteSnapshotGivesCreatedRoutesTheChosenPolarity) {
	LinkedWorld world;
	const auto standard = PatchCable::getDefaultPolarity(PatchSource::LFO_GLOBAL_2);
	const auto selected = standard == Polarity::BIPOLAR ? Polarity::UNIPOLAR : Polarity::BIPOLAR;
	{
		Output::CreatedRoutePolarity menu(selected);
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	}
	for (auto* clip : world.clips()) {
		CHECK(LinkedWorld::polarity(clip->paramManager, kRoute) == selected);
	}
	parameter_test::failAllocationAfter(1 + (2 * 3));
	LinkedWorld::undo();
	parameter_test::resetAllocator();
	CHECK_EQUAL(0, world.linkedValue(kRoute));
	for (auto* clip : world.clips()) {
		CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, kRoute));
	}
	LinkedWorld::redo();
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK(world.sound.getPresetPatchCableValues().polarity(kRoute) == selected);
	for (auto* clip : world.clips()) {
		CHECK(LinkedWorld::hasRoute(clip->paramManager, kRoute));
		CHECK(LinkedWorld::polarity(clip->paramManager, kRoute) == selected);
	}
}

namespace {
// An unlinked clip's filter, automated from kStrength at the loop start to 3 * kStrength half way, read at pos.
ModelStackWithAutoParam* automatedFilter(std::array<char, MODEL_STACK_MAX_SIZE>& memory, LinkedWorld& world,
                                         uint32_t pos) {
	auto* lane = patchedLane(memory, world, world.a, params::LOCAL_LPF_FREQ);
	CHECK(lane->autoParam->setNodeAtPos(0, kStrength, false) >= 0);
	CHECK(lane->autoParam->setNodeAtPos(16, 3 * kStrength, false) >= 0);
	lane->autoParam->grabValueFromPos(pos, 32);
	return lane;
}
} // namespace

// MIDI Follow shows what the mod-encoder indicators do. During playback without Track Link that's an automated
// parameter's value playing, so a controller ring or motorised fader follows the automation.
TEST(TrackLinkTests, MidiFollowTracksTheValuePlayingDuringPlayback) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = automatedFilter(memory, world, 16);
	auto* filter = lane->paramCollection;
	CHECK_EQUAL(filter->getValueForControl(lane), filter->getValueForFollow(lane));
	std::optional<firmware_host::Playing> playing;
	playing.emplace(world.song);
	CHECK(filter->controlFollowsPlayingValue(lane));
	CHECK_EQUAL(3 * kStrength, filter->getValueForFollow(lane));
	lane->autoParam->grabValueFromPos(0, 32);
	CHECK_EQUAL(kStrength, filter->getValueForFollow(lane));
	playing.reset();
}

// A controller following the value playing moves the clip value, and so the curve over it, by as much as it moved, so
// its pickup works from where it shows the parameter.
TEST(TrackLinkTests, AFollowingControllerMovesTheCurveByItsOwnMovement) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = automatedFilter(memory, world, 16);
	auto* filter = lane->paramCollection;
	const int32_t clip_value = filter->getValueForControl(lane);
	std::optional<firmware_host::Playing> playing;
	playing.emplace(world.song);
	filter->setValueFromFollow((3 * kStrength) + (kStrength / 2), lane);
	CHECK_EQUAL((3 * kStrength) + (kStrength / 2), lane->autoParam->getCurrentValue());
	lane->autoParam->grabValueFromPos(0, 32);
	CHECK_EQUAL(kStrength + (kStrength / 2), lane->autoParam->getCurrentValue());
	playing.reset();
	CHECK_EQUAL(clip_value + (kStrength / 2), filter->getValueForControl(lane));
	CHECK(lane->autoParam->isAutomated());
}

// With Track Link a control edits the shared baseline, which MIDI Follow shows during playback too, as the indicators
// do.
TEST(TrackLinkTests, MidiFollowShowsTheSharedBaselineWithTrackLink) {
	LinkedWorld world;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = automatedFilter(memory, world, 16);
	auto* filter = lane->paramCollection;
	std::optional<firmware_host::Playing> playing;
	playing.emplace(world.song);
	CHECK_FALSE(filter->controlFollowsPlayingValue(lane));
	CHECK_EQUAL(filter->getValueForControl(lane), filter->getValueForFollow(lane));
	playing.reset();
}

// A template which changes none of the edited clip's cables, e.g. MPE on a sound without the cables it drops, only
// sets values, so needs no memory to rebuild its patching. One which drops a cable does.
TEST(TrackLinkTests, ATemplateChangingNoCableNeedsNoPatchingMemory) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	CHECK_EQUAL(0, world.a.paramManager.getPatchCableSet()->numPatchCables);
	{
		PatchingReservation reservation;
		parameter_test::failAllocationAfter(0);
		Error fits = deluge::soundTemplateFits(deluge::SoundTemplate::MPE, SynthMode::SUBTRACTIVE, stack, reservation);
		parameter_test::resetAllocator();
		CHECK(fits == Error::NONE);
	}
	world.addRoute(world.a, routeId(PatchSource::AFTERTOUCH, params::LOCAL_VOLUME), kStrength);
	{
		PatchingReservation reservation;
		parameter_test::failAllocationAfter(0);
		Error fits = deluge::soundTemplateFits(deluge::SoundTemplate::MPE, SynthMode::SUBTRACTIVE, stack, reservation);
		parameter_test::resetAllocator();
		CHECK(fits == Error::INSUFFICIENT_RAM);
	}
}

// The ADSR template adds the expression cables a sound lacks, each needing a free cable slot. On a clip with every slot
// used by other routes it shows too many patch cables and changes nothing, with Track Link off as on.
TEST(TrackLinkTests, ATemplateWithoutCableSlotsShowsTooManyPatchCables) {
	for (bool linked : {false, true}) {
		LinkedWorld world;
		world.output.setTrackLink(linked);
		world.fill(world.a);
		const std::vector<int32_t> before = LinkedWorld::routesOf(world.a.paramManager);
		bool lacks = false;
		for (auto [source, p, user_amount] : deluge::defaultExpressionCables(SynthMode::SUBTRACTIVE)) {
			lacks = lacks || !LinkedWorld::hasRoute(world.a.paramManager, routeId(source, p));
		}
		CHECK(lacks);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
		                                                             &world.a.paramManager);
		firmware_host::shownError() = Error::NONE;
		CHECK_FALSE(world.sound.applyTemplate(deluge::SoundTemplate::ADSR, stack));
		CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
		firmware_host::shownError() = Error::NONE;
		CHECK(LinkedWorld::routesOf(world.a.paramManager) == before);
	}
}

// The ADSR template adds the expression cables a sound lacks. On one with both, it changes no cable, so needs no
// memory to rebuild patching.
TEST(TrackLinkTests, ATemplateWhoseCablesAreAllThereNeedsNoPatchingMemory) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	for (auto [source, p, user_amount] : deluge::defaultExpressionCables(SynthMode::SUBTRACTIVE)) {
		world.addRoute(world.a, routeId(source, p), kStrength);
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	PatchingReservation reservation;
	parameter_test::failAllocationAfter(0);
	Error fits = deluge::soundTemplateFits(deluge::SoundTemplate::ADSR, SynthMode::SUBTRACTIVE, stack, reservation);
	parameter_test::resetAllocator();
	CHECK(fits == Error::NONE);
}

namespace {
// The routes switching into the physical mode adds (Sound::setupPhysicalPatching()), for the pluck on source 1 and the
// strike on source 2 that mode starts with (Sound::setSynthMode()): velocity to each exciter's hardness, and to the
// pluck's brightness (a strike's hardness is its brightness)
constexpr std::array kPhysicalRoutes{routeId(PatchSource::VELOCITY, params::LOCAL_OSC_A_PHASE_WIDTH),
                                     routeId(PatchSource::VELOCITY, params::LOCAL_OSC_B_PHASE_WIDTH),
                                     routeId(PatchSource::VELOCITY, params::LOCAL_OSC_A_WAVE_INDEX)};
constexpr int32_t kStrikeBrightness = routeId(PatchSource::VELOCITY, params::LOCAL_OSC_B_WAVE_INDEX);

// A synth switched into the physical mode as Sound::changeSynthMode() does from another mode, editing clip a: the mode,
// then the routes
Error switchToPhysical(LinkedWorld& world) {
	world.sound.setSynthMode(SynthMode::PHYSICAL, &world.song);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	return world.sound.setupPhysicalPatching(stack);
}
} // namespace

// Switching into the physical mode adds its velocity routes with Track Link to every clip sharing the sound, all or
// none: with another clip's slots all used, it shows too many patch cables and no clip gets any of them, the edited
// one included.
TEST(TrackLinkTests, PhysicalRoutesThatDontFitInALinkedClipGoInNone) {
	LinkedWorld world;
	world.fill(world.b);
	const std::vector<int32_t> a_before = LinkedWorld::routesOf(world.a.paramManager);
	const std::vector<int32_t> b_before = LinkedWorld::routesOf(world.b.paramManager);
	CHECK(switchToPhysical(world) == Error::TOO_MANY_PATCH_CABLES);
	for (InstrumentClip* clip : world.clips()) {
		for (int32_t id : kPhysicalRoutes) {
			CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, id));
		}
	}
	CHECK(LinkedWorld::routesOf(world.a.paramManager) == a_before);
	CHECK(LinkedWorld::routesOf(world.b.paramManager) == b_before);
}

// With room in every clip, each gets every route.
TEST(TrackLinkTests, PhysicalRoutesGoInEveryLinkedClip) {
	LinkedWorld world;
	CHECK(switchToPhysical(world) == Error::NONE);
	for (InstrumentClip* clip : world.clips()) {
		for (int32_t id : kPhysicalRoutes) {
			CHECK(LinkedWorld::hasRoute(clip->paramManager, id));
			// Unipolar whatever the default: velocity only ever adds to how hard and bright it is
			CHECK(clip->paramManager.getPatchCableSet()->routePolarity(id) == Polarity::UNIPOLAR);
		}
		CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, kStrikeBrightness));
	}
}

// Without Track Link, the edited clip alone gets them, unipolar too.
TEST(TrackLinkTests, PhysicalRoutesAreUnipolarWithoutTrackLink) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	CHECK(switchToPhysical(world) == Error::NONE);
	for (int32_t id : kPhysicalRoutes) {
		CHECK(LinkedWorld::hasRoute(world.a.paramManager, id));
		CHECK(world.a.paramManager.getPatchCableSet()->routePolarity(id) == Polarity::UNIPOLAR);
	}
}

// Switching into the physical mode leaves each resonator undamped (its modulator's pulse width at its menu's bottom)
// and at full level (its modulator's level at 50), with Track Link in every clip sharing the sound, and without it in
// the edited one
TEST(TrackLinkTests, PhysicalResonatorsStartUndampedAtFullLevel) {
	constexpr std::array kDamping{params::LOCAL_MODULATOR_0_PHASE_WIDTH, params::LOCAL_MODULATOR_1_PHASE_WIDTH};
	constexpr std::array kLevel{params::LOCAL_MODULATOR_0_VOLUME, params::LOCAL_MODULATOR_1_VOLUME};
	for (const bool linked : {true, false}) {
		LinkedWorld world;
		world.output.setTrackLink(linked);
		CHECK(switchToPhysical(world) == Error::NONE);
		for (InstrumentClip* clip : world.clips()) {
			if (!linked && clip != &world.a) {
				continue;
			}
			for (const int32_t p : kDamping) {
				CHECK_EQUAL(std::numeric_limits<int32_t>::min(), clip->paramManager.getPatchedValueForRender(p));
			}
			for (const int32_t p : kLevel) {
				CHECK_EQUAL(std::numeric_limits<int32_t>::max(), clip->paramManager.getPatchedValueForRender(p));
			}
		}
	}
}

namespace {
// The stack the synth's menu edits it through, in clip a
ModelStackWithThreeMainThings* stackForClipA(LinkedWorld& world, std::array<char, MODEL_STACK_MAX_SIZE>& memory) {
	return setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                      &world.a.paramManager);
}
} // namespace

// Sound::changeSynthMode() switches a sound into the physical mode and adds that mode's velocity cables, in one call.
TEST(TrackLinkTests, ChangingIntoThePhysicalModeAddsItsVelocityCables) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	CHECK(world.sound.synthMode == SynthMode::SUBTRACTIVE);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = stackForClipA(world, memory);
	CHECK(world.sound.changeSynthMode(SynthMode::PHYSICAL, stack->song, stack) == Error::NONE);
	CHECK(world.sound.synthMode == SynthMode::PHYSICAL);
	for (int32_t id : kPhysicalRoutes) {
		CHECK(LinkedWorld::hasRoute(world.a.paramManager, id));
	}
}

// A sound with no params here, such as a kit drum with no row in the clip, gets the mode and no cables.
TEST(TrackLinkTests, ChangingIntoThePhysicalModeWithNoParamsHereChangesOnlyTheMode) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	const std::vector<int32_t> before = LinkedWorld::routesOf(world.a.paramManager);
	CHECK(world.sound.changeSynthMode(SynthMode::PHYSICAL, &world.song, nullptr) == Error::NONE);
	CHECK(world.sound.synthMode == SynthMode::PHYSICAL);
	CHECK(LinkedWorld::routesOf(world.a.paramManager) == before);
}

// A sound already in the physical mode keeps the cables it has: the user deleted the velocity ones, and choosing the
// mode again doesn't bring them back.
TEST(TrackLinkTests, ChangingFromThePhysicalModeToItselfAddsNothing) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	CHECK(switchToPhysical(world) == Error::NONE);
	for (int32_t id : kPhysicalRoutes) {
		world.deleteRoute(world.a, id);
	}
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = stackForClipA(world, memory);
	CHECK(world.sound.changeSynthMode(SynthMode::PHYSICAL, stack->song, stack) == Error::NONE);
	CHECK(world.sound.synthMode == SynthMode::PHYSICAL);
	for (int32_t id : kPhysicalRoutes) {
		CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, id));
	}
}

// Only entering the physical mode adds its cables: a switch into another mode leaves the routes as they were.
TEST(TrackLinkTests, ChangingIntoAnotherModeAddsNoPhysicalCables) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	CHECK(world.sound.synthMode == SynthMode::SUBTRACTIVE);
	const std::vector<int32_t> before = LinkedWorld::routesOf(world.a.paramManager);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = stackForClipA(world, memory);
	CHECK(world.sound.changeSynthMode(SynthMode::VIRTUAL_ANALOG, stack->song, stack) == Error::NONE);
	CHECK(world.sound.synthMode == SynthMode::VIRTUAL_ANALOG);
	CHECK(LinkedWorld::routesOf(world.a.paramManager) == before);
}

// Leaving the physical mode takes its cables and params with it, with Track Link in every clip sharing the sound, and
// without it in the edited one: a resonator's full level would be full modulation in FM. The sound's other cables stay.
TEST(TrackLinkTests, LeavingThePhysicalModeLeavesNoneOfItsPatching) {
	// Linked on entering and not on leaving is as a preset saved in the physical mode, its cables being the preset's
	for (const auto [linked_entering, linked_leaving] :
	     {std::pair{true, true}, std::pair{false, false}, std::pair{true, false}}) {
		for (const SynthMode next : {SynthMode::SUBTRACTIVE, SynthMode::FM, SynthMode::VIRTUAL_ANALOG}) {
			LinkedWorld world;
			world.output.setTrackLink(linked_entering);
			world.addRoute(world.a, kRoute, kStrength);
			const std::vector<int32_t> before = LinkedWorld::routesOf(world.a.paramManager);
			std::array<char, MODEL_STACK_MAX_SIZE> memory{};
			auto* stack = stackForClipA(world, memory);
			CHECK(world.sound.changeSynthMode(SynthMode::PHYSICAL, stack->song, stack) == Error::NONE);
			world.output.setTrackLink(linked_leaving);
			stack = stackForClipA(world, memory);
			CHECK(world.sound.changeSynthMode(next, stack->song, stack) == Error::NONE);
			CHECK(LinkedWorld::routesOf(world.a.paramManager) == before);
			for (InstrumentClip* clip : world.clips()) {
				if (clip != &world.a && !linked_leaving) {
					continue;
				}
				for (int32_t id : kPhysicalRoutes) {
					CHECK_FALSE(LinkedWorld::hasRoute(clip->paramManager, id));
				}
				for (const int32_t p : {params::LOCAL_MODULATOR_0_VOLUME, params::LOCAL_MODULATOR_1_VOLUME}) {
					CHECK_EQUAL(std::numeric_limits<int32_t>::min(), clip->paramManager.getPatchedValueForRender(p));
				}
				for (const int32_t p : {params::LOCAL_MODULATOR_0_PHASE_WIDTH, params::LOCAL_MODULATOR_1_PHASE_WIDTH}) {
					CHECK_EQUAL(0, clip->paramManager.getPatchedValueForRender(p));
				}
			}
		}
	}
}

// A physical sound's modulators are its resonators: their level, tone or structure, and pitch act at every value, so
// they take cables at their defaults, where the virtual analog mode's warpers, silent at a level of 0, only offer them.
TEST(TrackLinkTests, PhysicalResonatorsTakeCablesAtTheirDefaults) {
	LinkedWorld world;
	constexpr std::array kResonatorParams{
	    params::LOCAL_MODULATOR_0_VOLUME, params::LOCAL_MODULATOR_0_FEEDBACK, params::LOCAL_MODULATOR_0_PITCH_ADJUST,
	    params::LOCAL_MODULATOR_1_VOLUME, params::LOCAL_MODULATOR_1_FEEDBACK, params::LOCAL_MODULATOR_1_PITCH_ADJUST};
	world.sound.setSynthMode(SynthMode::VIRTUAL_ANALOG, &world.song);
	for (int32_t p : kResonatorParams) {
		CHECK(world.sound.maySourcePatchToParam(PatchSource::LFO_GLOBAL_1, p, &world.a.paramManager)
		      == PatchCableAcceptance::EDITABLE);
	}
	world.sound.setSynthMode(SynthMode::PHYSICAL, &world.song);
	for (int32_t p : kResonatorParams) {
		CHECK(world.sound.maySourcePatchToParam(PatchSource::LFO_GLOBAL_1, p, &world.a.paramManager)
		      == PatchCableAcceptance::ALLOWED);
	}
}

// The sample and DX7 templates change the sound's oscillators and filters, which every clip sharing it rebuilds its
// patching for. Without memory for another clip's rebuild, the template refuses before changing anything, rather than
// applying and leaving that clip without its patching, with Track Link off as on: each allocation fails in turn, and
// the template either applies with every clip's patching built or doesn't apply.
TEST(TrackLinkTests, ASampleTemplateReservesThePatchingOfEveryClip) {
	for (bool linked : {false, true}) {
		for (size_t successful = 0;; ++successful) {
			LinkedWorld world;
			world.output.setTrackLink(linked);
			world.addRoute(world.b, routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_PAN), kStrength);
			PatchCableSet& a = LinkedWorld::cables(world.a.paramManager);
			PatchCableSet& b = LinkedWorld::cables(world.b.paramManager);
			const int32_t a_before = a.numPatchCables;
			const int32_t b_before = b.numPatchCables;
			std::array<char, MODEL_STACK_MAX_SIZE> memory{};
			auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound,
			                                                             &world.a, &world.a.paramManager);
			const size_t before = parameter_test::allocationAttempts();
			parameter_test::failAllocationAfter(successful);
			const bool applied = world.sound.applyTemplate(deluge::SoundTemplate::SAMPLE, stack);
			const bool failed_one = parameter_test::allocationAttempts() - before > successful;
			parameter_test::resetAllocator();
			firmware_host::shownError() = Error::NONE;
			if (applied) {
				CHECK(b.numPatchCables > 0);
				CHECK(b.destinations[GLOBALITY_LOCAL] != nullptr);
			}
			else {
				CHECK_EQUAL(a_before, a.numPatchCables);
				CHECK_EQUAL(b_before, b.numPatchCables);
				CHECK(b.destinations[GLOBALITY_LOCAL] != nullptr);
			}
			if (!failed_one) {
				CHECK(applied);
				break;
			}
		}
	}
}

// A linked edit which fails, here without a cable slot in a clip lacking the route, shows too many patch cables and
// leaves the strength as it was. The automation editor and the gold knobs show, and send MIDI feedback for, the
// strength the route has, not the one asked for.
TEST(TrackLinkTests, AFailedLinkedEditShowsTheStrengthTheRouteHas) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.b, kRoute);
	world.fill(world.b);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto& cables = LinkedWorld::cables(world.a.paramManager);
	auto* lane = cables.getAutoParamFromId(world.stack(memory, world.a, kRoute), false);
	CHECK(lane->autoParam != nullptr);
	const int32_t actual = cables.paramValueToKnobPos(kStrength, lane);
	firmware_host::shownError() = Error::NONE;
	cables.setValueFromControl(cables.knobPosToParamValue(actual + 1, lane), lane);
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	firmware_host::shownError() = Error::NONE;
	CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
	CHECK_EQUAL(actual, cables.knobPosForFollow(lane));
}

// An edit turning an unlinked route down to zero deletes it, moving another cable into its slot. During playback its
// knob position is zero, not the value the automated cable now in its slot plays.
TEST(TrackLinkTests, AnEditWhichDeletedARouteShowsZero) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	const int32_t other = otherRoute(0);
	world.addRoute(world.a, kRoute, kStrength);
	world.addRoute(world.a, other, 2 * kStrength);
	auto& cables = LinkedWorld::cables(world.a.paramManager);
	CHECK(cables.getParam(other)->setNodeAtPos(0, 2 * kStrength, false) >= 0);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = cables.getAutoParamFromId(world.stack(memory, world.a, kRoute), false);
	CHECK(lane->autoParam != nullptr);
	cables.setValueFromControl(0, lane);
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	std::optional<firmware_host::Playing> playing;
	playing.emplace(world.song);
	const int32_t shown = cables.knobPosForFollow(lane);
	playing.reset();
	CHECK_EQUAL(cables.paramValueToKnobPos(0, lane), shown);
}

// Deleting arranger time after the song's last automation step but one leaves that step alone. It holds its value over
// the passage before the cut: deleting it too would expose the song value under it.
TEST(TrackLinkTests, DeletingArrangerTimeKeepsTheStepBeforeTheCut) {
	LinkedWorld world;
	auto* set = world.a.paramManager.getUnpatchedParamSet();
	set->kind = Kind::UNPATCHED_GLOBAL;
	constexpr auto id = params::UNPATCHED_VOLUME;
	auto& param = set->params[id];
	auto* summary = world.a.paramManager.getUnpatchedParamSetSummary();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager)
	                  ->addParamCollectionSummary(summary);
	set->getClipValueStorage(id)->setValue(0);
	CHECK(param.setNodeAtPos(0, 100, false) >= 0);
	CHECK(param.setNodeAtPos(24, 200, false) >= 0);
	set->paramHasAutomationNow(summary, id);
	param.grabValueFromPos(4, 32);
	CHECK_EQUAL(100, param.getCurrentValue());
	set->deleteTime(stack, 16, 16);
	LONGS_EQUAL(100, param.getValueAtPos(4, 16));
}

// A linked edit sent while a song is written, between two clips' writes, leaves both clips saved at the same offset
// from the baseline, as they have in the song: it waits for the write, so the song writes the baseline, and each clip
// against it, as at the start.
TEST(TrackLinkTests, ALinkedEditDuringASongSaveKeepsClipsSavedTogether) {
	std::string baseline_xml;
	std::string clip_a;
	std::string clip_b;
	{
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		LearnedKnobs midi(world);
		midi.learnRoute(1, kRoute);
		const uint8_t doubled = LearnedKnobs::at(strengthPosition(world, 2 * kStrength));
		Output::SongWrite writing(&world.song);
		ObservedXmlWriter baseline;
		world.sound.writePresetValuesToFile(baseline);
		baseline_xml = baseline.bytes;
		ObservedXmlWriter a;
		ObservedXmlWriter b;
		LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(a, true);
		midi.send(1, doubled);
		LinkedWorld::cables(world.b.paramManager).writePatchCablesToFile(b, true);
		LONGS_EQUAL(0, LinkedWorld::cables(world.a.paramManager).getClipValueStorage(kRoute)->getOffset());
		LONGS_EQUAL(0, LinkedWorld::cables(world.b.paramManager).getClipValueStorage(kRoute)->getOffset());
		clip_a = a.bytes;
		clip_b = b.bytes;
	}
	LinkedWorld after;
	readSongBaselines(after, baseline_xml);
	auto read_clip = [&](InstrumentClip& clip, std::string& xml) {
		XMLDeserializer reader;
		reader.fileClusterBuffer = xml.data();
		reader.fileReadBufferCurrentPos = 0;
		reader.currentReadBufferEndPos = static_cast<int32_t>(xml.size());
		STRCMP_EQUAL("patchCables", reader.readNextTagOrAttributeName());
		LinkedWorld::cables(clip.paramManager).readPatchCablesFromFile(reader, 32);
		CHECK(after.sound.bindPresetValues(&clip.paramManager));
	};
	read_clip(after.a, clip_a);
	read_clip(after.b, clip_b);
	LONGS_EQUAL(LinkedWorld::cables(after.a.paramManager).getClipValueStorage(kRoute)->getOffset(),
	            LinkedWorld::cables(after.b.paramManager).getClipValueStorage(kRoute)->getOffset());
}

// A MIDI CC string this firmware doesn't read leaves the CC as it was, including the value its automation plays.
TEST(TrackLinkTests, AnUnreadableMidiValueLeavesItsCcAlone) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	InstrumentClip& clip = firmware.addClip(output);
	auto* ccs = clip.paramManager.getMIDIParamCollection();
	auto* entry = ccs->params.getOrCreateParamFromCC(74);
	CHECK(entry != nullptr);
	if (entry == nullptr) {
		return;
	}
	entry->clipValue.setValue(50);
	CHECK(entry->param.setNodeAtPos(0, 90, false) >= 0);
	CHECK(entry->param.setNodeAtPos(16, 100, false) >= 0);
	entry->param.grabValueFromPos(0, 32);
	LONGS_EQUAL(90, entry->param.getCurrentValue());
	MemoryDeserializer input;
	input.bytes = "2:00000000";
	CHECK(ccs->readLayeredParam(entry->param, input, 32) == Error::FILE_UNSUPPORTED);
	auto observed = entry->param.getCurrentValue();
	entry->param.deleteAutomationBasicForSetup();
	LONGS_EQUAL(90, observed);
}

// Nudging a step over the loop's end onto the only other step leaves a single step holding the nudged value, rather
// than an empty curve exposing the clip value under it.
TEST(TrackLinkTests, NudgingAStepOverTheLoopEndOntoTheOtherKeepsItsValue) {
	LinkedWorld world;
	auto* set = world.a.paramManager.getPatchedParamSet();
	constexpr auto id = params::LOCAL_LPF_FREQ;
	auto& param = set->params[id];
	auto* summary = world.a.paramManager.getPatchedParamSetSummary();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	set->getClipValueStorage(id)->setValue(0);
	CHECK(param.setNodeAtPos(0, 100, false) >= 0);
	CHECK(param.setNodeAtPos(31, 200, false) >= 0);
	set->paramHasAutomationNow(summary, id);
	param.grabValueFromPos(31, 32);
	LONGS_EQUAL(200, param.getCurrentValue());
	world.a.paramManager.nudgeAutomationHorizontallyAtPos(31, 1, 32, nullptr, stack, true, true);
	LONGS_EQUAL(200, param.getValueAtPos(0, 32));
}

// A CC read from a song saved before layers is sent on the first playback after loading, as one read from the current
// format is, even where its first value is unchanged: what an external synth last received is unknown.
TEST(TrackLinkTests, AnOlderSongsCcIsSentOnTheFirstPlay) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	InstrumentClip& clip = firmware.addClip(output);
	auto* ccs = clip.paramManager.getMIDIParamCollection();
	auto* entry = ccs->params.getOrCreateParamFromCC(74);
	CHECK(entry != nullptr);
	if (entry == nullptr) {
		return;
	}
	MemoryDeserializer input;
	// The old song stores the current value, then two absolute steps and their positions.
	input.bytes = "0x1000000010000000000000002000000000000010";
	// InstrumentClip::readMIDIParamsFromFile reads a CC's legacy 'value' through its collection.
	CHECK(ccs->readLegacyParam(entry->param, input, 32) == Error::NONE);
	CHECK(entry->param.isAutomated());
	LONGS_EQUAL(entry->param.getCurrentValue(), entry->param.getValueAtPos(0, 32));
	const bool sends_unchanged = ccs->sendsEveryValueOnPlay();
	entry->param.deleteAutomationBasicForSetup();
	CHECK(sends_unchanged);
}

// A linked clear sent while a song is written waits for the write to finish, so a clip written after it still has the
// route, saved with the strength every other clip has. The clear then applies.
TEST(TrackLinkTests, ALinkedClearDuringASongSaveKeepsTheRouteInEveryClip) {
	std::string baseline_xml;
	std::string clip_a;
	std::string clip_b;
	{
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		LearnedKnobs midi(world);
		midi.learnRoute(1, kRoute);
		const uint8_t cleared = LearnedKnobs::at(strengthPosition(world, 0));
		Output::SongWrite writing(&world.song);
		ObservedXmlWriter baseline;
		ObservedXmlWriter a;
		ObservedXmlWriter b;
		world.sound.writePresetValuesToFile(baseline);
		LinkedWorld::cables(world.a.paramManager).writePatchCablesToFile(a, true);
		midi.send(1, cleared);
		LinkedWorld::cables(world.b.paramManager).writePatchCablesToFile(b, true);
		baseline_xml = baseline.bytes;
		clip_a = a.bytes;
		clip_b = b.bytes;
	}
	LinkedWorld after;
	readSongBaselines(after, baseline_xml);
	auto load = [&](InstrumentClip& clip, std::string& xml) {
		if (!xml.empty()) {
			XMLDeserializer reader;
			reader.fileClusterBuffer = xml.data();
			reader.fileReadBufferCurrentPos = 0;
			reader.currentReadBufferEndPos = static_cast<int32_t>(xml.size());
			STRCMP_EQUAL("patchCables", reader.readNextTagOrAttributeName());
			LinkedWorld::cables(clip.paramManager).readPatchCablesFromFile(reader, 32);
		}
		CHECK(after.sound.bindPresetValues(&clip.paramManager));
		auto* value = LinkedWorld::cables(clip.paramManager).getClipValueStorage(kRoute);
		return value ? value->getValue() : 0;
	};
	auto strength_a = load(after.a, clip_a);
	auto strength_b = load(after.b, clip_b);
	LONGS_EQUAL(kStrength, after.linkedValue(kRoute));
	LONGS_EQUAL(strength_a, strength_b);
}

// Linked edits sent while a song is written can't give a cleared route's baseline slot to another route before the
// song writes it: they wait, and the song saves each route with its own strength.
TEST(TrackLinkTests, ASongSaveKeepsEachBaselineSlotsRoute) {
	const int32_t replacement = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	std::string xml;
	{
		LinkedWorld world;
		CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		for (int i = 0; world.sound.getPresetPatchCableValues().count < kMaxNumPatchCables; ++i) {
			CHECK(world.setLinked(otherRoute(i), kStrength) == Error::NONE);
		}
		LearnedKnobs midi(world);
		midi.learnRoute(1, kRoute);
		midi.learnRoute(2, replacement);
		const uint8_t cleared = LearnedKnobs::at(strengthPosition(world, 0));
		const uint8_t halved = LearnedKnobs::at(strengthPosition(world, kStrength / 2));
		Output::SongWrite writing(&world.song);
		midi.send(1, cleared);
		midi.send(2, halved);
		ObservedXmlWriter writer;
		world.sound.writePresetValuesToFile(writer);
		xml = writer.bytes;
	}
	LinkedWorld after;
	readSongBaselines(after, xml);
	LONGS_EQUAL(0, after.linkedValue(replacement));
	LONGS_EQUAL(kStrength, after.linkedValue(kRoute));
}

// A controller following a curve pushed past the range sets the clip value under it from the curve's whole offset, so
// sending the same value again doesn't move it further.
TEST(TrackLinkTests, AFollowingControllerSettingTheSameValueAgainChangesNothing) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, params::LOCAL_LPF_FREQ);
	auto* set = lane->paramCollection;
	auto* clip = set->getClipValueStorage(lane->paramId);
	clip->setValue(kStrength);
	CHECK(lane->autoParam->setNodeAtPos(0, INT32_MAX, false) >= 0);
	clip->setValue(2 * kStrength);
	lane->autoParam->grabValueFromPos(0, 32);
	LONGS_EQUAL(INT32_MAX, lane->autoParam->getCurrentValue());
	const int32_t target = set->knobPosToParamValue(62, lane);
	std::optional<firmware_host::Playing> playing;
	playing.emplace(world.song);
	set->setValueFromFollow(target, lane);
	int32_t reported = set->getValueForFollow(lane);
	const int32_t first = clip->getValue();
	// An absolute controller sending CC 126 again reaches setValueFromFollow while its position differs.
	if (set->paramValueToKnobPos(reported, lane) != 62) {
		set->setValueFromFollow(target, lane);
	}
	const int32_t second = clip->getValue();
	playing.reset();
	LONGS_EQUAL(first, second);
	LONGS_EQUAL(target, reported);
}

// While another clip plays, a selected clip which isn't playing shows, and takes, its clip value, not the value its
// curve last played.
TEST(TrackLinkTests, MidiFollowShowsAClipNotPlayingAtItsClipValue) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.makeActive(&world.b);
	world.a.activeIfNoSolo = false;
	world.b.activeIfNoSolo = true;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = automatedFilter(memory, world, 16);
	const auto clip_value = lane->paramCollection->getValueForControl(lane);
	CHECK_FALSE(world.a.isActiveOnOutput());
	std::optional<firmware_host::Playing> playing;
	playing.emplace(world.song);
	auto* filter = lane->paramCollection;
	auto shown = filter->getValueForFollow(lane);
	const auto target = filter->knobPosToParamValue(25, lane);
	filter->setValueFromFollow(target, lane);
	auto stored = filter->getValueForControl(lane);
	playing.reset();
	world.makeActive(nullptr);
	LONGS_EQUAL(target, stored);
	LONGS_EQUAL(clip_value, shown);
}

// A linked edit sent while a song is written, which would change a route's strength and its baseline's polarity, leaves
// the song saving both as they were. It applies once the song is written.
TEST(TrackLinkTests, ASongSaveKeepsARoutesStrengthAndPolarityAsTheyWere) {
	std::string xml;
	{
		LinkedWorld world;
		saveUnipolarRouteMissingFromB(world);
		{
			LearnedKnobs midi(world);
			midi.learnRoute(1, kRoute);
			const uint8_t doubled = LearnedKnobs::at(strengthPosition(world, 2 * kStrength));
			Output::SongWrite writing(&world.song);
			midi.send(1, doubled);
			CHECK_EQUAL(kStrength, world.linkedValue(kRoute));
			ObservedXmlWriter writer;
			world.sound.writePresetValuesToFile(writer);
			xml = writer.bytes;
		}
		CHECK_EQUAL(2 * kStrength, world.linkedValue(kRoute));
	}
	LinkedWorld after;
	readSongBaselines(after, xml);
	LONGS_EQUAL(kStrength, after.linkedValue(kRoute));
	CHECK(after.sound.getPresetPatchCableValues().polarity(kRoute) == Polarity::UNIPOLAR);
}

// Deleting arranger time over every automation step keeps one, holding the value the passage after the cut played,
// rather than leaving the song value under the curve.
TEST(TrackLinkTests, DeletingArrangerTimeOverEveryStepKeepsTheValueAfterTheCut) {
	LinkedWorld world;
	auto& manager = world.song.paramManager;
	CHECK(manager.setupUnpatched() == Error::NONE);
	auto* set = manager.getUnpatchedParamSet();
	set->kind = Kind::UNPATCHED_GLOBAL;
	auto* owner = &world.song.globalEffectable;
	CHECK(owner->bindPresetValues(&manager));
	constexpr auto id = params::UNPATCHED_VOLUME;
	auto& param = set->params[id];
	auto* summary = manager.getUnpatchedParamSetSummary();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, owner, &world.song, &manager)
	        ->addParamCollectionSummary(summary);
	set->getClipValueStorage(id)->setValue(0);
	CHECK(param.setNodeAtPos(0, 100, false) >= 0);
	CHECK(param.setNodeAtPos(8, 200, false) >= 0);
	set->paramHasAutomationNow(summary, id);
	param.grabValueFromPos(20, 32);
	LONGS_EQUAL(200, param.getCurrentValue());
	LONGS_EQUAL(200, param.getValueAtPos(20, 32));
	set->deleteTime(stack, 0, 16);
	LONGS_EQUAL(200, param.getValueAtPos(4, 16));
}

// Deleting arranger time through the song's last automation step, with an earlier one left, keeps both passages: the
// one before the cut plays the earlier step, and the one after it the step which was cut, now at the cut point. What
// plays before the first step, which is the last step's value, stays too.
TEST(TrackLinkTests, DeletingArrangerTimeThroughTheLastStepKeepsTheValueAfterTheCut) {
	for (int32_t first : {0, 8}) {
		LinkedWorld world;
		auto& manager = world.song.paramManager;
		CHECK(manager.setupUnpatched() == Error::NONE);
		auto* set = manager.getUnpatchedParamSet();
		set->kind = Kind::UNPATCHED_GLOBAL;
		auto* owner = &world.song.globalEffectable;
		CHECK(owner->bindPresetValues(&manager));
		constexpr auto id = params::UNPATCHED_VOLUME;
		auto& param = set->params[id];
		auto* summary = manager.getUnpatchedParamSetSummary();
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, owner, &world.song, &manager)
		        ->addParamCollectionSummary(summary);
		set->getClipValueStorage(id)->setValue(0);
		CHECK(param.setNodeAtPos(first, 100, false) >= 0);
		CHECK(param.setNodeAtPos(24, 200, false) >= 0);
		set->paramHasAutomationNow(summary, id);
		param.grabValueFromPos(36, 96);
		LONGS_EQUAL(200, param.getValueAtPos(36, 96));
		LONGS_EQUAL(first == 0 ? 100 : 200, param.getValueAtPos(4, 96));
		// Ticks 16 to 31 go, so what played at tick 36 is at tick 20.
		set->deleteTime(stack, 16, 16);
		LONGS_EQUAL(2, param.nodeCount());
		LONGS_EQUAL(first == 0 ? 100 : 200, param.getValueAtPos(4, 80));
		LONGS_EQUAL(100, param.getValueAtPos(12, 80));
		LONGS_EQUAL(200, param.getValueAtPos(16, 80));
		LONGS_EQUAL(200, param.getValueAtPos(20, 80));
	}
}

// Recording a knob turn into an automated parameter inserts and deletes nodes on every event. A node edit leaves the
// curve's current offset alone, so it changes no value: only the recorded parameter's resolved value moves, and the
// other collections of the song keep theirs, rather than every clip resolving all its values again on each event.
TEST(TrackLinkTests, RecordingAutomationLeavesOtherCollectionsResolved) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.a.armedForRecording = true;
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, p);
	CHECK(lane->autoParam->setNodeAtPos(0, kStrength, false) >= 0);
	CHECK(lane->autoParam->setNodeAtPos(24, 2 * kStrength, false) >= 0);
	world.a.paramManager.getPatchedParamSet()->paramHasAutomationNow(world.a.paramManager.getPatchedParamSetSummary(),
	                                                                 p);
	lane->autoParam->grabValueFromPos(0, 32);

	std::optional<firmware_host::Playing> playing;
	playing.emplace(world.song, 2205);
	playbackHandler.recording = RecordingMode::NORMAL;
	playbackHandler.ticksLeftInCountIn = 0;
	// 8820 samples to clear after a recorded value / 2205 samples a tick: 4 ticks of a 32-tick loop.

	static_cast<void>(world.a.paramManager.patchedRenderValues());
	static_cast<void>(world.b.paramManager.patchedRenderValues());
	// The first event of the action records the curve for undo, whose copy announces itself.
	lane->autoParam->setValueForLiveInput(kStrength, lane, 0);
	const uint32_t version = parameter_value_epoch;
	const int32_t nodes = lane->autoParam->nodeCount();
	for (int32_t i = 1; i < 16; ++i) {
		lane = patchedLane(memory, world, world.a, p);
		lane->autoParam->setValueForLiveInput(kStrength + (i * 4096), lane, i);
		CHECK_EQUAL(kStrength + (i * 4096), world.a.paramManager.patchedRenderValues().get(p));
	}
	LONGS_EQUAL(version, parameter_value_epoch);
	CHECK(lane->autoParam->nodeCount() > nodes);
	playing.reset();
	playbackHandler.recording = RecordingMode::OFF;
	LinkedWorld::forgetUndo();
	world.a.paramManager.getPatchedParamSet()->params[p].deleteAutomationBasicForSetup();
}

// An interpolating parameter played through ParamSet::tickSamples(), the path rendering uses, holds its ramp in the
// collection: each tick adds the step to the resolved render value. It follows the arithmetic the curve defines
// through a control's edit of the clip value and a linked edit of the baseline made mid-ramp, and no tick allocates:
// the step array came with the automation.
TEST(TrackLinkTests, AHeldRampFollowsTheCurveThroughEditsWithoutAllocating) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	// The synth's volume, which a new synth starts at zero (Sound::initParams()).
	constexpr int32_t p = params::LOCAL_VOLUME;
	auto* patched = world.a.paramManager.getPatchedParamSet();
	// A ramp from 0 at tick 0 to kStrength at tick 16.
	CHECK(patched->params[p].setNodeAtPos(0, 0, true) >= 0);
	CHECK(patched->params[p].setNodeAtPos(16, kStrength, true) >= 0);
	patched->paramHasAutomationNow(world.a.paramManager.getPatchedParamSetSummary(), p);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	world.a.lastProcessedPos = 0;
	world.a.paramManager.setPlayPos(0, stack, false);
	world.a.paramManager.processCurrentPos(stack, 0, false);
	const int32_t* slot = patched->resolvedValueSlot(p);
	CHECK(slot != nullptr);
	if (slot == nullptr) {
		return;
	}
	constexpr uint32_t kInverse = uint32_t{1} << 20;
	constexpr int32_t kSamples = 128;
	// Half the distance over 16 ticks, a half tick.
	const int64_t step = automationSampleIncrement(int64_t{1} << 23, kInverse, kSamples);
	CHECK_EQUAL(1572864, step);
	// The tempo's inverse, which rendering ticks interpolation by (Song::setTempoFromNumSamples()).
	world.song.divideByTimePerTimerTick = static_cast<int32_t>(kInverse);
	// The first read resolves the collection; later ones are one load.
	CHECK_EQUAL(0, world.a.paramManager.patchedRenderValues().get(p));
	const size_t allocations = parameter_test::allocationAttempts();
	int64_t expected = 0;
	for (int32_t i = 0; i < 20; ++i) {
		world.a.paramManager.tickSamples(kSamples, stack);
		expected += step;
		LONGS_EQUAL(expected, *slot);
	}
	LONGS_EQUAL(allocations, parameter_test::allocationAttempts());

	// A control's edit of the clip value mid-ramp moves the curve with it.
	constexpr int32_t kClipShift = 1 << 20;
	ClipParamValue* clip = patched->getClipValueStorage(p);
	clip->setValueForOwner(clip->getValue() + kClipShift);
	patched->clipValueChanged(
	    stack->addParamCollectionAndId(patched, world.a.paramManager.getPatchedParamSetSummary(), p)
	        ->addAutoParam(&patched->params[p]));
	expected += kClipShift;
	LONGS_EQUAL(expected, *slot);
	for (int32_t i = 0; i < 5; ++i) {
		world.a.paramManager.tickSamples(kSamples, stack);
		expected += step;
		LONGS_EQUAL(expected, *slot);
	}

	// A baseline change mid-ramp, as a linked edit from another clip makes, moves it too, at the next render read.
	constexpr int32_t kBaselineShift = 1 << 21;
	const int32_t baseline = world.sound.getPresetValue(Kind::PATCHED, p);
	CHECK(world.output.setPresetParameter(&world.song, &world.sound, Kind::PATCHED, p, baseline + kBaselineShift)
	      == Error::NONE);
	expected += kBaselineShift;
	LONGS_EQUAL(expected, world.a.paramManager.patchedRenderValues().get(p));
	for (int32_t i = 0; i < 5; ++i) {
		world.a.paramManager.tickSamples(kSamples, stack);
		expected += step;
		LONGS_EQUAL(expected, *slot);
	}
#ifdef PARAMETER_RESOLVED_VERIFY
	// A build which verifies every render read leaves a held ramp held, so ticks with a read between them advance it
	// as ticks alone do, and each is checked against its curve.
	const uint32_t held_ticks = parameterVerifyRampTicks;
	const uint32_t held_reads = parameterVerifyHeldReads;
	const uint32_t mismatches = parameterVerifyMismatches;
	world.a.paramManager.tickSamples(kSamples, stack);
	expected += step;
	for (int32_t i = 0; i < 10; ++i) {
		LONGS_EQUAL(expected, world.a.paramManager.patchedRenderValues().get(p));
		world.a.paramManager.tickSamples(kSamples, stack);
		expected += step;
	}
	LONGS_EQUAL(11, parameterVerifyRampTicks - held_ticks);
	LONGS_EQUAL(10, parameterVerifyHeldReads - held_reads);
	LONGS_EQUAL(mismatches, parameterVerifyMismatches);
#endif
	// Reading through the layers stores the ramp back into the curve, which then agrees.
	LONGS_EQUAL(expected, patched->params[p].getCurrentValue());
	LONGS_EQUAL(expected, world.a.paramManager.patchedRenderValues().get(p));
	LinkedWorld::forgetUndo();
	patched->params[p].deleteAutomationBasicForSetup();
}

// Rendering never allocates (ParamSet::tickSamples()). A collection whose step array wasn't made with its automation,
// as gaining automation makes it (ParamSet::paramHasAutomationNow()), plays its ramp from the curve instead, as it does
// when the array couldn't be allocated.
TEST(TrackLinkTests, ARampWithoutAStepArrayPlaysWithoutAllocating) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr int32_t p = params::LOCAL_VOLUME;
	auto* patched = world.a.paramManager.getPatchedParamSet();
	CHECK(patched->params[p].setNodeAtPos(0, 0, true) >= 0);
	CHECK(patched->params[p].setNodeAtPos(16, kStrength, true) >= 0);
	// Marked automated without the collection's hook, which would make the array.
	auto* summary = world.a.paramManager.getPatchedParamSetSummary();
	summary->whichParamsAreAutomated[p >> 5] |= (uint32_t{1} << (p & 31));
	parameterValuesChanged();

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	world.a.lastProcessedPos = 0;
	world.a.paramManager.setPlayPos(0, stack, false);
	world.a.paramManager.processCurrentPos(stack, 0, false);
	const int32_t* slot = patched->resolvedValueSlot(p);
	CHECK(slot != nullptr);
	if (slot == nullptr) {
		return;
	}
	constexpr uint32_t kInverse = uint32_t{1} << 20;
	constexpr int32_t kSamples = 128;
	const int64_t step = automationSampleIncrement(int64_t{1} << 23, kInverse, kSamples);
	world.song.divideByTimePerTimerTick = static_cast<int32_t>(kInverse);
	CHECK_EQUAL(0, world.a.paramManager.patchedRenderValues().get(p));
	const size_t allocations = parameter_test::allocationAttempts();
	int64_t expected = 0;
	for (int32_t i = 0; i < 20; ++i) {
		world.a.paramManager.tickSamples(kSamples, stack);
		expected += step;
		LONGS_EQUAL(expected, *slot);
	}
	LONGS_EQUAL(allocations, parameter_test::allocationAttempts());
	LONGS_EQUAL(expected, patched->params[p].getCurrentValue());
	LinkedWorld::forgetUndo();
	patched->params[p].deleteAutomationBasicForSetup();
}

#ifdef PARAMETER_RESOLVED_VERIFY
// A build which verifies render reads leaves a held ramp held, so nothing resolves it from its layers. Each tick's
// check is then all that covers it, and it compares the step the collection holds with the curve's: a ramp advancing
// by another step is counted as a mismatch.
TEST(TrackLinkTests, AVerifyBuildCatchesAHeldRampSteppingOffItsCurve) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr auto p = params::LOCAL_OSC_A_VOLUME;
	auto& manager = world.a.paramManager;
	auto* set = manager.getPatchedParamSet();
	CHECK(set->params[p].setNodeAtPos(0, 0, true) >= 0);
	CHECK(set->params[p].setNodeAtPos(16, kStrength, true) >= 0);
	set->paramHasAutomationNow(manager.getPatchedParamSetSummary(), p);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a, &manager);
	world.a.lastProcessedPos = 0;
	manager.setPlayPos(0, stack, false);
	manager.processCurrentPos(stack, 0, false);
	const auto* curve = static_cast<const ParamNodeVector*>(set->params[p].nodeStorageIdentity());
	// The tempo's inverse, which rendering ticks interpolation by (Song::setTempoFromNumSamples()).
	world.song.divideByTimePerTimerTick = static_cast<int32_t>(1U << 20);
	LONGS_EQUAL(0, manager.patchedRenderValues().get(p));
	manager.tickSamples(128, stack);
	CHECK(set->params[p].holdsRampIn(set->resolvedValueSlot(p)));
	CHECK(curve->heldStep_ != nullptr);
	LONGS_EQUAL(curve->valueIncrementPerHalfTick, *curve->heldStep_);
	// A held ramp ticking by its curve's step is no mismatch.
	const uint32_t before = parameterVerifyMismatches;
	const uint32_t last_before = parameterVerifyLastMismatch;
	manager.tickSamples(128, stack);
	LONGS_EQUAL(before, parameterVerifyMismatches);
	// One ticking by half of it is.
	*curve->heldStep_ /= 2;
	manager.tickSamples(128, stack);
	const uint32_t detected = parameterVerifyMismatches - before;
	const uint32_t reported = parameterVerifyLastMismatch;
	// The run fails on any mismatch left counted, so the one made here is taken back.
	parameterVerifyMismatches = before;
	parameterVerifyLastMismatch = last_before;
	set->params[p].deleteAutomationBasicForSetup();
	LONGS_EQUAL(1, detected);
	LONGS_EQUAL(0xA2000000U, reported);
}
#endif

// A clone of an automated collection gets a step array of its own with the automation it copies, so its first tick
// doesn't allocate either.
TEST(TrackLinkTests, ACloneOfAnAutomatedSetTicksWithoutAllocating) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	auto* patched = world.a.paramManager.getPatchedParamSet();
	CHECK(patched->params[p].setNodeAtPos(0, 0, true) >= 0);
	CHECK(patched->params[p].setNodeAtPos(16, kStrength, true) >= 0);
	patched->paramHasAutomationNow(world.a.paramManager.getPatchedParamSetSummary(), p);
	{
		ParamManagerForTimeline clone;
		CHECK(clone.cloneParamCollectionsFrom(&world.a.paramManager, true, true) == Error::NONE);
		CHECK(world.sound.bindPresetValues(&clone));
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a, &clone);
		world.a.lastProcessedPos = 0;
		clone.setPlayPos(0, stack, false);
		clone.processCurrentPos(stack, 0, false);
		constexpr uint32_t kInverse = uint32_t{1} << 20;
		constexpr int32_t kSamples = 128;
		const int64_t step = automationSampleIncrement(int64_t{1} << 23, kInverse, kSamples);
		// The tempo's inverse, which rendering ticks interpolation by (Song::setTempoFromNumSamples()).
		world.song.divideByTimePerTimerTick = static_cast<int32_t>(kInverse);
		CHECK_EQUAL(0, clone.patchedRenderValues().get(p));
		const int32_t* slot = clone.getPatchedParamSet()->resolvedValueSlot(p);
		const size_t allocations = parameter_test::allocationAttempts();
		clone.tickSamples(kSamples, stack);
		clone.tickSamples(kSamples, stack);
		LONGS_EQUAL(allocations, parameter_test::allocationAttempts());
		LONGS_EQUAL(2 * step, *slot);
		clone.getPatchedParamSet()->params[p].deleteAutomationBasicForSetup();
	}
	patched->params[p].deleteAutomationBasicForSetup();
}

// Playback's node events work from the base the curve was last evaluated against while that's current, as its ticks
// do, so a playing curve doesn't read its clip value's baseline, which is in SDRAM, at every node. A baseline change
// is announced, which is when the curve takes it up.
TEST(TrackLinkTests, ANodeEventLeavesTheBaselineUnread) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	// The synth's volume, which a new synth starts at zero (Sound::initParams()).
	constexpr int32_t p = params::LOCAL_VOLUME;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, p);
	CHECK(lane->autoParam->setNodeAtPos(0, kStrength, false) >= 0);
	CHECK(lane->autoParam->setNodeAtPos(16, 2 * kStrength, false) >= 0);
	world.a.paramManager.getPatchedParamSet()->paramHasAutomationNow(world.a.paramManager.getPatchedParamSetSummary(),
	                                                                 p);
	lane->autoParam->grabValueFromPos(0, 32);
	CHECK_EQUAL(kStrength, world.a.paramManager.patchedRenderValues().get(p));

	// The baseline's storage is written with no announcement, which nothing in the firmware does, so a read of it
	// would show in the value.
	constexpr int32_t kShift = 1 << 20;
	int32_t* baseline = world.sound.getPresetValueStorage(Kind::PATCHED, p);
	CHECK(baseline != nullptr);
	if (baseline == nullptr) {
		return;
	}
	*baseline += kShift;
	lane->autoParam->setPlayPos(16, lane, false);
	LONGS_EQUAL(2 * kStrength, lane->autoParam->getCurrentValue());
	// Announced, it's taken up.
	parameterBaselinesChanged();
	LONGS_EQUAL((2 * kStrength) + kShift, world.a.paramManager.patchedRenderValues().get(p));
	*baseline -= kShift;
	parameterBaselinesChanged();
	lane->autoParam->deleteAutomationBasicForSetup();
}

// Deleting a route leaves a slot past the set's cables, holding the deleted cable or a copy of the one moved out of
// it. Its clip value lets go of the baseline it followed, which its output can free, and the route left still plays
// its strength.
TEST(TrackLinkTests, ADeletedRoutesSlotLetsGoOfItsBaseline) {
	LinkedWorld world;
	const int32_t other = otherRoute(0);
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	CHECK(world.setLinked(other, 2 * kStrength) == Error::NONE);
	auto& cables = LinkedWorld::cables(world.a.paramManager);
	LONGS_EQUAL(2, cables.numPatchCables);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	CHECK(cables.deleteRoute(world.stack(memory, world.a, kRoute), kRoute));
	LONGS_EQUAL(1, cables.numPatchCables);
	CHECK(cables.patchCables[1].clipValue.isBoundTo(nullptr));
	CHECK(LinkedWorld::hasRoute(world.a.paramManager, other));
	LONGS_EQUAL(2 * kStrength, cables.getStrengthForRender(0));
}

// A linked edit of a fixed parameter changes the shared baseline, which every clip bound to it follows. It binds
// no manager which is bound already: binding walks every parameter and route of a manager, and a knob turn or a
// controller makes a linked edit on every detent or CC. A route's edit still binds, as a route a clip created on its
// own follows a zero baseline until its baseline slot exists.
TEST(TrackLinkTests, ALinkedEditOfAFixedParameterBindsNoBoundClip) {
	LinkedWorld world;
	constexpr int32_t p = params::LOCAL_OSC_B_VOLUME;
	// The first edit binds the clips to the baselines it allocates.
	CHECK(world.output.setPresetParameter(&world.song, &world.sound, Kind::PATCHED, p, kStrength) == Error::NONE);
	LONGS_EQUAL(kStrength, world.a.paramManager.patchedRenderValues().get(p));
	LONGS_EQUAL(kStrength, world.b.paramManager.patchedRenderValues().get(p));
	// A manager tells it's bound by its first parameter (ModControllableAudio::isBoundToPresetValues()). Clip b's
	// binding of p is cut, so binding clip b again would show.
	const int32_t* baseline = world.sound.getPresetValueStorage(Kind::PATCHED, p);
	ClipParamValue* cut = world.b.paramManager.getPatchedParamSet()->getClipValueStorage(p);
	cut->bindPreset(nullptr);
	CHECK(world.output.setPresetParameter(&world.song, &world.sound, Kind::PATCHED, p, 2 * kStrength) == Error::NONE);
	LONGS_EQUAL(2 * kStrength, world.a.paramManager.patchedRenderValues().get(p));
	CHECK_FALSE(cut->isBoundTo(baseline));
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	CHECK(cut->isBoundTo(baseline));
}

// A ramp running into deleted arranger time, or across it, keeps playing the passage before the cut as it did, and
// the passage after the cut plays what it played before. Song volume ramps from 0 at tick 0. Ticks 16 to 31 go.
TEST(TrackLinkTests, DeletingArrangerTimeKeepsARampRunningIntoTheCut) {
	struct Case {
		int32_t rampEnd;
		int32_t rampValue;
		int32_t stepPos; // A step after the ramp, or 0 for none
		int32_t stepValue;
		int32_t nodesAfter;
	};
	// Into the cut, ending in it; then also followed by a step past it; and across it with no node in it.
	for (Case c : {Case{24, 2400, 0, 0, 3}, Case{24, 2400, 40, 3200, 4}, Case{48, 4800, 0, 0, 4}}) {
		LinkedWorld world;
		auto& manager = world.song.paramManager;
		CHECK(manager.setupUnpatched() == Error::NONE);
		auto* set = manager.getUnpatchedParamSet();
		set->kind = Kind::UNPATCHED_GLOBAL;
		auto* owner = &world.song.globalEffectable;
		CHECK(owner->bindPresetValues(&manager));
		constexpr auto id = params::UNPATCHED_VOLUME;
		auto& param = set->params[id];
		auto* summary = manager.getUnpatchedParamSetSummary();
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, owner, &world.song, &manager)
		        ->addParamCollectionSummary(summary);
		set->getClipValueStorage(id)->setValue(0);
		CHECK(param.setNodeAtPos(0, 0, false) >= 0);
		CHECK(param.setNodeAtPos(c.rampEnd, c.rampValue, true) >= 0);
		if (c.stepPos != 0) {
			CHECK(param.setNodeAtPos(c.stepPos, c.stepValue, false) >= 0);
		}
		set->paramHasAutomationNow(summary, id);
		constexpr int32_t kLength = 2147483647;
		std::array<int32_t, 64> before{};
		for (int32_t pos = 0; pos < 64; ++pos) {
			before.at(pos) = param.getValueAtPos(pos, kLength);
		}
		LONGS_EQUAL(800, before.at(8));
		set->deleteTime(stack, 16, 16);
		LONGS_EQUAL(c.nodesAfter, param.nodeCount());
		for (int32_t pos = 0; pos < 16; ++pos) {
			LONGS_EQUAL(before.at(pos), param.getValueAtPos(pos, kLength));
		}
		for (int32_t pos = 32; pos < 64; ++pos) {
			LONGS_EQUAL(before.at(pos), param.getValueAtPos(pos - 16, kLength));
		}
	}
}

// A MIDI clip's gold knob doesn't create a CC the clip lacks when Track Link is on, but leaves it to the linked edit,
// which creates it in every clip once all of them have room. Refused for memory, the edit leaves it in none, rather
// than in the edited clip only, which would then send and save it.
TEST(TrackLinkTests, AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit) {
	FirmwareSong firmware;
	Song& song = firmware.song;
	MIDIInstrument& owner = firmware.addMidi();
	MIDIInstrument& output = owner;
	output.setTrackLink(true);
	InstrumentClip& a = firmware.addClip(output);
	InstrumentClip& b = firmware.addClip(output);
	// Clip b's CCs fill its memory, so another needs more.
	for (int32_t cc : {1, 10, 11, 12, 13, 14, 15, 16}) {
		CHECK(b.paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(cc) != nullptr);
	}
	constexpr int32_t cc = 2;
	for (bool room : {false, true}) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* three = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &song, &owner, &a, &a.paramManager);
		auto* summary = a.paramManager.getMIDIParamCollectionSummary();
		auto* id = three->addParamCollectionAndId(summary->paramCollection, summary, cc);
		// As MIDIInstrument::getParamFromModEncoder() looks it up for a linked clip.
		auto* lane = summary->paramCollection->getAutoParamFromId(id, false);
		CHECK(lane->autoParam == nullptr);
		CHECK(Output::linkedEditCreatesRoute(lane, false));
		firmware_host::shownError() = Error::NONE;
		if (!room) {
			parameter_test::failAllocationsAfter(0, 2);
		}
		lane->paramCollection->setValueFromControl(kStrength, lane);
		parameter_test::resetAllocator();
		CHECK(firmware_host::shownError() == (room ? Error::NONE : Error::INSUFFICIENT_RAM));
		firmware_host::shownError() = Error::NONE;
		LONGS_EQUAL(room ? kStrength : 0, owner.getPresetMidiValue(cc));
		for (InstrumentClip* clip : {&a, &b}) {
			CHECK_EQUAL(room, clip->paramManager.getMIDIParamCollection()->params.getParamFromCC(cc) != nullptr);
		}
	}
}

namespace {
// The song's volume, automated in the arrangement, as arranger edits of time change it.
struct ArrangedSongVolume {
	LinkedWorld world;
	UnpatchedParamSet* set{};
	AutoParam* volume{};
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithParamCollection* stack{};

	ArrangedSongVolume() {
		auto& manager = world.song.paramManager;
		CHECK(manager.setupUnpatched() == Error::NONE);
		set = manager.getUnpatchedParamSet();
		set->kind = Kind::UNPATCHED_GLOBAL;
		auto* owner = &world.song.globalEffectable;
		CHECK(owner->bindPresetValues(&manager));
		auto* summary = manager.getUnpatchedParamSetSummary();
		stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, owner, &world.song, &manager)
		            ->addParamCollectionSummary(summary);
		volume = &set->params[params::UNPATCHED_VOLUME];
		set->getClipValueStorage(params::UNPATCHED_VOLUME)->setValue(0);
	}
	void node(int32_t pos, int32_t value, bool ramp) {
		CHECK(volume->setNodeAtPos(pos, value, ramp) >= 0);
		set->paramHasAutomationNow(stack->summary, params::UNPATCHED_VOLUME);
	}
	int32_t at(int32_t tick) { return volume->getValueAtPos(tick, 2147483647); }
};

struct ArrangedNode {
	int32_t pos;
	int32_t value;
	bool ramp;
};

// The curve with as many more nodes as leave its node storage full: one more node allocates. Where the curve's first
// node leaves room, they're steps from tick 0 holding the value the curve plays before its first node, as a step there
// holds the last node's value and a ramp starts from its own, so the curve plays the same and a cut can still take its
// last node. Otherwise they're steps far past the ticks a test reads, holding the last node's value.
std::vector<ArrangedNode> withFullStorage(const std::vector<ArrangedNode>& curve) {
	const ArrangedNode& first = curve.front();
	const int32_t intro = first.ramp ? first.value : curve.back().value;
	auto with = [&](int32_t fillers) {
		std::vector<ArrangedNode> full;
		if (first.pos >= fillers && fillers <= 16) {
			for (int32_t i = 0; i < fillers; ++i) {
				full.push_back({i, intro, false});
			}
			full.insert(full.end(), curve.begin(), curve.end());
		}
		else {
			full = curve;
			for (int32_t i = 0; i < fillers; ++i) {
				full.push_back({100000 + i, curve.back().value, false});
			}
		}
		return full;
	};
	for (int32_t fillers = 0; fillers < 64; ++fillers) {
		ArrangedSongVolume song;
		std::vector<ArrangedNode> full = with(fillers + 1);
		for (size_t i = 0; i + 1 < full.size(); ++i) {
			song.node(full[i].pos, full[i].value, full[i].ramp);
		}
		const size_t attempts = parameter_test::allocationAttempts();
		song.node(full.back().pos, full.back().value, full.back().ramp);
		if (parameter_test::allocationAttempts() != attempts) {
			return with(fillers);
		}
	}
	FAIL("node storage never grew");
	return curve;
}
} // namespace

// Deleting arranger time keeps both passages it leaves as they played: every tick before the cut, and every tick after
// it, moved back by the time deleted. Over curves of steps and ramps, with nodes on, inside and either side of the
// cut's edges, ramps running into, out of and across it, flat ramps, a passage before the first node holding a ramp's
// or the last node's value, and every node cut. A tick may round by one where a node now splits a ramp. The cut adds at
// most two nodes. Without memory, the curve still moves with the clips: from the first node after the cut on, it plays
// as it did, as it does before its first node and after its last, and where nodes are cut and nodes follow the cut, the
// passage before the cut plays as it did too.
TEST(TrackLinkTests, DeletingArrangerTimeKeepsBothPassagesAsTheyPlayed) {
	const std::vector<std::vector<ArrangedNode>> curves = {
	    {{0, 0, false}, {72, 7200, true}},
	    {{23, 0, false}, {72, 4900, true}},
	    {{0, 100, false}, {30, 200, false}, {48, 400, true}},
	    {{30, 100, true}, {36, 200, false}, {72, 500, false}},
	    {{0, 100, false}, {24, 200, false}},
	    {{8, 100, false}, {24, 200, false}},
	    {{0, 0, false}, {24, 2400, true}, {40, 3200, false}},
	    {{0, 1000, false}, {20, 0, true}, {30, 3000, true}, {50, 500, true}, {60, 600, false}},
	    {{10, 300, true}, {47, 900, true}, {48, 100, false}, {90, 2000, true}},
	    {{24, 700, false}, {47, 100, true}},
	    {{30, 100, false}},
	    {{5, 100, false}},
	    {{60, 100, true}, {72, 500, false}},
	    {{60, 100, true}, {72, 500, false}, {96, 501, false}, {120, 502, false}},
	    {{0, 0, false}, {30, 3000, true}, {72, 7200, true}, {96, 7200, false}, {120, 7200, false}},
	    {{30, 100, true}, {40, 900, true}, {50, 100, true}},
	    {{48, 100, true}, {60, 900, false}},
	    {{0, 100, false}, {72, 100, true}, {96, 500, false}},
	    {{8, 300, false}, {200, 900, true}},
	    {{30, 300, false}, {100, 900, true}, {140, 200, true}},
	};
	const std::vector<std::pair<int32_t, int32_t>> cuts = {{24, 24}, {16, 16}, {0, 16},  {1, 6},
	                                                       {23, 1},  {25, 23}, {160, 56}};
	constexpr int32_t kTicks = 240;
	constexpr int32_t kLate = 1000000;
	for (bool memory : {true, false}) {
		for (size_t c = 0; c < curves.size(); ++c) {
			for (auto [cut_start, cut_length] : cuts) {
				// Without memory the storage is full, so the cut can't take room left over.
				const std::vector<ArrangedNode> curve = memory ? curves[c] : withFullStorage(curves[c]);
				ArrangedSongVolume song;
				for (const ArrangedNode& n : curve) {
					song.node(n.pos, n.value, n.ramp);
				}
				std::array<int32_t, kTicks + 64> before{};
				for (int32_t tick = 0; tick < static_cast<int32_t>(before.size()); ++tick) {
					before.at(tick) = song.at(tick);
				}
				const int32_t cut_end = cut_start + cut_length;
				const auto cut_nodes = std::ranges::count_if(
				    curve, [&](const ArrangedNode& n) { return n.pos >= cut_start && n.pos < cut_end; });
				const auto after = std::ranges::find_if(curve, [&](const ArrangedNode& n) { return n.pos >= cut_end; });
				const int32_t kept_from = after == curve.end() ? kTicks : after->pos - cut_length;
				const bool nodes_follow = after != curve.end();
				const int32_t intro_until = std::min(cut_start, curve.front().pos);
				const int32_t late = song.at(kLate + cut_length);
				const int32_t nodes_before = song.volume->nodeCount();
				if (!memory) {
					parameter_test::failAllocationsAfter(0, 64);
				}
				song.set->deleteTime(song.stack, cut_start, cut_length);
				parameter_test::resetAllocator();
				const std::string what = std::string(memory ? "" : "without memory, ") + "curve " + std::to_string(c)
				                         + ", cut " + std::to_string(cut_start) + "+" + std::to_string(cut_length);
				for (int32_t tick = 0; tick < kTicks; ++tick) {
					bool kept = memory || tick >= kept_from || tick < intro_until
					            || (tick < cut_start && cut_nodes > 0 && nodes_follow);
					const int32_t played = tick < cut_start ? before.at(tick) : before.at(tick + cut_length);
					// A node splitting a ramp holds the whole value it reached, so the ramp on from it can round a
					// tick's value the other way.
					if (kept && std::abs(played - song.at(tick)) > 1) {
						const std::string at = what + ", tick " + std::to_string(tick);
						LONGS_EQUAL_TEXT(played, song.at(tick), at.c_str());
					}
				}
				LONGS_EQUAL_TEXT(late, song.at(kLate), (what + ", after the last node").c_str());
				CHECK_TEXT(song.volume->isAutomated(), what.c_str());
				CHECK_TEXT(song.volume->nodeCount() <= nodes_before - cut_nodes + 2, what.c_str());
			}
		}
	}
}

// A cut adds a node only where the curve would otherwise change. Ending on a node, the cut makes that node a step,
// rather than adding another before it to end the passage there; a curve holding still across a cut with no node in it,
// or a cut within the passage before the first node, needs no node at all, nor memory.
TEST(TrackLinkTests, DeletingArrangerTimeAddsNoNodeItDoesntNeed) {
	for (bool memory : {true, false}) {
		ArrangedSongVolume song;
		const std::vector<ArrangedNode> curve = {{60, 100, true}, {72, 500, false}};
		for (const ArrangedNode& n : memory ? curve : withFullStorage(curve)) {
			song.node(n.pos, n.value, n.ramp);
		}
		if (!memory) {
			parameter_test::failAllocationsAfter(0, 64);
		}
		song.set->deleteTime(song.stack, 24, 24);
		parameter_test::resetAllocator();
		LONGS_EQUAL(memory ? 2 : static_cast<int32_t>(withFullStorage(curve).size()), song.volume->nodeCount());
		LONGS_EQUAL(100, song.at(12));
		LONGS_EQUAL(100, song.at(36));
		LONGS_EQUAL(500, song.at(48));
	}
	{
		ArrangedSongVolume song;
		song.node(0, 100, false);
		song.node(30, 200, false);
		song.node(48, 400, true);
		song.set->deleteTime(song.stack, 24, 24);
		LONGS_EQUAL(2, song.volume->nodeCount());
		LONGS_EQUAL(100, song.at(23));
		LONGS_EQUAL(400, song.at(24));
	}
	{
		// A ramp between equal values holds still across the cut, as a step does.
		ArrangedSongVolume song;
		song.node(0, 100, false);
		song.node(72, 100, true);
		song.node(96, 500, false);
		song.set->deleteTime(song.stack, 24, 24);
		LONGS_EQUAL(3, song.volume->nodeCount());
		LONGS_EQUAL(100, song.at(40));
		LONGS_EQUAL(500, song.at(72));
	}
	{
		ArrangedSongVolume song;
		song.node(0, 100, false);
		song.node(60, 600, false);
		song.set->deleteTime(song.stack, 24, 24);
		LONGS_EQUAL(2, song.volume->nodeCount());
		LONGS_EQUAL(100, song.at(35));
		LONGS_EQUAL(600, song.at(36));
	}
}

// Undoing an insert of arranger time moves the nodes after it back, so a fade the insert stretched plays as before.
// Cutting the time out instead would keep the stretched fade before the cut.
TEST(TrackLinkTests, UndoingAnArrangerInsertRestoresTheFadeItStretched) {
	ArrangedSongVolume song;
	song.node(0, 0, false);
	song.node(72, 7200, true);
	LONGS_EQUAL(1200, song.at(12));
	song.set->insertTime(song.stack, 24, 24);
	LONGS_EQUAL(900, song.at(12));
	song.set->removeInsertedTime(song.stack, 24, 24);
	LONGS_EQUAL(2, song.volume->nodeCount());
	for (int32_t tick = 0; tick <= 72; ++tick) {
		LONGS_EQUAL(tick * 100, song.at(tick));
	}
}

namespace {
// The shared state a song saves of the fixture's routes and filter: each route's baseline strength and polarity, each
// clip's route and polarity, the filter's baseline, and the last error shown.
std::vector<int64_t> savedState(LinkedWorld& world) {
	const int32_t replacement = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	std::vector<int32_t> routes = {kRoute, replacement};
	for (int32_t i = 0; i < kMaxNumPatchCables; ++i) {
		routes.push_back(otherRoute(i));
	}
	std::vector<int64_t> state;
	const auto& baselines = world.sound.getPresetPatchCableValues();
	for (int32_t id : routes) {
		state.push_back(world.linkedValue(id));
		std::optional<Polarity> baseline_polarity = baselines.polarity(id);
		state.push_back(baseline_polarity.has_value() ? static_cast<int64_t>(*baseline_polarity) : -1);
		for (InstrumentClip* clip : world.clips()) {
			bool has = LinkedWorld::hasRoute(clip->paramManager, id);
			state.push_back(has ? static_cast<int64_t>(LinkedWorld::polarity(clip->paramManager, id)) : -1);
		}
	}
	state.push_back(*world.sound.getPresetValueStorage(Kind::PATCHED, params::LOCAL_LPF_FREQ));
	state.push_back(static_cast<int64_t>(firmware_host::shownError()));
	return state;
}

void fillRouteSlots(LinkedWorld& world) {
	for (int32_t i = 0; world.sound.getPresetPatchCableValues().count < kMaxNumPatchCables; ++i) {
		CHECK(world.setLinked(otherRoute(i), kStrength) == Error::NONE);
	}
}

// Knobs to learn, and the CCs a controller then sends.
struct SaveScenario {
	const char* name;
	std::function<void(LinkedWorld&, LearnedKnobs&)> setup;
	std::function<std::vector<std::pair<uint8_t, uint8_t>>(LinkedWorld&)> sent;
};
} // namespace

// MIDI input which would edit a parameter waits while a song is written, and is handled once it's written as if it had
// just arrived. So it changes nothing the song saves while it's written, and ends as the same input sent after the
// write: the same strengths, routes, polarities and errors. The knobs are learned and handled by the firmware. The
// scenarios are the ones which held edits once got wrong: relative steps, an absolute controller moved away and back,
// route edits which free and take baseline slots, a swept control, a repeated CC recalling a route, the polarity of
// a route created from the clip the knobs edit or after a clear, a retried route, repeated clears, and a relative
// turn refused at the route limit.
TEST(TrackLinkTests, MidiInputDuringASongSaveEndsAsAfterIt) {
	const int32_t replacement = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	using Sent = std::vector<std::pair<uint8_t, uint8_t>>;
	// What an absolute controller sends at the position of a strength.
	auto strength = [](LinkedWorld& world, int32_t value) { return LearnedKnobs::at(strengthPosition(world, value)); };
	const std::vector<SaveScenario> scenarios = {
	    {"relative steps",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     midi.learnRoute(1, kRoute, true);
	     },
	     [](LinkedWorld&) { return Sent{{1, 1}, {1, 1}}; }},
	    {"absolute away and back",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     midi.learnRoute(1, kRoute);
	     },
	     [](LinkedWorld& world) {
		     const int32_t start = strengthPosition(world, kStrength);
		     return Sent{{1, LearnedKnobs::at(start + 8)}, {1, LearnedKnobs::at(start)}};
	     }},
	    {"route edits taking and freeing slots",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     fillRouteSlots(world);
		     midi.learnRoute(1, kRoute);
		     midi.learnRoute(2, replacement);
		     midi.learnRoute(3, otherRoute(0));
		     midi.learnRoute(4, kRoute);
	     },
	     [&](LinkedWorld& world) {
		     return Sent{{1, strength(world, 0)},
		                 {2, strength(world, kStrength)},
		                 {3, strength(world, 0)},
		                 {4, strength(world, 2 * kStrength)}};
	     }},
	    {"swept control",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     midi.learnRoute(1, kRoute);
	     },
	     [](LinkedWorld&) {
		     Sent sweep;
		     for (int32_t i = 0; i < 300; ++i) {
			     sweep.emplace_back(1, LearnedKnobs::at(i % 60));
		     }
		     return sweep;
	     }},
	    {"repeated CC recalling a strength",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     world.deleteRoute(world.b, kRoute);
		     midi.learnRoute(1, kRoute);
	     },
	     [&](LinkedWorld& world) {
		     return Sent{{1, strength(world, 2 * kStrength)}, {1, strength(world, 2 * kStrength)}};
	     }},
	    {"repeated CC recalling a clear",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     world.deleteRoute(world.b, kRoute);
		     midi.learnRoute(1, kRoute);
	     },
	     [&](LinkedWorld& world) { return Sent{{1, strength(world, 0)}, {1, strength(world, 0)}}; }},
	    {"a route created from the clip the knobs edit",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     LinkedWorld::setPolarity(world.a.paramManager, kRoute, Polarity::UNIPOLAR);
		     LinkedWorld::setPolarity(world.b.paramManager, kRoute, Polarity::BIPOLAR);
		     world.deleteRoute(world.c, kRoute);
		     midi.edits(world.b);
		     midi.learnRoute(1, kRoute);
		     midi.learnRoute(2, kRoute);
	     },
	     [&](LinkedWorld& world) {
		     return Sent{{1, strength(world, 2 * kStrength)}, {2, strength(world, 3 * kStrength)}};
	     }},
	    {"route cleared and raised",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     {
			     Output::CreatedRoutePolarity chosen(Polarity::BIPOLAR);
			     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     }
		     LinkedWorld::setPolarity(world.a.paramManager, kRoute, Polarity::UNIPOLAR);
		     midi.learnRoute(1, kRoute);
		     midi.learnRoute(2, kRoute);
	     },
	     [&](LinkedWorld& world) { return Sent{{1, strength(world, 0)}, {2, strength(world, 2 * kStrength)}}; }},
	    {"route retried once a clear frees a slot",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     fillRouteSlots(world);
		     midi.learnRoute(1, replacement);
		     midi.learnRoute(2, kRoute);
	     },
	     [&](LinkedWorld& world) {
		     return Sent{
		         {1, strength(world, 2 * kStrength)}, {2, strength(world, 0)}, {1, strength(world, 2 * kStrength)}};
	     }},
	    {"repeated clears",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     CHECK(world.setLinked(otherRoute(0), kStrength) == Error::NONE);
		     midi.learnRoute(1, kRoute);
		     midi.learnRoute(2, otherRoute(0));
		     midi.learnParam(3, params::LOCAL_LPF_FREQ);
	     },
	     [&](LinkedWorld& world) {
		     Sent clears;
		     for (int32_t i = 0; i < 100; ++i) {
			     clears.emplace_back(1, strength(world, 0));
			     clears.emplace_back(2, strength(world, 0));
		     }
		     clears.emplace_back(3, LearnedKnobs::at(8));
		     return clears;
	     }},
	    {"relative turn refused at the route limit",
	     [&](LinkedWorld& world, LearnedKnobs& midi) {
		     CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
		     fillRouteSlots(world);
		     midi.learnRoute(1, replacement, true);
		     midi.learnRoute(2, kRoute);
	     },
	     [&](LinkedWorld& world) { return Sent{{1, 1}, {2, strength(world, 0)}, {1, 1}}; }},
	};
	for (const SaveScenario& scenario : scenarios) {
		std::vector<int64_t> outcome[2];
		for (bool during_save : {false, true}) {
			firmware_host::shownError() = Error::NONE;
			LinkedWorld world;
			LearnedKnobs midi(world);
			scenario.setup(world, midi);
			const Sent sent = scenario.sent(world);
			const std::vector<int64_t> before = savedState(world);
			{
				std::optional<Output::SongWrite> writing;
				if (during_save) {
					writing.emplace(&world.song);
				}
				for (auto [cc, value] : sent) {
					midi.send(cc, value);
				}
				if (during_save) {
					CHECK_TEXT(savedState(world) == before, scenario.name);
				}
			}
			outcome[static_cast<int32_t>(during_save)] = savedState(world);
			// Every scenario changes something, so one whose knobs did nothing fails rather than passing emptily.
			CHECK_TEXT(outcome[static_cast<int32_t>(during_save)] != before, scenario.name);
			LinkedWorld::forgetUndo();
		}
		firmware_host::shownError() = Error::NONE;
		for (size_t i = 0; i < outcome[0].size(); ++i) {
			if (outcome[0][i] != outcome[1][i]) {
				const std::string what = std::string(scenario.name) + ", value " + std::to_string(i);
				LONGS_EQUAL_TEXT(outcome[0][i], outcome[1][i], what.c_str());
			}
		}
	}
}

// A linked clear sent while a song is written, of a route whose baseline a failed bind left uncaptured, removes the
// route once the song is written, as it does outside a write: handled then, it binds first, capturing the baseline.
TEST(TrackLinkTests, AClearSentDuringASongSaveAfterAFailedBindRemovesTheRoute) {
	for (bool during_save : {false, true}) {
		LinkedWorld world;
		SoundInstrument& owner = world.addSynth();
		SoundInstrument& output = owner;
		output.setTrackLink(true);
		auto& clip = world.addLooseClip();
		clip.output = &output;
		CHECK(clip.paramManager.setupWithPatching() == Error::NONE);
		CHECK(world.song.sessionClips.insertClipAtIndex(&clip, 0) == Error::NONE);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &owner, &clip,
		                                                             &clip.paramManager);
		auto* lane = stack->getPatchCableAutoParamFromId(kRoute, true);
		CHECK(lane->autoParam != nullptr);
		lane->paramCollection->getClipValueStorage(kRoute)->setValue(kStrength);
		parameter_test::failAllocationAfter(0);
		CHECK_FALSE(owner.bindPresetValues(&clip.paramManager));
		parameter_test::resetAllocator();
		{
			LearnedKnobs midi(world.song, output, clip);
			midi.learnRoute(1, kRoute);
			// With no baseline captured the knob reads the route as cleared, and a controller already there sends
			// nothing new. So it's turned up, then down to the clear.
			const uint8_t raised = LearnedKnobs::at(strengthPosition(world, 2 * kStrength));
			const uint8_t cleared = LearnedKnobs::at(strengthPosition(world, 0));
			std::optional<Output::SongWrite> writing;
			if (during_save) {
				writing.emplace(&world.song);
			}
			midi.send(1, raised);
			midi.send(1, cleared);
		}
		bool survives = LinkedWorld::hasRoute(clip.paramManager, kRoute);
		world.song.sessionClips.deleteAtIndex(0);
		actionLogger.deleteAllLogs();
		CHECK_TEXT(!survives, during_save ? "during save" : "outside save");
	}
}

// Input handled once a song is written is handled under the save screen, which is still the current UI. The action
// logger makes no action from a UI which isn't the root, so it's told the input waited for the write: its edits are
// recorded, and undo takes them back.
TEST(TrackLinkTests, MidiInputHandledAfterASongSaveIsRecordedForUndo) {
	LinkedWorld world;
	LinkedWorld::forgetUndo();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = patchedLane(memory, world, world.a, params::LOCAL_LPF_FREQ);
	auto* filter = lane->paramCollection;
	const int32_t before = filter->getValueForControl(lane);
	const int32_t position = filter->paramValueToKnobPos(kStrength, lane);
	const int32_t sent = filter->knobPosToParamValue(position, lane);
	CHECK(sent != before);
	{
		firmware_host::SavingSong saving;
		LearnedKnobs midi(world);
		midi.learnParam(1, params::LOCAL_LPF_FREQ);
		Output::SongWrite writing(&world.song);
		midi.send(1, LearnedKnobs::at(position));
		LONGS_EQUAL(before, filter->getValueForControl(lane));
	}
	LONGS_EQUAL(sent, filter->getValueForControl(lane));
	CHECK(LinkedWorld::numUndoRecords() > 0);
	LinkedWorld::undo();
	LONGS_EQUAL(before, filter->getValueForControl(lane));
	LinkedWorld::forgetUndo();
}

// A song's write keeps 1,024 messages for after it. Past that, later ones are dropped and an error shown once it's
// written: the ones kept are handled in order. A relative controller is turned back and forth against the ends of the
// filter's range, where the order of its steps decides where it ends. So the filter ends where the first 1,024
// leave it sent in order outside a write, which isn't where they leave it backwards, or where all 1,100 do.
TEST(TrackLinkTests, MidiInputPastWhatASongSaveKeepsIsDroppedAndReported) {
	// Message number to the controller's step, from 15 down to 15 up: small enough that the firmware goes on taking
	// the knob for a relative one.
	auto step = [](int32_t message) {
		const int32_t offset = static_cast<int32_t>(((static_cast<uint32_t>(message) * 2654435761U) >> 16) % 31) - 15;
		return static_cast<uint8_t>(offset >= 0 ? offset : 128 + offset);
	};
	struct Outcome {
		int32_t value;
		Error shown;
	};
	auto send = [&](const std::vector<int32_t>& messages, bool during_write) {
		LinkedWorld world;
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* lane = patchedLane(memory, world, world.a, params::LOCAL_LPF_FREQ);
		auto* filter = lane->paramCollection;
		const int32_t before = filter->getValueForControl(lane);
		LearnedKnobs midi(world);
		midi.learnParam(1, params::LOCAL_LPF_FREQ, true);
		firmware_host::shownError() = Error::NONE;
		{
			std::optional<Output::SongWrite> writing;
			if (during_write) {
				writing.emplace(&world.song);
			}
			for (int32_t message : messages) {
				midi.send(1, step(message));
			}
			if (during_write) {
				LONGS_EQUAL(before, filter->getValueForControl(lane));
			}
		}
		Outcome outcome{.value = filter->getValueForControl(lane), .shown = firmware_host::shownError()};
		firmware_host::shownError() = Error::NONE;
		LinkedWorld::forgetUndo();
		return outcome;
	};
	std::vector<int32_t> all(1100);
	for (int32_t i = 0; i < 1100; ++i) {
		all.at(i) = i;
	}
	const std::vector<int32_t> kept(all.begin(), all.begin() + 1024);
	const std::vector<int32_t> backwards(kept.rbegin(), kept.rend());

	const Outcome in_order = send(kept, false);
	CHECK(in_order.shown == Error::NONE);
	// The steps are such that their order matters, and so do the 76 past the 1,024th.
	CHECK(send(backwards, false).value != in_order.value);
	CHECK(send(all, false).value != in_order.value);

	const Outcome during_write = send(all, true);
	CHECK(during_write.shown == Error::INSUFFICIENT_RAM);
	LONGS_EQUAL(in_order.value, during_write.value);
}

// Only MIDI input edits parameters while a song is written, and it waits. Were another edit to reach the linked
// setter, it would be refused rather than split the clips written before and after it.
TEST(TrackLinkTests, ALinkedEditReachingTheSetterDuringASongSaveIsRefused) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	{
		Output::SongWrite writing(&world.song);
		CHECK(world.setLinked(kRoute, 2 * kStrength) != Error::NONE);
	}
	LONGS_EQUAL(kStrength, world.linkedValue(kRoute));
}

// Every control shows a parameter through getValueToShow(): the knob indicators, the automation editor, performance
// view and MIDI Follow. With a clip selected while another plays, that's the clip value a turn edits, not the last
// value its automation reached; with the clip playing its automation, the value playing; at a selected position, the
// automation's value there.
TEST(TrackLinkTests, EveryControlShowsWhatATurnEditsOrTheValuePlaying) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = automatedFilter(memory, world, 16);
	auto* filter = lane->paramCollection;
	const int32_t clip_value = filter->getValueForControl(lane);
	std::optional<firmware_host::Playing> playback;
	playback.emplace(world.song);
	world.a.activeIfNoSolo = false;
	world.b.activeIfNoSolo = true;
	const int32_t selected_while_another_plays = filter->getValueToShow(lane, -1);
	const int32_t at_position = filter->getValueToShow(lane, 0);
	world.a.activeIfNoSolo = true;
	world.b.activeIfNoSolo = false;
	const int32_t playing = filter->getValueToShow(lane, -1);
	playback.reset();
	LONGS_EQUAL(clip_value, selected_while_another_plays);
	LONGS_EQUAL(filter->knobPosForFollow(lane), filter->paramValueToKnobPos(selected_while_another_plays, lane));
	LONGS_EQUAL(kStrength, at_position);
	LONGS_EQUAL(3 * kStrength, playing);
}

// A route the clip lacks shows the value a turn of it edits, here the shared strength, with or without a position.
TEST(TrackLinkTests, ARouteTheClipLacksShowsTheValueATurnEdits) {
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.deleteRoute(world.a, kRoute);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* lane = world.stack(memory, world.a, kRoute)->addAutoParam(nullptr);
	LONGS_EQUAL(kStrength, lane->paramCollection->getValueToShow(lane, -1));
	LONGS_EQUAL(kStrength, lane->paramCollection->getValueToShow(lane, 8));
}

// Looking a route up to show it creates nothing. A cleared route the editor shows doesn't take back the slot its clear
// freed in a full patch cable set, so a replacement route still fits. Only an edit creates a route.
TEST(TrackLinkTests, ShowingARouteTheClipLacksLeavesItsSlotFree) {
	const int32_t replacement = routeId(PatchSource::LFO_GLOBAL_1, params::LOCAL_LPF_RESONANCE);
	LinkedWorld world;
	CHECK(world.setLinked(kRoute, kStrength) == Error::NONE);
	world.fill(world.a);
	CHECK(world.setLinked(kRoute, 0) == Error::NONE);
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), &world.song, &world.sound, &world.a,
	                                                             &world.a.paramManager);
	// As the automation editor looks the selected route up to draw it (getModelStackWithParamToShow()).
	auto* shown = stack->getPatchCableAutoParamFromId(kRoute);
	CHECK(shown->autoParam == nullptr);
	CHECK_FALSE(LinkedWorld::hasRoute(world.a.paramManager, kRoute));
	CHECK(world.setLinked(replacement, kStrength) == Error::NONE);
}

// An edit recording automation into a clip doesn't wait for a song's write: it stays in that clip, which writes it from
// a copy taken before its first write, and records at the position it's made. A clip not recording waits.
TEST(TrackLinkTests, AnEditRecordingAutomationDuringASongSaveAppliesAtOnce) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	world.a.activeIfNoSolo = true;
	world.a.lastProcessedPos = 4;
	std::array<bool, 2> handled_during_write{};
	startRecording();
	for (bool armed : {true, false}) {
		world.a.armedForRecording = armed;
		// A parameter of its own each time, so one's recording isn't the other's starting point.
		const int32_t param = armed ? params::LOCAL_LPF_FREQ : params::LOCAL_LPF_RESONANCE;
		const AutoParam& edited = world.a.paramManager.getPatchedParamSet()->params[param];
		const int32_t before = edited.getCurrentValue();
		LearnedKnobs midi(world);
		midi.learnParam(1, param);
		{
			Output::SongWrite writing(&world.song);
			midi.send(1, LearnedKnobs::at(20));
			handled_during_write.at(static_cast<size_t>(armed)) = edited.getCurrentValue() != before;
		}
		CHECK(edited.getCurrentValue() != before);
	}
	world.a.armedForRecording = true;
	stopRecording();
	CHECK(handled_during_write.at(1));
	CHECK_FALSE(handled_during_write.at(0));
	LinkedWorld::forgetUndo();
}

// A controller swept while its clip records during a song's write records each value at the tick it arrived, as it
// does outside a write: the recording doesn't wait.
TEST(TrackLinkTests, AControllerRecordedDuringASongSaveKeepsItsTicks) {
	struct Recorded {
		std::array<int32_t, 2> values;
		std::array<int32_t, 2> sent;
	};
	auto record = [](bool save) {
		LinkedWorld world;
		world.output.setTrackLink(false);
		world.a.armedForRecording = true;
		constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		LearnedKnobs midi(world);
		midi.learnParam(7, p);
		startRecording();
		auto sweep = [&] {
			world.a.lastProcessedPos = 4;
			midi.send(7, 16);
			world.a.lastProcessedPos = 12;
			midi.send(7, 96);
			world.a.lastProcessedPos = 20;
		};
		if (save) {
			Output::SongWrite writing(&world.song);
			sweep();
		}
		else {
			sweep();
		}
		auto* lane = patchedLane(memory, world, world.a, p);
		Recorded recorded{.values = {lane->autoParam->getValueAtPos(4, lane), lane->autoParam->getValueAtPos(12, lane)},
		                  .sent = {lane->paramCollection->knobPosToParamValue(16 - 64, lane),
		                           lane->paramCollection->knobPosToParamValue(96 - 64, lane)}};
		stopRecording();
		LinkedWorld::forgetUndo();
		return recorded;
	};
	const Recorded immediate = record(false);
	LONGS_EQUAL(immediate.sent[0], immediate.values[0]);
	LONGS_EQUAL(immediate.sent[1], immediate.values[1]);
	const Recorded during_save = record(true);
	LONGS_EQUAL(immediate.values[0], during_save.values[0]);
	LONGS_EQUAL(immediate.values[1], during_save.values[1]);
}

namespace {
int32_t panOf(InstrumentClip& clip) {
	return clip.paramManager.getUnpatchedParamSet()->params[params::UNPATCHED_PAN].getCurrentValue();
}
} // namespace

// One relative CC is learned to two synths. The first's clip records, so its edit is made as the CC arrives during a
// song's write; the second's waits and is made once the song is written. Each is made once: handling the message
// again for the second mustn't reach the first, which would move it another step.
TEST(TrackLinkTests, ARecordingClipsEditIsntMadeAgainOnceTheSongIsWritten) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	LearnedKnobs midi(world);
	SoundInstrument& other_output = world.addSynth();
	InstrumentClip& waiting = world.addClip(other_output);
	makeActive(world.song, other_output, &waiting);
	world.a.armedForRecording = true;
	world.a.lastProcessedPos = 4;
	waiting.armedForRecording = false;

	midi.learnParam(41, params::UNPATCHED_START + params::UNPATCHED_PAN, true);
	ParamDescriptor pan;
	pan.setToHaveParamOnly(params::UNPATCHED_START + params::UNPATCHED_PAN);
	CHECK(other_output.learnKnob(&midi.cable(), pan, 41, 0, 0, &world.song));

	startRecording();
	int32_t recorded_at_once = 0;
	int32_t waited_during_write = 0;
	{
		Output::SongWrite writing(&world.song);
		midi.send(41, 1);
		recorded_at_once = panOf(world.a);
		waited_during_write = panOf(waiting);
	}
	int32_t recording_after = panOf(world.a);
	int32_t waiting_after = panOf(waiting);
	stopRecording();

	CHECK(recorded_at_once > 0);
	LONGS_EQUAL(0, waited_during_write);
	LONGS_EQUAL(recorded_at_once, waiting_after);
	LONGS_EQUAL(recorded_at_once, recording_after);

	LinkedWorld::forgetUndo();
}

// An edit which records as its CC arrives during a song's write, under the save screen, has an undo record as it has
// outside a save. Only while the message is handled: an action asked for after it, under the save screen, is refused.
TEST(TrackLinkTests, AnEditRecordedDuringASongSaveHasUndo) {
	for (bool saving : {false, true}) {
		LinkedWorld world;
		world.output.setTrackLink(false);
		LinkedWorld::forgetUndo();
		LearnedKnobs midi(world);
		midi.learnParam(41, params::UNPATCHED_START + params::UNPATCHED_PAN, true);
		world.a.armedForRecording = true;
		world.a.lastProcessedPos = 4;

		startRecording();
		if (saving) {
			{
				firmware_host::SavingSong save_screen;
				Output::SongWrite writing(&world.song);
				midi.send(41, 1);
				CHECK(actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED) == nullptr);
			}
		}
		else {
			midi.send(41, 1);
		}
		int32_t recorded = panOf(world.a);
		int32_t undo_records = LinkedWorld::numUndoRecords();
		stopRecording();
		CHECK(recorded > 0);
		CHECK_TEXT(undo_records > 0, saving ? "during a save" : "outside a save");
		LinkedWorld::forgetUndo();
	}
}

// A clip added to the arrangement while its song is written, e.g. the clone arrangement recording makes when a
// learned edit arrives, leaves the clips already there at the positions their instances were written with.
TEST(TrackLinkTests, AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers) {
	LinkedWorld world;
	auto& first = world.addLooseClip();
	first.output = &world.output;
	auto& second = world.addLooseClip();
	second.output = &world.output;
	auto& during = world.addLooseClip();
	during.output = &world.output;
	auto& after = world.addLooseClip();
	after.output = &world.output;
	ClipArray& clips = world.song.arrangementOnlyClips;
	Output::SongWrite::addArrangementOnlyClip(&world.song, &first);
	Output::SongWrite::addArrangementOnlyClip(&world.song, &second);
	CHECK(clips.getClipAtIndex(0) == &second);
	CHECK(clips.getClipAtIndex(1) == &first);
	{
		Output::SongWrite writing(&world.song);
		Output::SongWrite::addArrangementOnlyClip(&world.song, &during);
		CHECK(clips.getClipAtIndex(0) == &second);
		CHECK(clips.getClipAtIndex(1) == &first);
		CHECK(clips.getClipAtIndex(2) == &during);
		LONGS_EQUAL(2, during.indexForSaving);
	}
	Output::SongWrite::addArrangementOnlyClip(&world.song, &after);
	CHECK(clips.getClipAtIndex(0) == &after);
	while (clips.getNumElements() != 0) {
		clips.deleteAtIndex(0);
	}
}

// A knob turned while its clip records, without memory for the automation's nodes, sets the clip's value instead. So
// the turn is heard, in that clip only, with Track Link on or off.
TEST(TrackLinkTests, ARecordedEditWithoutMemoryForItsAutomationSetsTheClipsValue) {
	constexpr int32_t p = params::LOCAL_OSC_A_VOLUME;
	for (bool linked : {false, true}) {
		LinkedWorld world;
		world.output.setTrackLink(linked);
		world.a.armedForRecording = true;
		world.a.lastProcessedPos = 4;
		auto* set = world.a.paramManager.getPatchedParamSet();
		ClipParamValue* edited = set->getClipValueStorage(p);
		ClipParamValue* other = world.b.paramManager.getPatchedParamSet()->getClipValueStorage(p);
		const int32_t other_before = other->getValue();
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* lane = patchedLane(memory, world, world.a, p);
		const int32_t sent = set->knobPosToParamValue(20, lane);
		CHECK(sent != edited->getValue());
		LearnedKnobs midi(world);
		midi.learnParam(1, p);

		startRecording();
		parameter_test::failAllocationsAfter(0, 1000);
		midi.send(1, LearnedKnobs::at(20));
		parameter_test::resetAllocator();
		stopRecording();

		LONGS_EQUAL(0, set->params[p].nodeCount());
		LONGS_EQUAL(sent, edited->getValue());
		LONGS_EQUAL(other_before, other->getValue());
		LinkedWorld::forgetUndo();
	}
}

// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)

namespace {
int32_t patchedValue(InstrumentClip& clip, int32_t param) {
	return clip.paramManager.getPatchedParamSet()->params[param].getCurrentValue();
}
} // namespace

// A CC learned to a command is the command's, as the firmware looks its commands up before its parameters
// (PlaybackHandler::midiCCReceived()). So a knob learned to the same CC isn't turned, and nothing waits for a song's
// write. The command here is a clip's mute, and the CC's value zero, which the firmware uses up and does nothing
// on: the tests don't link what a command does.
TEST(TrackLinkTests, ACCLearnedToACommandIsntOfferedToParameters) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr int32_t p = params::LOCAL_LPF_FREQ;
	constexpr uint8_t cc = 9;
	LearnedKnobs midi(world);
	midi.learnParam(cc, p);
	midi.send(cc, LearnedKnobs::at(20));
	const int32_t turned = patchedValue(world.a, p);

	world.b.muteMIDICommand.cable = &midi.cable();
	world.b.muteMIDICommand.channelOrZone = IS_A_CC;
	world.b.muteMIDICommand.noteOrCC = cc;
	midi.send(cc, 0);
	LONGS_EQUAL(turned, patchedValue(world.a, p));
	{
		Output::SongWrite writing(&world.song);
		midi.send(cc, 0);
	}
	LONGS_EQUAL(turned, patchedValue(world.a, p));

	// Without the command, the same message turns the knob.
	world.b.muteMIDICommand.clear();
	midi.send(cc, 0);
	CHECK(patchedValue(world.a, p) != turned);
	LinkedWorld::forgetUndo();
}

// A CC on an MPE member channel is per-note expression: the firmware keeps it as the channel's value for the next
// note, and offers it to no learned knob, so nothing waits for a song's write either.
TEST(TrackLinkTests, AnMPEMemberChannelsCCIsntOfferedToLearnedParameters) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr int32_t p = params::LOCAL_LPF_FREQ;
	constexpr uint8_t cc = 74;
	constexpr uint8_t member = 2;
	LearnedKnobs midi(world);
	midi.learnParam(cc, p, false, member);
	const int32_t before = patchedValue(world.a, p);
	auto& port = midi.cable().ports[MIDI_DIRECTION_INPUT_TO_DELUGE];

	port.mpeLowerZoneLastMemberChannel = 3;
	midi.send(cc, 100, member);
	LONGS_EQUAL(before, patchedValue(world.a, p));
	LONGS_EQUAL((100 - 64) << 9, midi.cable().inputChannels[member].defaultInputMPEValues[1]);
	{
		Output::SongWrite writing(&world.song);
		midi.send(cc, 90, member);
	}
	LONGS_EQUAL(before, patchedValue(world.a, p));
	LONGS_EQUAL((90 - 64) << 9, midi.cable().inputChannels[member].defaultInputMPEValues[1]);

	// With no MPE zone, the channel is an ordinary one and the same message turns the knob.
	port.mpeLowerZoneLastMemberChannel = 0;
	midi.send(cc, 100, member);
	CHECK(patchedValue(world.a, p) != before);
	LinkedWorld::forgetUndo();
}

// Pitch bend learned to a parameter sets it (PlaybackHandler::pitchBendReceived()). While a song is written the
// edit waits, and is made once the song is written.
TEST(TrackLinkTests, PitchBendLearnedToAParameterWaitsForASongWrite) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr int32_t p = params::LOCAL_LPF_FREQ;
	LearnedKnobs midi(world);
	midi.learnBend(p);

	midi.bend(0, 96);
	LONGS_EQUAL(LearnedKnobs::bent(0, 96), patchedValue(world.a, p));
	{
		Output::SongWrite writing(&world.song);
		midi.bend(0, 32);
		LONGS_EQUAL(LearnedKnobs::bent(0, 96), patchedValue(world.a, p));
	}
	LONGS_EQUAL(LearnedKnobs::bent(0, 32), patchedValue(world.a, p));
	LinkedWorld::forgetUndo();
}

// Pitch bend is learned to two synths. The first's clip records, so its edit is made as the bend arrives during a
// song's write; the second's waits. Handling the bend again for the second mustn't reach the first: a CC has
// moved the first's parameter since, and the bend made again would put it back.
TEST(TrackLinkTests, APitchBendARecordingClipTookIsntMadeAgainOnceTheSongIsWritten) {
	LinkedWorld world;
	world.output.setTrackLink(false);
	constexpr int32_t p = params::LOCAL_LPF_FREQ;
	LearnedKnobs midi(world);
	SoundInstrument& other_output = world.addSynth();
	InstrumentClip& waiting = world.addClip(other_output);
	makeActive(world.song, other_output, &waiting);
	world.a.armedForRecording = true;
	world.a.lastProcessedPos = 4;
	waiting.armedForRecording = false;

	midi.learnBend(p);
	midi.learnParam(7, p);
	ParamDescriptor descriptor;
	descriptor.setToHaveParamOnly(p);
	CHECK(other_output.learnKnob(&midi.cable(), descriptor, LearnedKnobs::kBend, 0, 0, &world.song));
	const int32_t waiting_before = patchedValue(waiting, p);

	startRecording();
	int32_t recorded_at_once = 0;
	int32_t waited_during_write = 0;
	int32_t turned_since = 0;
	{
		Output::SongWrite writing(&world.song);
		midi.bend(0, 96);
		recorded_at_once = patchedValue(world.a, p);
		waited_during_write = patchedValue(waiting, p);
		world.a.lastProcessedPos = 8;
		midi.send(7, LearnedKnobs::at(-20));
		turned_since = patchedValue(world.a, p);
		world.a.lastProcessedPos = 12;
	}
	const int32_t recording_after = patchedValue(world.a, p);
	const int32_t waiting_after = patchedValue(waiting, p);
	stopRecording();

	LONGS_EQUAL(LearnedKnobs::bent(0, 96), recorded_at_once);
	LONGS_EQUAL(waiting_before, waited_during_write);
	CHECK(turned_since != recorded_at_once);
	LONGS_EQUAL(LearnedKnobs::bent(0, 96), waiting_after);
	LONGS_EQUAL(turned_since, recording_after);

	LinkedWorld::forgetUndo();
}
