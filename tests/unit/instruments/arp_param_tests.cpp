// The arpeggiator's parameters, reached each way the firmware reaches them: MIDI Follow's CCs in and its feedback out,
// its mapping file, the arp's menus, a CC or gold knob learned from one of them and saved with the song, automation
// played into the arpeggiator, and the song file's text. A synth's, a kit drum's and a kit's are checked, as the
// firmware reaches each, against values recorded from main (recording.h, recorded/), so moving where the parameters
// are kept leaves each as it's recorded. And the notes the arp plays with them, heard as sequenced notes play
// (TEST_GROUP(ArpOutputTests)).
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/menu_item/arpeggiator/arp_unpatched_param.h"
#include "gui/menu_item/arpeggiator/rate.h"
#include "gui/menu_item/arpeggiator/rhythm.h"
#include "gui/menu_item/arpeggiator/sequence_length.h"
#include "gui/menu_item/randomizer/randomizer_unpatched_param.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/audio_clip_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "heard_notes.h"
#include "instruments.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_follow.h"
#include "midi_out.h"
#include "model/action/action_logger.h"
#include "recording.h"
#include "render_values.h"
#include "song_files.h"
#include <algorithm>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// The arp's menu items for its parameters (menus.cpp).
namespace deluge::gui {
extern menu_item::arpeggiator::Rate arpRateMenu;
extern menu_item::arpeggiator::ArpUnpatchedParam arpGateMenu;
extern menu_item::arpeggiator::KitRate arpKitRateMenu;
extern menu_item::arpeggiator::Rhythm arpRhythmMenu;
extern menu_item::arpeggiator::SequenceLength arpSequenceLengthMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam spreadGateMenu;
extern menu_item::randomizer::RandomizerSoundOnlyUnpatchedParam spreadOctaveMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam spreadVelocityMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam ratchetAmountMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam ratchetProbabilityMenu;
extern menu_item::randomizer::RandomizerNonKitSoundUnpatchedParam chordPolyphonyMenu;
extern menu_item::randomizer::RandomizerNonKitSoundUnpatchedParam chordProbabilityMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam randomizerNoteProbabilityMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam swapProbabilityMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam bassProbabilityMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam glideProbabilityMenu;
extern menu_item::randomizer::RandomizerUnpatchedParam reverseProbabilityMenu;
} // namespace deluge::gui

namespace {
using deluge::gui::menu_item::IntegerContinuous;
using deluge::gui::menu_item::UnpatchedParam;
using render_values::Owner;
using Memory = std::array<char, MODEL_STACK_MAX_SIZE>;

// Each arp parameter's menu item: the arp's own, its pattern's and its randomizer's, and the kit's arp rate.
std::vector<UnpatchedParam*> arpMenus() {
	namespace gui = deluge::gui;
	return {&gui::arpGateMenu,           &gui::arpKitRateMenu,       &gui::arpRhythmMenu,
	        &gui::arpSequenceLengthMenu, &gui::spreadGateMenu,       &gui::spreadOctaveMenu,
	        &gui::spreadVelocityMenu,    &gui::ratchetAmountMenu,    &gui::ratchetProbabilityMenu,
	        &gui::chordPolyphonyMenu,    &gui::chordProbabilityMenu, &gui::randomizerNoteProbabilityMenu,
	        &gui::swapProbabilityMenu,   &gui::bassProbabilityMenu,  &gui::glideProbabilityMenu,
	        &gui::reverseProbabilityMenu};
}

// The arp parameters' names in a song file, which stay when parameters move or are renumbered.
std::vector<std::string> arpNames() {
	std::vector<std::string> names;
	for (int32_t p = params::UNPATCHED_FIRST_ARP_PARAM; p < params::UNPATCHED_LAST_ARP_PARAM; ++p) {
		names.emplace_back(params::paramNameForFile(params::Kind::UNPATCHED_SOUND, params::UNPATCHED_START + p));
	}
	names.emplace_back(
	    params::paramNameForFile(params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_START + params::UNPATCHED_ARP_RATE));
	return names;
}

// A parameter's name in a song file, which stays when parameters move or are renumbered.
std::string nameOf(ModelStackWithAutoParam const* stack) {
	const params::Kind kind = stack->paramCollection->getParamKind();
	switch (kind) {
	case params::Kind::PATCHED:
		return params::paramNameForFile(kind, stack->paramId);
	case params::Kind::UNPATCHED_SOUND:
	case params::Kind::UNPATCHED_GLOBAL:
		return params::paramNameForFile(kind, params::UNPATCHED_START + stack->paramId);
	default:
		return std::format("kind {} param {}", static_cast<int32_t>(kind), stack->paramId);
	}
}

// Where the arp's parameters are edited: a synth, a kit's drum, and the kit, with affect-entire; and for MIDI Follow,
// an audio output, which has an arp rate of its own though nothing arpeggiates it.
enum class Where { SYNTH, DRUM, KIT, AUDIO };
constexpr std::array<Where, 3> kArpOwners{Where::SYNTH, Where::DRUM, Where::KIT};
constexpr std::array<Where, 4> kFollowed{Where::SYNTH, Where::DRUM, Where::KIT, Where::AUDIO};

char const* nameOf(Where where) {
	switch (where) {
	case Where::SYNTH:
		return "synth";
	case Where::DRUM:
		return "drum";
	case Where::KIT:
		return "kit";
	case Where::AUDIO:
		return "audio";
	}
	return "";
}

constexpr uint8_t kFollowChannel = 5;
// MIDI Follow's mark of a CC it maps to no parameter (midi_follow.cpp).
constexpr uint8_t kNoParam = 255;

// The tests' instruments, the arp on for each, with what's edited where the firmware finds it: the current clip, a
// kit's selected drum and affect-entire, the view's active mod controls and the sound editor's.
class ArpWorld {
public:
	Instruments world;

	ArpWorld() {
		world.synth_clip->arpSettings.mode = ArpMode::ARP;
		world.drum->arpSettings.mode = ArpMode::ARP;
		world.kit_clip->arpSettings.mode = ArpMode::ARP;
		world.kit->selectedDrum = world.drum;
	}
	~ArpWorld() {
		soundEditor.currentSound = nullptr;
		soundEditor.currentModControllable = nullptr;
		soundEditor.currentParamManager = nullptr;
		soundEditor.currentArpSettings = nullptr;
		// The clip view has a clip shown, as it always has, while its mod controls are let go.
		world.song->setCurrentClip(world.synth_clip);
		view.setActiveModControllableTimelineCounter(nullptr);
		world.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	ArpWorld(const ArpWorld&) = delete;
	ArpWorld& operator=(const ArpWorld&) = delete;
	ArpWorld(ArpWorld&&) = delete;
	ArpWorld& operator=(ArpWorld&&) = delete;

	[[nodiscard]] Clip* clipOf(Where where) const {
		switch (where) {
		case Where::SYNTH:
			return world.synth_clip;
		case Where::DRUM:
		case Where::KIT:
			return world.kit_clip;
		case Where::AUDIO:
			return world.audio_clip;
		}
		return nullptr;
	}
	[[nodiscard]] ModControllable& controlsOf(Where where) const {
		switch (where) {
		case Where::SYNTH:
			return *world.synth;
		case Where::DRUM:
			return *world.drum;
		case Where::KIT:
			return *world.kit;
		case Where::AUDIO:
			return *world.audio;
		}
		return *world.synth;
	}
	[[nodiscard]] ParamManager& managerOf(Where where) const {
		return where == Where::DRUM ? world.row->paramManager : clipOf(where)->paramManager;
	}
	static Owner ownerOf(Where where) {
		switch (where) {
		case Where::SYNTH:
		case Where::DRUM:
			return Owner::SOUND;
		case Where::KIT:
			return Owner::KIT;
		case Where::AUDIO:
			return Owner::AUDIO_OUTPUT;
		}
		return Owner::SOUND;
	}

	// Makes where's clip the one shown and edited, as entering it does, with the kit's drum or the kit itself edited.
	void show(Where where) const {
		firmware_host::showNoUI();
		deluge::gui::setRootUILowLevel(where == Where::AUDIO ? static_cast<RootUI*>(&audioClipView)
		                                                     : static_cast<RootUI*>(&instrumentClipView));
		world.kit_clip->affectEntire = where == Where::KIT;
		world.song->setCurrentClip(clipOf(where));
		view.setActiveModControllableTimelineCounter(clipOf(where));
	}
	// Opens the sound editor on a menu item for where, as the arp's menus open it, returning whether it's shown there.
	bool open(Where where, deluge::gui::menu_item::IntegerContinuous* menu) const {
		show(where);
		return soundEditor.setup(clipOf(where), menu, 0) && menu->isRelevant(soundEditor.currentModControllable, 0);
	}
	// The arp parameters' menu items shown for where.
	[[nodiscard]] std::vector<UnpatchedParam*> menusFor(Where where) const {
		std::vector<UnpatchedParam*> shown;
		for (UnpatchedParam* menu : arpMenus()) {
			if (open(where, menu)) {
				shown.push_back(menu);
			}
		}
		return shown;
	}

	// The model stack for what where's clip has edited, as MIDI Follow builds it.
	ModelStackWithTimelineCounter* clipStack(Memory& memory, Where where) const {
		return world.stack(memory)->addTimelineCounter(clipOf(where));
	}
	// The parameter MIDI Follow's mapping reaches with a CC where it's shown, or nullptr.
	ModelStackWithAutoParam* followed(Memory& memory, Where where, uint8_t cc) const {
		ModelStackWithAutoParam* stack =
		    midiFollow.getModelStackWithParam(clipStack(memory, where), clipOf(where), midiFollow.ccToSoundParam.at(cc),
		                                      midiFollow.ccToGlobalParam.at(cc), false);
		return stack != nullptr && stack->autoParam != nullptr ? stack : nullptr;
	}
	// A parameter where, as the sound engine reads it.
	[[nodiscard]] int64_t rendered(ModelStackWithAutoParam const* stack) const { return render_values::of(stack); }
	// The arp parameter a menu item edits, as the sound engine reads it, the sound editor open on it.
	int64_t rendered(UnpatchedParam* menu) const {
		Memory memory{};
		return render_values::of(menu->getModelStack(memory.data()));
	}
	// The name in a song file of the parameter a menu item edits, the sound editor open on it.
	static std::string nameOf(UnpatchedParam* menu) {
		Memory memory{};
		return ::nameOf(menu->getModelStack(memory.data()));
	}
};

// MIDI Follow on channel A, sending its feedback there too, for as long as this lives.
class Following {
public:
	explicit Following(Instruments& world)
	    : feedback_(midiEngine.midiFollowFeedbackChannelType), filter_(midiEngine.midiFollowFeedbackFilter) {
		world.follow(kFollowA, kFollowChannel);
		midiEngine.midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::A;
		midiEngine.midiFollowFeedbackFilter = false;
	}
	~Following() {
		midiEngine.midiFollowFeedbackChannelType = feedback_;
		midiEngine.midiFollowFeedbackFilter = filter_;
		std::ranges::fill(midiFollow.timeLastCCSent, 0);
	}
	Following(const Following&) = delete;
	Following& operator=(const Following&) = delete;
	Following(Following&&) = delete;
	Following& operator=(Following&&) = delete;

private:
	MIDIFollowFeedbackChannelType feedback_;
	bool filter_;
};

// The CCs sent on MIDI Follow's channel, as "CC<number> <value>" each.
std::string followedCCs(std::vector<SentCC> const& sent) {
	std::string line;
	for (SentCC const& cc : sent) {
		if (cc.channel == kFollowChannel) {
			line += std::format("{}CC{} {}", line.empty() ? "" : " ", cc.number, cc.value);
		}
	}
	return line.empty() ? "none" : line;
}

// The CC values a MIDI Follow CC is sent at, in the tests of what it reaches: each end, the middle and either side.
constexpr std::array<uint8_t, 5> kFollowValues{0, 1, 64, 126, 127};

// A CC value for each CC, apart from the others' and from where a parameter starts.
uint8_t followValueFor(uint8_t cc) {
	return static_cast<uint8_t>(1 + ((cc * 37) % 125));
}
} // namespace

TEST_GROUP(ArpParamTests){};

// Firmware bug: the sound editor asks a menu item whether it's shown (MenuItem::checkPermissionToBeginSession()) before
// it sets its arp settings to the sound it's opened for (SoundEditor::setup()). The randomizer's items, shown only with
// the arp on (unless they also apply with it off), answer from the arp of the sound edited before, or from none
// (nullptr) if none was. Here a kit's drum, its arp off, edited before keeps the spread gate menu from opening for the
// synth, its arp on.
IGNORE_TEST(ArpParamTests, ARandomizerMenuIsShownByTheArpOfTheSoundItsOpenedFor) {
	ArpWorld arp;
	arp.world.drum->arpSettings.mode = ArpMode::OFF;
	CHECK(arp.open(Where::DRUM, &deluge::gui::arpGateMenu));
	CHECK(arp.open(Where::SYNTH, &deluge::gui::spreadGateMenu));
}

// Each CC MIDI Follow maps by default, sent to a synth, a kit's drum, a kit with affect-entire and an audio output on
// MIDI Follow's channel, reaches the parameter it's mapped to there (MidiFollow::handleReceivedCC()), which renders as
// recorded at each value: the arp's parameters among them, the kit's and the audio output's arp rate the only ones of
// the arp a global context reaches.
TEST(ArpParamTests, EachMidiFollowCCRendersAsRecorded) {
	Recording recording("midi_follow_ccs.txt");
	for (Where where : kFollowed) {
		ArpWorld arp;
		Following following(arp.world);
		arp.show(where);
		for (int32_t cc = 0; cc <= kMaxMIDIValue; ++cc) {
			Memory memory{};
			ModelStackWithAutoParam* stack = arp.followed(memory, where, static_cast<uint8_t>(cc));
			if (stack == nullptr) {
				continue;
			}
			const std::string name = nameOf(stack);
			std::vector<int64_t> values;
			for (uint8_t value : kFollowValues) {
				arp.world.cc(static_cast<uint8_t>(cc), value, kFollowChannel);
				values.push_back(arp.rendered(arp.followed(memory, where, static_cast<uint8_t>(cc))));
			}
			recording.check(std::format("{} CC{} {}", nameOf(where), cc, name), values);
		}
	}
	recording.finish();
}

// MIDI Follow's feedback sends each parameter it maps back on its CC at the value it's at
// (MidiFollow::sendCCWithoutModelStackForMidiFollowFeedback()): each set by its CC, the CCs sent back as recorded; then
// only an automated one's, the arp gate's or, globally, the arp rate's, as automation's feedback sends.
TEST(ArpParamTests, MidiFollowFeedbackSendsEachParameterOnItsCC) {
	Recording recording("midi_follow_feedback.txt");
	for (Where where : kFollowed) {
		ArpWorld arp;
		Following following(arp.world);
		arp.show(where);
		for (int32_t cc = 0; cc <= kMaxMIDIValue; ++cc) {
			Memory memory{};
			if (arp.followed(memory, where, static_cast<uint8_t>(cc)) != nullptr) {
				arp.world.cc(static_cast<uint8_t>(cc), followValueFor(static_cast<uint8_t>(cc)), kFollowChannel);
			}
		}
		SentMidi sent;
		midiFollow.sendCCWithoutModelStackForMidiFollowFeedback(false);
		recording.check(std::format("{} all", nameOf(where)), followedCCs(sent.ccs()));

		// The arp's gate, or a global context's arp rate, automated.
		const uint8_t automated_cc = where == Where::KIT || where == Where::AUDIO ? 51 : 50;
		Memory memory{};
		ModelStackWithAutoParam* stack = arp.followed(memory, where, automated_cc);
		CHECK(stack != nullptr);
		const int32_t old_value = stack->autoParam->getCurrentValue();
		CHECK(stack->autoParam->setNodeAtPos(0, INT32_MIN / 2, false) >= 0);
		CHECK(stack->autoParam->setNodeAtPos(48, INT32_MAX / 2, false) >= 0);
		stack->paramCollection->notifyParamModifiedInSomeWay(stack, old_value, true, false, true);
		midiFollow.sendCCWithoutModelStackForMidiFollowFeedback(true);
		recording.check(std::format("{} automated", nameOf(where)), followedCCs(sent.ccs()));
	}
	recording.finish();
}

// Each arp menu shown for a synth, a kit's drum and a kit edits its parameter (UnpatchedParam::writeCurrentValue()),
// which renders as recorded, sends MIDI Follow's feedback on its CC, and undoes to what it was.
TEST(ArpParamTests, EachArpMenuEditsItsParameterAndUndoes) {
	Recording recording("arp_menus.txt");
	for (Where where : kArpOwners) {
		ArpWorld arp;
		Following following(arp.world);
		for (UnpatchedParam* menu : arp.menusFor(where)) {
			CHECK(arp.open(where, menu));
			const std::string key = std::format("{} {}", nameOf(where), ArpWorld::nameOf(menu));
			menu->readCurrentValue();
			const int32_t shown = menu->getValue();
			const int64_t before = arp.rendered(menu);
			SentMidi sent;
			// Down from the top of the range (note probability starts at 100%), up from anywhere else.
			menu->selectEncoderAction(shown == menu->getMaxValue() ? -3 : 3);
			menu->readCurrentValue();
			const int64_t after = arp.rendered(menu);
			CHECK_TEXT(after != before, key.c_str());
			recording.check(key, std::format("{} to {}: {} to {}, {}", shown, menu->getValue(), before, after,
			                                 followedCCs(sent.ccs())));
			actionLogger.undo();
			CHECK(arp.open(where, menu));
			LONGLONGS_EQUAL_TEXT(before, arp.rendered(menu), key.c_str());
		}
	}
	recording.finish();
}

// Each arp parameter's automation plays into the arpeggiator: a node at the loop's start and another half way, each
// rendered as recorded where playback is (ParamManager::setPlayPos()).
TEST(ArpParamTests, EachArpParametersAutomationPlaysIntoTheArpeggiator) {
	Recording recording("arp_automation.txt");
	for (Where where : kArpOwners) {
		ArpWorld arp;
		for (UnpatchedParam* menu : arp.menusFor(where)) {
			CHECK(arp.open(where, menu));
			const std::string key = std::format("{} {}", nameOf(where), ArpWorld::nameOf(menu));
			Memory memory{};
			ModelStackWithAutoParam* stack = menu->getModelStack(memory.data());
			const int32_t old_value = stack->autoParam->getCurrentValue();
			CHECK(stack->autoParam->setNodeAtPos(0, INT32_MIN / 2, false) >= 0);
			CHECK(stack->autoParam->setNodeAtPos(48, INT32_MAX / 2, false) >= 0);
			stack->paramCollection->notifyParamModifiedInSomeWay(stack, old_value, true, false, true);
			std::vector<int64_t> values;
			for (uint32_t pos : {0U, 48U}) {
				Memory playing{};
				arp.managerOf(where).toForTimeline()->setPlayPos(pos, soundEditor.getCurrentModelStack(playing.data()),
				                                                 false);
				values.push_back(arp.rendered(menu));
			}
			CHECK_TEXT(values[0] != values[1], key.c_str());
			recording.check(key, values);
		}
	}
	recording.finish();
}

namespace {
// What a sound's or a kit's learned knobs reach, a line for each: a CC's number and channel, or a gold knob's mode and
// knob, and the parameter's name.
std::vector<std::string> knobsOf(char const* owner, ModControllableAudio& controls,
                                 ModelStackWithThreeMainThings* stack) {
	std::vector<std::string> lines;
	for (MIDIKnob& knob : controls.midi_knobs) {
		ModelStackWithAutoParam* param = controls.getParamFromMIDIKnob(knob, stack);
		lines.push_back(std::format("{} CC{} channel {}: {}", owner, knob.midiInput.noteOrCC,
		                            knob.midiInput.channelOrZone,
		                            param != nullptr && param->paramCollection != nullptr ? nameOf(param) : "nothing"));
	}
	return lines;
}
std::vector<std::string> goldKnobsOf(char const* owner, Sound& sound, ModelStackWithThreeMainThings* stack) {
	std::vector<std::string> lines;
	uint8_t& mode = *sound.getModKnobMode();
	const uint8_t was = mode;
	for (int32_t m = 0; m < kNumModButtons; ++m) {
		mode = m;
		for (int32_t k = 0; k < kNumPhysicalModKnobs; ++k) {
			ModelStackWithAutoParam* param = sound.getParamFromModEncoder(k, stack, false);
			lines.push_back(
			    std::format("{} gold knob {} {}: {}", owner, m, k,
			                param != nullptr && param->paramCollection != nullptr ? nameOf(param) : "nothing"));
		}
	}
	mode = was;
	return lines;
}

// Everything the song's synth, kit drum and kit have learned, the song's first synth, kit and drum.
std::vector<std::string> learnedIn(Song& song) {
	SoundInstrument* synth = nullptr;
	Kit* kit = nullptr;
	for (Output* output = song.firstOutput; output != nullptr; output = output->next) {
		if (output->type == OutputType::SYNTH && synth == nullptr) {
			synth = static_cast<SoundInstrument*>(output);
		}
		if (output->type == OutputType::KIT && kit == nullptr) {
			kit = static_cast<Kit*>(output);
		}
	}
	CHECK(synth != nullptr);
	CHECK(kit != nullptr);
	auto* synth_clip = static_cast<InstrumentClip*>(synth->getActiveClip());
	auto* kit_clip = static_cast<InstrumentClip*>(kit->getActiveClip());
	auto* drum = static_cast<SoundDrum*>(kit->firstDrum);
	int32_t row_index = 0;
	NoteRow* row = kit_clip->getNoteRowForDrum(drum, &row_index);
	CHECK(row != nullptr);

	Memory memory{};
	ModelStack* stack = setupModelStackWithSong(memory.data(), &song);
	auto* synth_stack =
	    stack->addTimelineCounter(synth_clip)->addOtherTwoThingsButNoNoteRow(synth, &synth_clip->paramManager);
	std::vector<std::string> lines = knobsOf("synth", *synth, synth_stack);
	std::ranges::copy(goldKnobsOf("synth", *synth, synth_stack), std::back_inserter(lines));
	Memory drum_memory{};
	auto* drum_stack = setupModelStackWithSong(drum_memory.data(), &song)
	                       ->addTimelineCounter(kit_clip)
	                       ->addNoteRow(row_index, row)
	                       ->addOtherTwoThings(drum, &row->paramManager);
	std::ranges::copy(knobsOf("drum", *drum, drum_stack), std::back_inserter(lines));
	std::ranges::copy(goldKnobsOf("drum", *drum, drum_stack), std::back_inserter(lines));
	Memory kit_memory{};
	auto* kit_stack = setupModelStackWithSong(kit_memory.data(), &song)
	                      ->addTimelineCounter(kit_clip)
	                      ->addOtherTwoThingsButNoNoteRow(kit, &kit_clip->paramManager);
	std::ranges::copy(knobsOf("kit", *kit, kit_stack), std::back_inserter(lines));
	return lines;
}

// Learns a CC to each arp menu shown for a synth, a kit's drum and a kit, as holding learn in a menu and turning a
// controller's knob learns it (MenuItemWithCCLearning::learnKnob()), each its own CC on the DIN port, and, for a
// sound, a gold knob to each, as turning one does, up to the sound's sixteen.
void learnFromEachArpMenu(ArpWorld& arp) {
	uint8_t next_cc = 20;
	for (Where where : kArpOwners) {
		int32_t gold = 0;
		for (UnpatchedParam* menu : arp.menusFor(where)) {
			CHECK(arp.open(where, menu));
			menu->learnKnob(&MIDIDeviceManager::dinMIDIPorts, next_cc++, 0, 3);
			if (where != Where::KIT && gold < kNumModButtons * kNumPhysicalModKnobs) {
				menu->learnKnob(nullptr, gold % kNumPhysicalModKnobs, gold / kNumPhysicalModKnobs, 255);
				++gold;
			}
		}
	}
}
} // namespace

// A CC and a gold knob learned from each arp menu reach its parameter, and the song saved and loaded back, each still
// reaches it: the song names each by the parameter's name (ModControllableAudio::writeTagsToFile(),
// Sound::writeTagsToFile()), which loads back to it.
TEST(ArpParamTests, KnobsLearnedFromTheArpsMenusLoadBackWithTheSong) {
	ArpWorld arp;
	learnFromEachArpMenu(arp);
	const std::vector<std::string> learned = learnedIn(*arp.world.song);
	// Each arp menu's parameter is reached by its CC.
	for (Where where : kArpOwners) {
		for (UnpatchedParam* menu : arp.menusFor(where)) {
			CHECK(arp.open(where, menu));
			const std::string name = std::format("{}: {}", nameOf(where), ArpWorld::nameOf(menu));
			const bool found = std::ranges::any_of(learned, [&](std::string const& line) {
				return line.starts_with(std::format("{} CC", nameOf(where))) && line.ends_with(ArpWorld::nameOf(menu));
			});
			CHECK_TEXT(found, name.c_str());
		}
	}
	std::string text = save(*arp.world.song);
	Song* loaded = load(text);
	CHECK(loaded != nullptr);
	const std::vector<std::string> read = learnedIn(*loaded);
	loaded->~Song();
	delugeDealloc(loaded);
	std::string differences;
	for (size_t i = 0; i < std::max(learned.size(), read.size()); ++i) {
		std::string const& was = i < learned.size() ? learned[i] : "";
		std::string const& is = i < read.size() ? read[i] : "";
		if (was != is) {
			differences += std::format("saved \"{}\", loaded \"{}\"\n", was, is);
		}
	}
	STRCMP_EQUAL("", differences.c_str());
}

namespace {
// Which owns each line of a song file, read in order: SONG for the song's own; each output in <instruments>, SYNTH01,
// KIT01 (KIT01_SOUNDDRUM01, KIT01_MIDIDRUM01 or KIT01_GATEDRUM01 for its drums), AUDIO01, MIDI01 or CV01; and each
// clip in <sessionClips> after the output it names, SYNTH01_CLIP01 (KIT01_CLIP01_SOUNDDRUM01 for a note row's
// parameters, after the drum it names): each numbered in the order the file writes them. A line belongs to the element
// it's in, or opens.
class SongFileOwners {
public:
	std::string ownerOf(std::string_view line) {
		if (line.starts_with("</")) {
			open_.pop_back();
			return owner();
		}
		if (line.starts_with("<")) {
			open(std::string(line.substr(1, line.find_first_of(" \t/>", 1) - 1)));
		}
		nameAfterWhatItsOf(line);
		std::string owner_of_line = owner();
		// An element closed on the line it ends on, or a tag holding text closed on its own line
		if (line.starts_with("<") && (line.ends_with("/>") || line.find("</") != std::string_view::npos)) {
			open_.pop_back();
		}
		else if (!line.starts_with("<") && line.ends_with("/>")) {
			open_.pop_back();
		}
		return owner_of_line;
	}

private:
	struct Element {
		std::string name;
		std::string owner;
		// A clip's output
		std::string output;
	};
	std::vector<Element> open_;
	std::map<std::string, int32_t> numbered_;
	std::map<std::string, std::string> outputs_by_name_;
	// Each kit's drums, in order, as SOUNDDRUM01
	std::map<std::string, std::vector<std::string>> drums_of_;

	[[nodiscard]] std::string owner() const { return open_.empty() ? "SONG" : open_.back().owner; }
	// An output's name, as an attribute of its own; a clip's, naming the output it's of; and a note row's, naming the
	// drum it's of
	void nameAfterWhatItsOf(std::string_view line) {
		const size_t equals = line.find("=\"");
		if (open_.size() < 2 || line.starts_with("<") || equals == std::string_view::npos) {
			return;
		}
		const std::string attribute(line.substr(0, equals));
		const size_t start = equals + 2;
		const std::string value(line.substr(start, line.find('"', start) - start));
		const std::string& parent = open_[open_.size() - 2].name;
		if (parent == "instruments" && (attribute == "presetName" || attribute == "name") && !value.empty()) {
			outputs_by_name_.try_emplace(value, open_.back().owner);
		}
		else if (parent == "sessionClips" && (attribute == "instrumentPresetName" || attribute == "trackName")) {
			auto output = outputs_by_name_.find(value);
			if (output != outputs_by_name_.end()) {
				std::string prefix = output->second + "_CLIP";
				open_.back().owner = std::format("{}{:02}", prefix, ++numbered_[prefix]);
				open_.back().output = output->second;
			}
		}
		else if (parent == "noteRows" && attribute == "drumIndex" && open_.size() >= 3) {
			const Element& clip = open_[open_.size() - 3];
			const std::vector<std::string>& drums = drums_of_[clip.output];
			const size_t index = std::stoul(value);
			if (index < drums.size()) {
				open_.back().owner = std::format("{}_{}", clip.owner, drums[index]);
			}
		}
	}
	static std::string outputLabel(const std::string& name) {
		if (name == "sound") {
			return "SYNTH";
		}
		if (name == "kit") {
			return "KIT";
		}
		if (name == "audioTrack") {
			return "AUDIO";
		}
		if (name == "midiChannel") {
			return "MIDI";
		}
		if (name == "cvChannel") {
			return "CV";
		}
		return name;
	}
	static std::string drumLabel(const std::string& name) {
		if (name == "midiOutput") {
			return "MIDIDRUM";
		}
		if (name == "gateOutput") {
			return "GATEDRUM";
		}
		return "SOUNDDRUM";
	}
	void open(std::string name) {
		std::string parent = open_.empty() ? "" : open_.back().name;
		std::string prefix;
		if (parent == "instruments") {
			prefix = outputLabel(name);
		}
		else if (parent == "soundSources") {
			prefix = owner() + "_" + drumLabel(name);
		}
		else if (parent == "sessionClips") {
			// Named once the clip's attributes name its output
			prefix = "CLIP";
		}
		else if (parent == "noteRows") {
			prefix = owner() + "_ROW";
		}
		std::string owns = prefix.empty() ? owner() : std::format("{}{:02}", prefix, ++numbered_[prefix]);
		if (parent == "soundSources") {
			drums_of_[owner()].push_back(owns.substr(owner().size() + 1));
		}
		open_.push_back({.name = std::move(name), .owner = std::move(owns)});
	}
};
} // namespace

// What a song writes for the arp's parameters: each line of the file naming one, as recorded, with each parameter of
// the synth's, the kit drum's, the kit's, the audio output's and the song's set apart, the arp gate automated, and a CC
// and gold knob learned from each arp menu. A move of where the parameters are kept leaves the file as it was, which
// firmware before the move reads. Each line is keyed by its owner and its place among that owner's (SongFileOwners), so
// a change to one owner's lines leaves the others' keys as they were.
TEST(ArpParamTests, ASongWritesItsArpParametersAsRecorded) {
	Recording recording("arp_song_file.txt");
	ArpWorld arp;
	learnFromEachArpMenu(arp);
	int32_t next = 1;
	for (Where where : kFollowed) {
		arp.show(where);
		for (int32_t cc = 0; cc <= kMaxMIDIValue; ++cc) {
			Memory memory{};
			if (arp.followed(memory, where, static_cast<uint8_t>(cc)) != nullptr) {
				arp.world.cc(static_cast<uint8_t>(cc), static_cast<uint8_t>(1 + (next++ % 125)), kFollowChannel);
			}
		}
	}
	for (Where where : kArpOwners) {
		CHECK(arp.open(where, &deluge::gui::arpGateMenu));
		Memory memory{};
		ModelStackWithAutoParam* stack = deluge::gui::arpGateMenu.getModelStack(memory.data());
		const int32_t old_value = stack->autoParam->getCurrentValue();
		CHECK(stack->autoParam->setNodeAtPos(0, INT32_MIN / 2, false) >= 0);
		CHECK(stack->autoParam->setNodeAtPos(48, INT32_MAX / 2, false) >= 0);
		stack->paramCollection->notifyParamModifiedInSomeWay(stack, old_value, true, false, true);
	}
	// Named, as the Deluge names each output it saves, so each clip names the one it's of
	arp.world.synth->name.set("SYNT000");
	arp.world.kit->name.set("KIT000");
	arp.world.audio->name.set("AUDIO1");
	const std::string text = save(*arp.world.song);
	const std::vector<std::string> names = arpNames();
	SongFileOwners owners;
	std::map<std::string, int32_t> lines_of;
	size_t start = 0;
	while (start < text.size()) {
		size_t end = text.find('\n', start);
		if (end == std::string::npos) {
			end = text.size();
		}
		std::string line = text.substr(start, end - start);
		start = end + 1;
		line.erase(0, line.find_first_not_of(" \t"));
		const std::string owner = owners.ownerOf(line);
		const bool names_one = std::ranges::any_of(names, [&](std::string const& name) {
			return line.find(std::format("{}=", name)) != std::string::npos
			       || line.find(std::format("<{}>", name)) != std::string::npos
			       || line.find(std::format("\"{}\"", name)) != std::string::npos;
		});
		if (names_one) {
			recording.check(std::format("{}_{:03}", owner, ++lines_of[owner]), line);
		}
	}
	recording.finish();
}

// MIDI Follow's mapping file names each mapped parameter (MidiFollow::writeDefaultsToFile()), and read back maps each
// CC to the parameter it did (MidiFollow::readDefaultsFromFile()): the arp's among them.
namespace {
// Writes MIDI Follow's mapping file (MIDIFollow.XML) and reads it back into emptied mappings, then puts every mapping
// and setting back as it was.
struct MappingFileRoundTrip {
	decltype(midiFollow.ccToSoundParam) sound = midiFollow.ccToSoundParam;
	decltype(midiFollow.ccToGlobalParam) global = midiFollow.ccToGlobalParam;
	decltype(midiFollow.soundParamToCC) sound_ccs = midiFollow.soundParamToCC;
	decltype(midiFollow.globalParamToCC) global_ccs = midiFollow.globalParamToCC;
	decltype(midiFollow.ccToSoundParam) read_sound{};
	decltype(midiFollow.ccToGlobalParam) read_global{};
	decltype(midiFollow.soundParamToCC) read_sound_ccs{};
	decltype(midiFollow.globalParamToCC) read_global_ccs{};
	std::vector<LearnedMIDI> channels{std::begin(midiEngine.midiFollowChannelType),
	                                  std::end(midiEngine.midiFollowChannelType)};
	MIDIFollowFeedbackChannelType feedback = midiEngine.midiFollowFeedbackChannelType;
	uint8_t root_note = midiEngine.midiFollowKitRootNote;
	bool display = midiEngine.midiFollowDisplayParam;
	MIDIFollowFeedbackAutomationMode automation = midiEngine.midiFollowFeedbackAutomation;
	bool filter = midiEngine.midiFollowFeedbackFilter;
	bool written = false;

	MappingFileRoundTrip() {
		firmware_host::CardIn card;
		CHECK(card.mounted == Error::NONE);
		written = midiFollow.writeDefaultsToFile();
		std::ranges::fill(midiFollow.ccToSoundParam, kNoParam);
		std::ranges::fill(midiFollow.ccToGlobalParam, kNoParam);
		std::ranges::fill(midiFollow.soundParamToCC, MIDI_CC_NONE);
		std::ranges::fill(midiFollow.globalParamToCC, MIDI_CC_NONE);
		midiFollow.readDefaultsFromFile();
		read_sound = midiFollow.ccToSoundParam;
		read_global = midiFollow.ccToGlobalParam;
		read_sound_ccs = midiFollow.soundParamToCC;
		read_global_ccs = midiFollow.globalParamToCC;
	}
	MappingFileRoundTrip(const MappingFileRoundTrip&) = delete;
	MappingFileRoundTrip& operator=(const MappingFileRoundTrip&) = delete;
	MappingFileRoundTrip(MappingFileRoundTrip&&) = delete;
	MappingFileRoundTrip& operator=(MappingFileRoundTrip&&) = delete;
	~MappingFileRoundTrip() {
		midiFollow.ccToSoundParam = sound;
		midiFollow.ccToGlobalParam = global;
		midiFollow.soundParamToCC = sound_ccs;
		midiFollow.globalParamToCC = global_ccs;
		std::ranges::copy(channels, std::begin(midiEngine.midiFollowChannelType));
		midiEngine.midiFollowFeedbackChannelType = feedback;
		midiEngine.midiFollowKitRootNote = root_note;
		midiEngine.midiFollowDisplayParam = display;
		midiEngine.midiFollowFeedbackAutomation = automation;
		midiEngine.midiFollowFeedbackFilter = filter;
	}
};

void addDifferences(std::string& differences, char const* what, auto const& was, auto const& is) {
	for (size_t i = 0; i < was.size(); ++i) {
		if (was[i] != is[i]) {
			differences += std::format("{}[{}]: was {}, read {}\n", what, i, was[i], is[i]);
		}
	}
}

} // namespace

// The sound mappings, which hold the arp's parameters for synths and drums, and the kit's arp rate, the one arp
// parameter mapped to a kit's or an audio clip's own parameters by default.
TEST(ArpParamTests, MidiFollowsMappingFileLoadsBackEachSoundMappingAndTheKitsArpRate) {
	std::string differences;
	{
		MappingFileRoundTrip trip;
		CHECK(trip.written);
		addDifferences(differences, "CC to sound parameter", trip.sound, trip.read_sound);
		addDifferences(differences, "sound parameter to CC", trip.sound_ccs, trip.read_sound_ccs);
		const uint8_t rate_cc = trip.global_ccs[params::UNPATCHED_ARP_RATE];
		CHECK(rate_cc != MIDI_CC_NONE);
		if (trip.read_global_ccs[params::UNPATCHED_ARP_RATE] != rate_cc) {
			differences += std::format("the kit's arp rate: was CC{}, read CC{}\n", rate_cc,
			                           trip.read_global_ccs[params::UNPATCHED_ARP_RATE]);
		}
		if (trip.read_global[rate_cc] != params::UNPATCHED_ARP_RATE) {
			differences += std::format("CC{}: read global parameter {}\n", rate_cc, trip.read_global[rate_cc]);
		}
	}
	STRCMP_EQUAL("", differences.c_str());
}

// Firmware bug: reading the mapping file gives every global parameter that shares a name with a sound parameter the
// sound parameter's CC, as MidiFollow::readDefaultMappingsFromFile() goes on to the global parameters after it has
// found a sound one. So once MIDIFollow.XML is on the card, the arp's CCs (and CC27, CC71, CC74, CC81 and CC82) move a
// kit's and an audio clip's own parameters too, which they don't before the file is first written, and the global EQ's
// CCs change.
IGNORE_TEST(ArpParamTests, MidiFollowsMappingFileLoadsBackEachGlobalMapping) {
	std::string differences;
	{
		MappingFileRoundTrip trip;
		CHECK(trip.written);
		addDifferences(differences, "CC to global parameter", trip.global, trip.read_global);
		addDifferences(differences, "global parameter to CC", trip.global_ccs, trip.read_global_ccs);
	}
	STRCMP_EQUAL("", differences.c_str());
}

// What the arpeggiator plays (TEST_GROUP(ArpOutputTests)): sequenced notes played and rendered as the audio routine
// plays and renders them (heard_notes.h), with the arp on and off, on a synth, a kit's drum with its own arp, and a kit
// with its arp across its rows. Its parameters are set from their menus, and each note heard is checked against what
// was recorded from main: its sound, note, velocity and when it starts and is released.
namespace {
constexpr int32_t kOutputBar = 384; // 4 beats of 96 ticks; the arp's default rate is a 16th (24 ticks)

// A sequenced note: which of the three notes (a synth's C, E or G, or a kit's row 0, 1 or 2), where and how long.
struct Placed {
	int32_t which;
	int32_t pos;
	int32_t length;
};
struct Pattern {
	char const* name;
	std::vector<Placed> notes;
};
// Short and long notes, one or several, held together or one after another.
std::vector<Pattern> const& patterns() {
	static const std::vector<Pattern> all{
	    {.name = "short note", .notes = {{0, 0, 12}}},
	    {.name = "long note", .notes = {{0, 0, kOutputBar}}},
	    {.name = "repeated notes", .notes = {{0, 0, 12}, {0, 96, 30}, {0, 192, 60}, {0, 288, 96}}},
	    {.name = "chord", .notes = {{0, 0, 192}, {1, 0, 192}, {2, 0, 192}}},
	    {.name = "staggered", .notes = {{0, 0, 288}, {1, 96, 192}, {2, 192, 48}}},
	    {.name = "short notes", .notes = {{0, 0, 12}, {1, 96, 12}, {2, 192, 12}, {0, 288, 12}}},
	};
	return all;
}
// A kit's drum has one note: only patterns of the first note.
bool playsOn(Where where, Pattern const& pattern) {
	return where != Where::DRUM || std::ranges::all_of(pattern.notes, [](Placed const& n) { return n.which == 0; });
}

// Arp parameters set from their menus (0 to 50 each), before the notes play.
struct Setting {
	IntegerContinuous* menu;
	int32_t value;
};
struct Variation {
	char const* name;
	std::vector<Setting> settings;
	bool unsynced = false; // The arp's rate off the tempo, as its sync menu sets it, for the rate to apply
};
// Each arp parameter turned from where it starts, on the notes the arp's most audible on: a chord, or a drum's long
// note. Each parameter of the arp's own (the arp rate the synth's patched one, the kit's its own).
std::vector<Variation> arpVariations(Where where) {
	namespace gui = deluge::gui;
	IntegerContinuous* rate = where == Where::KIT ? static_cast<IntegerContinuous*>(&gui::arpKitRateMenu)
	                                              : static_cast<IntegerContinuous*>(&gui::arpRateMenu);
	return {
	    {.name = "gate 10", .settings = {{&gui::arpGateMenu, 10}}},
	    {.name = "gate 45", .settings = {{&gui::arpGateMenu, 45}}},
	    {.name = "rate 35 unsynced", .settings = {{rate, 35}}, .unsynced = true},
	    {.name = "rhythm 4", .settings = {{&gui::arpRhythmMenu, 4}}},
	    {.name = "sequence length 1", .settings = {{&gui::arpSequenceLengthMenu, 1}}},
	    {.name = "spread gate 25", .settings = {{&gui::spreadGateMenu, 25}}},
	    {.name = "spread octave 25", .settings = {{&gui::spreadOctaveMenu, 25}}},
	    {.name = "spread velocity 25", .settings = {{&gui::spreadVelocityMenu, 25}}},
	    {.name = "ratchets 25", .settings = {{&gui::ratchetAmountMenu, 25}, {&gui::ratchetProbabilityMenu, 25}}},
	    {.name = "chords 25", .settings = {{&gui::chordPolyphonyMenu, 25}, {&gui::chordProbabilityMenu, 50}}},
	    {.name = "note probability 25", .settings = {{&gui::randomizerNoteProbabilityMenu, 25}}},
	    {.name = "swap probability 25", .settings = {{&gui::swapProbabilityMenu, 25}}},
	    {.name = "bass probability 25", .settings = {{&gui::bassProbabilityMenu, 25}}},
	    {.name = "glide probability 25", .settings = {{&gui::glideProbabilityMenu, 25}}},
	};
}
// The arp parameters which change notes with the arp off (Arpeggiator::noteOn()). Reverse probability does too, but
// only a sample's playback direction, which a synth hasn't got.
std::vector<Variation> offVariations() {
	namespace gui = deluge::gui;
	return {
	    {.name = "spread velocity 25", .settings = {{&gui::spreadVelocityMenu, 25}}},
	    {.name = "note probability 30", .settings = {{&gui::randomizerNoteProbabilityMenu, 30}}},
	};
}

// The arp's world with the kit's drums synths, so they sound without a sample: the drum it has and two more rows'.
class OutputWorld : public ArpWorld {
public:
	std::array<SoundDrum*, 3> drums{};

	OutputWorld() {
		world.synth_clip->loopLength = kOutputBar;
		world.kit_clip->loopLength = kOutputBar;
		world.drum->setupAsNewSynth(&world.row->paramManager);
		drums[0] = world.drum;
		for (int32_t index = 1; index < 3; ++index) {
			NoteRow* row = world.kit_clip->noteRows.insertNoteRowAtIndex(index);
			CHECK(row != nullptr);
			Memory memory{};
			auto* stack = world.stack(memory)->addTimelineCounter(world.kit_clip)->addNoteRow(index, row);
			ParamManagerForTimeline drum_params;
			CHECK(drum_params.setupWithPatching() == Error::NONE);
			auto* drum = create<SoundDrum>();
			Sound::initParams(&drum_params);
			world.kit->addDrum(drum);
			drum->setupAsNewSynth(&drum_params);
			row->setDrum(drum, world.kit, stack, nullptr, &drum_params);
			drums.at(index) = drum;
		}
	}

	// Plays the pattern with the arp where set to mode and the settings made, returning what's heard.
	std::string heard(Where where, ArpMode mode, Pattern const& pattern, Variation const* variation) {
		if (variation != nullptr) {
			for (Setting const& setting : variation->settings) {
				CHECK_TEXT(openAfterGate(where, setting.menu), variation->name);
				// Turned to the value, as the select encoder turns it
				setting.menu->readCurrentValue();
				setting.menu->selectEncoderAction(setting.value - setting.menu->getValue());
				setting.menu->readCurrentValue();
				LONGS_EQUAL_TEXT(setting.value, setting.menu->getValue(), variation->name);
			}
		}
		firmware_host::showNoUI();
		if (variation != nullptr && variation->unsynced) {
			arpSettingsOf(where).syncLevel = SYNC_LEVEL_NONE;
		}
		world.synth_clip->arpSettings.mode = where == Where::SYNTH ? mode : ArpMode::OFF;
		world.kit_clip->arpSettings.mode = where == Where::KIT ? mode : ArpMode::OFF;
		for (SoundDrum* drum : drums) {
			drum->arpSettings.mode = where == Where::DRUM ? mode : ArpMode::OFF;
		}
		for (Placed const& note : pattern.notes) {
			add(where, note);
		}
		heard_notes::Listener listener =
		    where == Where::SYNTH ? heard_notes::Listener({{"", world.synth}})
		                          : heard_notes::Listener({{"row0", drums[0]}, {"row1", drums[1]}, {"row2", drums[2]}});
		{
			heard_notes::Playing playing(world, clipOf(where), listener);
			playing.play(kOutputBar);
		}
		return listener.text();
	}

	// Plays a note at the start and another half way, with note probability automated from 100% at the start to 0%
	// half way, the arp off, returning what's heard.
	std::string heardWithNoteProbabilityAutomated(Where where) {
		CHECK(openAfterGate(where, &deluge::gui::randomizerNoteProbabilityMenu));
		Memory memory{};
		ModelStackWithAutoParam* stack = deluge::gui::randomizerNoteProbabilityMenu.getModelStack(memory.data());
		const int32_t old_value = stack->autoParam->getCurrentValue();
		CHECK(stack->autoParam->setNodeAtPos(0, INT32_MAX, false) >= 0);
		CHECK(stack->autoParam->setNodeAtPos(kOutputBar / 2, INT32_MIN, false) >= 0);
		stack->paramCollection->notifyParamModifiedInSomeWay(stack, old_value, true, false, true);
		static const Pattern kTwoNotes{.name = "two notes", .notes = {{0, 0, 12}, {0, kOutputBar / 2, 12}}};
		return heard(where, ArpMode::OFF, kTwoNotes, nullptr);
	}

	// The arp's parameters which a variation sets are all shown where.
	bool shows(Where where, Variation const& variation) const {
		return std::ranges::all_of(variation.settings, [&](Setting const& s) { return openAfterGate(where, s.menu); });
	}
	// Opens a menu item for where after the arp's gate, which sets the sound editor's arp settings to where's: the
	// randomizer's items ask for them before the sound editor sets them (see
	// ARandomizerMenuIsShownByTheArpOfTheSoundItsOpenedFor).
	bool openAfterGate(Where where, IntegerContinuous* menu) const {
		return open(where, &deluge::gui::arpGateMenu) && open(where, menu);
	}

private:
	ArpeggiatorSettings& arpSettingsOf(Where where) {
		switch (where) {
		case Where::SYNTH:
			return world.synth_clip->arpSettings;
		case Where::DRUM:
			return world.drum->arpSettings;
		default:
			return world.kit_clip->arpSettings;
		}
	}
	void add(Where where, Placed const& note) const {
		static constexpr std::array<int32_t, 3> kPitches{60, 64, 67};
		Memory memory{};
		auto* clip_stack = world.stack(memory)->addTimelineCounter(clipOf(where));
		NoteRow* row = nullptr;
		int32_t id = 0;
		if (where == Where::SYNTH) {
			id = kPitches.at(note.which);
			row = world.synth_clip->getNoteRowForYNote(id);
			if (row == nullptr) {
				row = world.synth_clip->noteRows.insertNoteRowAtY(id);
			}
		}
		else {
			id = note.which;
			row = world.kit_clip->noteRows.getElement(id);
		}
		CHECK(row != nullptr);
		CHECK(row->attemptNoteAdd(note.pos, note.length, 100, kNumProbabilityValues, Iterance{}, 0,
		                          clip_stack->addNoteRow(id, row), nullptr)
		      != 0);
	}
};

char const* nameOf(ArpMode mode) {
	return mode == ArpMode::OFF ? "off" : "on";
}
} // namespace

TEST_GROUP(ArpOutputTests){};

// Each pattern of notes with the arp on and off, on a synth, a kit's drum and a kit, played as recorded.
TEST(ArpOutputTests, EachPatternPlaysAsRecordedWithTheArpOnAndOff) {
	Recording recording("arp_output_patterns.txt");
	for (Where where : kArpOwners) {
		for (ArpMode mode : {ArpMode::OFF, ArpMode::ARP}) {
			for (Pattern const& pattern : patterns()) {
				if (playsOn(where, pattern)) {
					OutputWorld output;
					recording.check(std::format("{} arp {} {}", nameOf(where), nameOf(mode), pattern.name),
					                output.heard(where, mode, pattern, nullptr));
				}
			}
		}
	}
	recording.finish();
}

// Each arp parameter turned, the arp playing a chord (a drum's long note), played as recorded. Each parameter's
// recording differs from the arp's as it starts, so each reaches what's played.
TEST(ArpOutputTests, EachArpParameterChangesWhatTheArpPlaysAsRecorded) {
	Recording recording("arp_output_parameters.txt");
	for (Where where : kArpOwners) {
		Pattern const& pattern = patterns().at(where == Where::DRUM ? 1 : 3);
		std::string plain;
		{
			OutputWorld output;
			plain = output.heard(where, ArpMode::ARP, pattern, nullptr);
		}
		for (Variation const& variation : arpVariations(where)) {
			OutputWorld output;
			if (!output.shows(where, variation)) {
				continue;
			}
			const std::string key = std::format("{} {} {}", nameOf(where), pattern.name, variation.name);
			const std::string heard = output.heard(where, ArpMode::ARP, pattern, &variation);
			CHECK_TEXT(heard != plain, key.c_str());
			recording.check(key, heard);
		}
	}
	recording.finish();
}

// With the arp off, the arp parameters that still apply to the notes played (spread velocity and note probability)
// change them as recorded.
TEST(ArpOutputTests, ArpParametersWhichApplyWithTheArpOffChangeTheNotesAsRecorded) {
	Recording recording("arp_output_off.txt");
	for (Where where : kArpOwners) {
		Pattern const& pattern = patterns().at(where == Where::DRUM ? 2 : 4);
		std::string plain;
		{
			OutputWorld output;
			plain = output.heard(where, ArpMode::OFF, pattern, nullptr);
		}
		for (Variation const& variation : offVariations()) {
			OutputWorld output;
			const std::string key = std::format("{} {} {}", nameOf(where), pattern.name, variation.name);
			const std::string heard = output.heard(where, ArpMode::OFF, pattern, &variation);
			CHECK_TEXT(heard != plain, key.c_str());
			recording.check(key, heard);
		}
	}
	recording.finish();
}

// With the arp off, a synth's note probability automated to 0% on a note's step keeps that note from playing: the
// synth reads its arp's parameters as it takes the note (Sound::noteOn()).
TEST(ArpOutputTests, ASynthsNoteProbabilityAutomatedOnANotesStepApplies) {
	OutputWorld output;
	STRCMP_EQUAL("60 v100 0.00-12.00", output.heardWithNoteProbabilityAutomated(Where::SYNTH).c_str());
}

// Firmware bug: with a kit's arp off, its arp's parameters automated on a note's step apply only from the next note: a
// kit reads them as it renders (Kit::setupAndRenderArpPreOutput()), not as it takes a note (Kit::noteOnPreKitArp()),
// and a step's notes are taken before the render after it. Here note probability automated to 0% half way doesn't
// keep the note half way from playing; spread velocity is late the same way.
IGNORE_TEST(ArpOutputTests, AKitsNoteProbabilityAutomatedOnANotesStepApplies) {
	OutputWorld output;
	STRCMP_EQUAL("row0 60 v100 0.00-12.00", output.heardWithNoteProbabilityAutomated(Where::KIT).c_str());
}
