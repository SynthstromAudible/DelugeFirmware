// MIDI input reaching the firmware's own instruments. Everything from PlaybackHandler::midiCCReceived() and
// pitchBendReceived() to the parameter is the firmware's: the dispatch, each instrument's way of passing the message
// on (SoundInstrument, Kit and its SoundDrums, AudioOutput), the learned-knob handlers and MIDI Follow.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/patch_cable_strength/fixed.h"
#include "gui/menu_item/patch_cable_strength/regular.h"
#include "gui/menu_item/source_selection/regular.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/misc.h"
#include <array>
#include <new>
#include <utility>

namespace params = deluge::modulation::params;

// The UI's navigation (gui/ui/ui.cpp). The firmware never goes back to showing no UI, as the tests begin: closing
// every UI keeps the last for getCurrentUI() to return (nullifyUIs()), for a song's load.
namespace deluge::gui {
// NOLINTBEGIN(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
extern int32_t numUIsOpen;
extern UI* lastUIBeforeNullifying;
// NOLINTEND(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
} // namespace deluge::gui
namespace {
// Shows no UI again after a test showed one, for the next test.
[[maybe_unused]] void showNoUI() {
	deluge::gui::numUIsOpen = 0;
	deluge::gui::lastUIBeforeNullifying = nullptr;
}
} // namespace

namespace {
class SilentCable final : public MIDICable {
public:
	void writeToFlash(uint8_t* /*memory*/) override {}
	char const* getDisplayName() override { return "test"; }
	void sendMessage(MIDIMessage /*message*/) override {}
	void sendSysex(const uint8_t* /*data*/, int32_t /*len*/) override {}
	[[nodiscard]] size_t sendBufferSpace() const override { return 0; }
	void writeReferenceAttributesToFile(Serializer& /*writer*/) override {}
};

// An object in the firmware's memory, as the firmware creates its songs, clips and drums.
template <typename T, typename... Args>
T* create(Args&&... args) {
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(T));
	CHECK(memory != nullptr);
	// The firmware's own memory, which the firmware's destruction of the song frees.
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	return new (memory) T(std::forward<Args>(args)...);
}

constexpr int32_t kPan = params::UNPATCHED_START + params::UNPATCHED_PAN;
constexpr uint8_t kBend = 128;

// A song with a synth, a kit with one sound drum, and an audio output, each with a clip which is its active one.
// Each is made by the calls the firmware makes for a new one, and the song is destroyed as the firmware destroys
// one it replaces, which destroys its clips and instruments. The test runner then checks nothing of it is left
// allocated (RunAllTests.cpp).
class Instruments {
public:
	Song* song = create<Song>();
	SoundInstrument* synth = nullptr;
	InstrumentClip* synth_clip = nullptr;
	Kit* kit = nullptr;
	InstrumentClip* kit_clip = nullptr;
	SoundDrum* drum = nullptr;
	NoteRow* row = nullptr;
	AudioOutput* audio = nullptr;
	AudioClip* audio_clip = nullptr;
	SilentCable cable;
	// Another controller, on another cable.
	SilentCable other;

	Instruments() {
		currentSong = song;
		// A tempo, which the firmware's clock divides by: 2,205 samples a tick.
		song->setTempoFromNumSamples(2205, false);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};

		// A synth, as a new song's first clip gets (Song::ensureAtLeastOneSessionClip()).
		ParamManagerForTimeline synth_params;
		synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &synth_params));
		CHECK(synth != nullptr);
		synth->setupAsBlankSynth(&synth_params);
		synth_clip = create<InstrumentClip>(song);
		synth_clip->loopLength = 96;
		CHECK(song->sessionClips.insertClipAtIndex(synth_clip, 0) == Error::NONE);
		CHECK(synth_clip->setInstrument(synth, song, &synth_params) == Error::NONE);
		song->addOutput(synth);
		synth->setActiveClip(stack(memory)->addTimelineCounter(synth_clip), PgmChangeSend::NEVER);

		// A kit, and a row with a sound drum, as loading a sample to a new row makes one (the sample browser).
		ParamManagerForTimeline kit_params;
		kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &kit_params));
		CHECK(kit != nullptr);
		kit_clip = create<InstrumentClip>(song);
		kit_clip->loopLength = 96;
		CHECK(song->sessionClips.insertClipAtIndex(kit_clip, 1) == Error::NONE);
		CHECK(kit_clip->setInstrument(kit, song, &kit_params) == Error::NONE);
		song->addOutput(kit);
		ParamManagerForTimeline drum_params;
		CHECK(drum_params.setupWithPatching() == Error::NONE);
		drum = create<SoundDrum>();
		Sound::initParams(&drum_params);
		kit->addDrum(drum);
		drum->setupAsSample(&drum_params);
		row = kit_clip->noteRows.insertNoteRowAtIndex(0);
		CHECK(row != nullptr);
		auto* kit_stack = stack(memory)->addTimelineCounter(kit_clip);
		row->setDrum(drum, kit, kit_stack->addNoteRow(0, row), nullptr, &drum_params);
		kit->setActiveClip(kit_stack, PgmChangeSend::NEVER);

		// An audio output and its clip, as a new audio clip gets (SessionView::createNewAudioClip()).
		audio = song->createNewAudioOutput(nullptr);
		CHECK(audio != nullptr);
		audio_clip = create<AudioClip>();
		audio_clip->loopLength = 96;
		CHECK(audio_clip->setOutput(stack(memory)->addTimelineCounter(audio_clip), audio) == Error::NONE);
		CHECK(song->sessionClips.insertClipAtIndex(audio_clip, 2) == Error::NONE);
		audio->setActiveClip(stack(memory)->addTimelineCounter(audio_clip), PgmChangeSend::NEVER);
	}
	~Instruments() {
		for (auto& channel : midiEngine.midiFollowChannelType) {
			channel.clear();
		}
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		// As the firmware replaces a song: the undo history goes first, then the song (LoadSongUI, Clear Song).
		actionLogger.deleteAllLogs();
		song->~Song();
		delugeDealloc(song);
		currentSong = nullptr;
	}
	Instruments(const Instruments&) = delete;
	Instruments& operator=(const Instruments&) = delete;
	Instruments(Instruments&&) = delete;
	Instruments& operator=(Instruments&&) = delete;

	ModelStack* stack(std::array<char, MODEL_STACK_MAX_SIZE>& memory) const {
		return setupModelStackWithSong(memory.data(), song);
	}

	// MIDI input as the MIDI engine hands it to the firmware.
	void cc(uint8_t number, uint8_t value, uint8_t channel = 0) { ccFrom(cable, number, value, channel); }
	static void ccFrom(MIDICable& from, uint8_t number, uint8_t value, uint8_t channel) {
		bool thru = false;
		playbackHandler.midiCCReceived(from, channel, number, value, &thru);
	}
	void bend(uint8_t lsb, uint8_t msb, uint8_t channel = 0) {
		bool thru = false;
		playbackHandler.pitchBendReceived(cable, channel, lsb, msb, &thru);
	}
	// The value a pitch bend sets a parameter to.
	static int32_t bent(uint8_t lsb, uint8_t msb) {
		return static_cast<int32_t>((((static_cast<uint32_t>(msb) << 7) | lsb) << 18) - 2147483648U);
	}

	// Learns a CC, or pitch bend as kBend, to a parameter of a synth, a drum, a kit or an audio output, by the
	// firmware's learnKnob(). The firmware guesses a new knob is relative until a CC says otherwise; the tests'
	// controllers are known.
	void learn(ModControllableAudio& to, uint8_t number, int32_t param, bool relative = false, uint8_t channel = 0) {
		ParamDescriptor descriptor;
		descriptor.setToHaveParamOnly(param);
		CHECK(to.learnKnob(&cable, descriptor, number, 0, channel, song));
		if (number != kBend) {
			to.midi_knobs.back().relative = relative;
		}
	}

	[[nodiscard]] int32_t ofSynth(int32_t patched) const {
		return synth_clip->paramManager.getPatchedParamSet()->params[patched].getCurrentValue();
	}
	[[nodiscard]] int32_t ofDrum(int32_t patched) const {
		return row->paramManager.getPatchedParamSet()->params[patched].getCurrentValue();
	}
	[[nodiscard]] int32_t ofKit(int32_t unpatched) const {
		return kit_clip->paramManager.getUnpatchedParamSet()->params[unpatched].getCurrentValue();
	}
	[[nodiscard]] int32_t ofAudio(int32_t unpatched) const {
		return audio_clip->paramManager.getUnpatchedParamSet()->params[unpatched].getCurrentValue();
	}
	// The synth's mod wheel: the expression its own use of CC 1 sets (MelodicInstrument::receivedCC()), which isn't
	// an edit of a parameter.
	[[nodiscard]] int32_t modWheel() const {
		ExpressionParamSet* expression = synth_clip->paramManager.getExpressionParamSet();
		return expression != nullptr ? expression->params[1].getCurrentValue() : 0;
	}
	static int32_t wheelAt(uint8_t value) { return static_cast<int32_t>(value) << 24; }
	// The four pans one CC is learned to in several tests: the synth's, the drum's, the kit's and the audio output's.
	[[nodiscard]] std::array<int32_t, 4> pans() const {
		return {ofSynth(params::LOCAL_PAN), ofDrum(params::LOCAL_PAN), ofKit(params::UNPATCHED_PAN),
		        ofAudio(params::UNPATCHED_PAN)};
	}
	void learnPans(uint8_t number, bool relative) {
		learn(*synth, number, params::LOCAL_PAN, relative);
		learn(*drum, number, params::LOCAL_PAN, relative);
		learn(*kit, number, kPan, relative);
		learn(*audio, number, kPan, relative);
	}
	// MIDI Follow's channel A, B or C, or a Track channel, set to a MIDI channel of the tests' controller.
	void follow(int32_t which, uint8_t channel) {
		midiEngine.midiFollowChannelType[which].cable = &cable;
		midiEngine.midiFollowChannelType[which].channelOrZone = channel;
	}
};
constexpr int32_t kFollowA = util::to_underlying(MIDIFollowChannelType::A);

// MIDI Follow's mapping of a CC to a sound's parameter, for a test, as the user's mapping file sets one.
class FollowMapping {
public:
	FollowMapping(uint8_t cc, uint8_t param) : cc_(cc), before_(midiFollow.ccToSoundParam.at(cc)) {
		midiFollow.ccToSoundParam.at(cc) = param;
	}
	~FollowMapping() { midiFollow.ccToSoundParam.at(cc_) = before_; }
	FollowMapping(const FollowMapping&) = delete;
	FollowMapping& operator=(const FollowMapping&) = delete;
	FollowMapping(FollowMapping&&) = delete;
	FollowMapping& operator=(FollowMapping&&) = delete;

private:
	uint8_t cc_;
	uint8_t before_;
};
} // namespace

TEST_GROUP(InstrumentInputTests){};

// A CC learned to a synth's knob reaches it through the synth's own forwarding
// (SoundInstrument::offerReceivedCCToLearnedParams()).
TEST(InstrumentInputTests, ASynthPassesALearnedCCToItsSound) {
	Instruments world;
	world.learn(*world.synth, 20, params::LOCAL_LPF_FREQ);
	const int32_t before = world.ofSynth(params::LOCAL_LPF_FREQ);
	world.cc(20, 100);
	const int32_t turned = world.ofSynth(params::LOCAL_LPF_FREQ);
	CHECK(turned != before);
	world.cc(20, 64);
	LONGS_EQUAL(0, world.ofSynth(params::LOCAL_LPF_FREQ));
	// Another CC, or the same on another channel, isn't the knob's.
	world.cc(21, 100);
	world.cc(20, 100, 1);
	LONGS_EQUAL(0, world.ofSynth(params::LOCAL_LPF_FREQ));
}

// The patch cable strength menu creates a route with the polarity it shows. Turned down to zero, the route is
// deleted; turned up again, it's created again with the polarity the menu shows, not its source's default.
TEST(InstrumentInputTests, APatchCableRecreatedFromItsMenuHasThePolarityItShows) {
	namespace menu_item = deluge::gui::menu_item;
	Instruments world;
	// The sound editor on the synth's clip, from the instrument clip view.
	setRootUILowLevel(&instrumentClipView);
	world.song->setCurrentClip(world.synth_clip);
	soundEditor.currentSound = world.synth;
	soundEditor.currentModControllable = world.synth;
	soundEditor.currentParamManager = &world.synth_clip->paramManager;
	soundEditor.patchingParamSelected = params::LOCAL_PITCH_ADJUST;
	menu_item::source_selection::regularMenu.s = PatchSource::LFO_GLOBAL_1;
	auto& menu = menu_item::patch_cable_strength::regularMenu;
	const Polarity shown =
	    FlashStorage::defaultPatchCablePolarity == Polarity::BIPOLAR ? Polarity::UNIPOLAR : Polarity::BIPOLAR;
	menu.beginSession(nullptr);
	menu.buttonAction(shown == Polarity::BIPOLAR ? deluge::hid::button::MIDI : deluge::hid::button::CV, true, false);
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	auto polarity = [&] {
		uint32_t c = cables->getPatchCableIndex(PatchSource::LFO_GLOBAL_1, menu.getDestinationDescriptor());
		CHECK(c != kNoSelection);
		return cables->patchCables[c].polarity;
	};
	for (int32_t value : {2500, 0, 2500}) {
		menu.setValue(value);
		menu.writeCurrentValue();
	}
	CHECK(polarity() == shown);
	menu.endSession();
	soundEditor.currentSound = nullptr;
	soundEditor.currentModControllable = nullptr;
	soundEditor.currentParamManager = nullptr;
	world.song->setCurrentClip(nullptr);
	showNoUI();
}

// A kit offers a CC to its own knobs, then to each of its clip's rows' sound drums
// (Kit::offerReceivedCCToLearnedParams()). One CC learned to both turns both.
TEST(InstrumentInputTests, AKitPassesALearnedCCToItsOwnKnobsAndItsDrums) {
	Instruments world;
	world.learn(*world.drum, 21, params::LOCAL_PAN);
	world.learn(*world.kit, 22, kPan);
	world.cc(21, 100);
	const int32_t drum_turned = world.ofDrum(params::LOCAL_PAN);
	CHECK(drum_turned != 0);
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
	world.cc(22, 90);
	const int32_t kit_turned = world.ofKit(params::UNPATCHED_PAN);
	CHECK(kit_turned != 0);
	LONGS_EQUAL(drum_turned, world.ofDrum(params::LOCAL_PAN));

	world.learn(*world.drum, 23, params::LOCAL_PAN);
	world.learn(*world.kit, 23, kPan);
	world.cc(23, 64);
	LONGS_EQUAL(0, world.ofDrum(params::LOCAL_PAN));
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
}

// The automation editor's right encoder turns the last step of two pads selected. Where both pads are past the clip's
// end there's no step of theirs to turn: the clip's last step, which the selection's end is clamped to, isn't theirs,
// so the turn leaves the clip's automation as it was.
TEST(InstrumentInputTests, TheAutomationEditorsRightEncoderLeavesAClipAloneOnTwoPadsPastItsEnd) {
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	// Two pads of the grid's sixteen span the clip.
	world.synth_clip->loopLength = 24;
	world.song->xZoom[NAVIGATION_CLIP] = 12;
	world.song->xScroll[NAVIGATION_CLIP] = 0;
	world.synth_clip->lastSelectedParamID = params::LOCAL_PAN;
	world.synth_clip->lastSelectedParamKind = params::Kind::PATCHED;
	automationView.onArrangerView = false;
	automationView.navSysId = NAVIGATION_CLIP;
	automationView.initPadSelection();
	automationView.padSelectionOn = true;
	deluge::gui::setRootUILowLevel(&automationView);
	AutoParam& pan = world.synth_clip->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN];
	const int32_t before = pan.getCurrentValue();

	automationView.padAction(4, 4, 127);
	automationView.padAction(5, 4, 127);
	const bool both_selected = automationView.multiPadPressSelected;
	automationView.modEncoderAction(1, 1);
	automationView.padAction(5, 4, 0);
	automationView.padAction(4, 4, 0);
	automationView.initPadSelection();
	automationView.padSelectionOn = false;
	world.song->setCurrentClip(nullptr);
	showNoUI();

	CHECK(both_selected);
	CHECK_FALSE(pan.isAutomated());
	LONGS_EQUAL(before, pan.getCurrentValue());
}

// An audio output passes a learned CC to its own knobs (AudioOutput::offerReceivedCCToLearnedParams()).
TEST(InstrumentInputTests, AnAudioOutputPassesALearnedCCToItsKnobs) {
	Instruments world;
	world.learn(*world.audio, 24, kPan);
	world.cc(24, 80);
	CHECK(world.ofAudio(params::UNPATCHED_PAN) != 0);
	world.cc(24, 64);
	LONGS_EQUAL(0, world.ofAudio(params::UNPATCHED_PAN));
}

// A learned knob turned while a region of its clip is step-edited sets the region as a step, also while the
// automation editor is shown with its interpolation on: that's for what the editor's grid and gold knobs write
// (AutomationEditorLayoutModControllable::editorInterpolation()), not every region write made while it's up.
TEST(InstrumentInputTests, ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown) {
	Instruments world;
	world.learn(*world.synth, 33, params::LOCAL_PAN);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* lane = world.stack(memory)
	                                    ->addTimelineCounter(world.synth_clip)
	                                    ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager)
	                                    ->getPatchedAutoParamFromId(params::LOCAL_PAN);
	AutoParam* pan = lane->autoParam;
	// A curve with a node either side of the region.
	CHECK(pan->setNodeAtPos(0, 0, false) >= 0);
	CHECK(pan->setNodeAtPos(72, 0, false) >= 0);

	setRootUILowLevel(&automationView);
	automationView.interpolationBefore = true;
	automationView.interpolationAfter = true;
	view.activeModControllableModelStack.setTimelineCounter(world.synth_clip);
	view.modPos = 24;
	view.modLength = 24;
	world.cc(33, 127);
	int32_t in = pan->getValuePossiblyAtPos(12, lane);
	int32_t out = pan->getValuePossiblyAtPos(30, lane);
	int32_t region = pan->getValuePossiblyAtPos(24, lane);
	view.modLength = 0;
	view.modPos = 0xFFFFFFFF;
	view.activeModControllableModelStack.setTimelineCounter(nullptr);
	automationView.initInterpolation();
	showNoUI();

	CHECK(region > 0);
	CHECK_EQUAL(0, in);
	CHECK_EQUAL(region, out);
}

// Pitch bend learned to a parameter reaches a synth, a kit and an audio output through each one's forwarding
// (offerReceivedPitchBendToLearnedParams()).
TEST(InstrumentInputTests, EveryInstrumentPassesLearnedPitchBendOn) {
	Instruments world;
	world.learn(*world.synth, kBend, params::LOCAL_PAN);
	world.learn(*world.kit, kBend, kPan);
	world.learn(*world.audio, kBend, kPan);
	auto pans = [&] {
		return std::array<int32_t, 3>{world.ofSynth(params::LOCAL_PAN), world.ofKit(params::UNPATCHED_PAN),
		                              world.ofAudio(params::UNPATCHED_PAN)};
	};
	world.bend(0, 96);
	for (int32_t pan : pans()) {
		LONGS_EQUAL(Instruments::bent(0, 96), pan);
	}
	world.bend(0, 32);
	for (int32_t pan : pans()) {
		LONGS_EQUAL(Instruments::bent(0, 32), pan);
	}
}

// Pitch bend learned to a kit drum's parameter sets it in the drum's row, as a CC learned to it does. The kit names
// the row to its drum; without it the drum's parameter was looked up among the kit's own, which has none of them
// (firmware error E411).
TEST(InstrumentInputTests, AKitPassesLearnedPitchBendToADrumsRow) {
	Instruments world;
	world.learn(*world.drum, kBend, params::LOCAL_PAN);
	world.bend(0, 96);
	LONGS_EQUAL(Instruments::bent(0, 96), world.ofDrum(params::LOCAL_PAN));
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
	world.bend(0, 32);
	LONGS_EQUAL(Instruments::bent(0, 32), world.ofDrum(params::LOCAL_PAN));
}

// MIDI Follow sends a CC to the parameter mapped to it in the clip the UI is in, through that clip's instrument
// (Output::getModelStackWithParam()): a synth's sound, a kit's selected drum or, with affect-entire, the kit itself,
// and an audio output.
TEST(InstrumentInputTests, MidiFollowTurnsTheCurrentClipsParameter) {
	Instruments world;
	world.follow(kFollowA, 5);
	constexpr uint8_t pan_cc = 10; // MIDI Follow's default CC for pan

	world.song->setCurrentClip(world.synth_clip);
	world.cc(pan_cc, 100, 5);
	const int32_t turned = world.ofSynth(params::LOCAL_PAN);
	CHECK(turned != 0);
	LONGS_EQUAL(0, world.ofDrum(params::LOCAL_PAN));
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
	LONGS_EQUAL(0, world.ofAudio(params::UNPATCHED_PAN));
	// Not on another channel.
	world.cc(pan_cc, 20, 6);
	LONGS_EQUAL(turned, world.ofSynth(params::LOCAL_PAN));

	world.song->setCurrentClip(world.kit_clip);
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	world.cc(pan_cc, 100, 5);
	CHECK(world.ofDrum(params::LOCAL_PAN) != 0);
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
	world.kit_clip->affectEntire = true;
	world.cc(pan_cc, 90, 5);
	CHECK(world.ofKit(params::UNPATCHED_PAN) != 0);

	world.song->setCurrentClip(world.audio_clip);
	world.cc(pan_cc, 80, 5);
	CHECK(world.ofAudio(params::UNPATCHED_PAN) != 0);
	LONGS_EQUAL(turned, world.ofSynth(params::LOCAL_PAN));
}

// Arrangement recording records a session clip's automation into the take it makes of it in the arrangement
// (Clip::possiblyCloneForArrangementRecording()). A CC MIDI Follow sends to the clip goes to the take too: the
// session clip keeps the automation it had.
TEST(InstrumentInputTests, MidiFollowRecordsArrangementAutomationIntoTheTake) {
	Instruments world;
	world.follow(kFollowA, 5);
	FollowMapping pan(20, params::LOCAL_PAN);
	world.song->setCurrentClip(world.synth_clip);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	// The take arrangement recording has made of the synth's clip, and is recording into.
	auto* take = create<InstrumentClip>(world.song);
	take->loopLength = 96;
	CHECK(take->setInstrument(world.synth, world.song, nullptr) == Error::NONE);
	CHECK(world.song->arrangementOnlyClips.insertClipAtIndex(take, 0) == Error::NONE);
	take->section = 255;
	take->beingRecordedFromClip = world.synth_clip;
	world.synth->setActiveClip(world.stack(memory)->addTimelineCounter(take), PgmChangeSend::NEVER);
	for (Clip* clip : {static_cast<Clip*>(world.synth_clip), static_cast<Clip*>(take)}) {
		// Playback sets each clip's position as it starts (Clip::setPos()); a clip's constructor leaves it unset.
		clip->lastProcessedPos = 0;
		clip->activeIfNoSolo = true;
		clip->armedForRecording = true;
	}
	currentPlaybackMode = &session;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.ticksLeftInCountIn = 0;

	world.cc(20, 100, 5);
	const bool session_automated =
	    world.synth_clip->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN].isAutomated();
	const bool take_automated = take->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN].isAutomated();
	playbackHandler.playbackState = 0;
	playbackHandler.recording = RecordingMode::OFF;
	currentPlaybackMode = nullptr;
	world.song->setCurrentClip(nullptr);
	take->beingRecordedFromClip = nullptr;

	CHECK_FALSE(session_automated);
	CHECK(take_automated);
}

// MIDI Follow's Track channels each send to one output's active clip. Which output a channel has is the firmware's
// to say (MidiFollow::getTracks()); here each of three channels turns one instrument, and no two the same one.
TEST(InstrumentInputTests, EachMidiFollowTrackChannelTurnsOneOutput) {
	Instruments world;
	constexpr uint8_t pan_cc = 10;
	for (int32_t t = 0; t < 3; ++t) {
		world.follow(kNumMIDIFollowChannelTypes + t, static_cast<uint8_t>(8 + t));
	}
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = true;
	std::array<bool, 4> turned_by_any{};
	for (int32_t t = 0; t < 3; ++t) {
		const auto before = world.pans();
		world.cc(pan_cc, 100, static_cast<uint8_t>(8 + t));
		const auto after = world.pans();
		int32_t turned = 0;
		for (size_t i = 0; i < before.size(); ++i) {
			if (after.at(i) != before.at(i)) {
				++turned;
				CHECK_FALSE(turned_by_any.at(i));
				turned_by_any.at(i) = true;
			}
		}
		LONGS_EQUAL(1, turned);
	}
	// With affect-entire the kit's channel turns the kit, not its drum.
	CHECK(turned_by_any[0]);
	CHECK_FALSE(turned_by_any[1]);
	CHECK(turned_by_any[2]);
	CHECK(turned_by_any[3]);
}

// The sound editor's Master menu and its Vibrato item, which menus.cpp defines without declaring.
namespace deluge::gui {
// NOLINTBEGIN(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
extern menu_item::HorizontalMenu soundMasterMenu;
extern menu_item::patch_cable_strength::Fixed vibratoMenu;
// NOLINTEND(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
} // namespace deluge::gui

// A horizontal menu notifies the value an item's edit sets. Turning Vibrato, a patch cable's strength, on a synth
// with every cable slot used and without that route is refused, showing too many patch cables, which the menu leaves
// showing rather than replacing it with a notification of the value the edit didn't change. With a free slot, the
// edit creates the route and the menu notifies its value.
TEST(InstrumentInputTests, AHorizontalMenuLeavesARefusedCableEditsErrorShowing) {
	using deluge::gui::soundMasterMenu;
	using deluge::gui::vibratoMenu;
	Instruments world;
	setRootUILowLevel(&instrumentClipView);
	world.song->setCurrentClip(world.synth_clip);
	soundEditor.currentSound = world.synth;
	soundEditor.currentModControllable = world.synth;
	soundEditor.currentParamManager = &world.synth_clip->paramManager;
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	for (int32_t p = params::LOCAL_OSC_A_VOLUME; cables->numPatchCables < kMaxNumPatchCables; ++p) {
		cables->patchCables[cables->numPatchCables++].setup(PatchSource::VELOCITY, p, 0x10000000);
	}
	const uint32_t horizontal = runtimeFeatureSettings.get(RuntimeFeatureSettingType::HorizontalMenus);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
	soundMasterMenu.beginSession(&vibratoMenu);
	vibratoMenu.readCurrentValue();
	firmware_host::shownError() = Error::NONE;
	firmware_host::notificationsShown() = 0;
	soundMasterMenu.selectEncoderAction(1);
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	CHECK_EQUAL(0, firmware_host::notificationsShown());

	--cables->numPatchCables;
	firmware_host::shownError() = Error::NONE;
	soundMasterMenu.selectEncoderAction(1);
	CHECK(firmware_host::shownError() == Error::NONE);
	CHECK_EQUAL(1, firmware_host::notificationsShown());
	CHECK(cables->getPatchCableIndex(PatchSource::LFO_GLOBAL_1, vibratoMenu.getDestinationDescriptor())
	      != kNoSelection);

	runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, horizontal);
	soundEditor.currentSound = nullptr;
	soundEditor.currentModControllable = nullptr;
	soundEditor.currentParamManager = nullptr;
	world.song->setCurrentClip(nullptr);
	showNoUI();
}
