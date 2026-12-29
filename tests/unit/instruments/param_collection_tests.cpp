#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "instruments.h"
#include "model/action/action.h"
#include "model/clip/clip.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "param_contents.h"
#include "song_files.h"
#include <algorithm>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Each of a clip's parameter collections reached by every operation which goes through them all: playback, a clip's
// shift, a nudge, repeating and chopping a clip, clearing it and undoing that, cloning it and saving it. Each test
// automates one parameter in every collection of a synth's clip, a kit's clip and its row's drum, a MIDI clip and a
// CV clip, and an audio clip's where the operation is one an audio clip has. A collection of a kind the tests don't
// automate fails them, so a new collection has to be given a parameter here, and every test then checks it.

namespace {
using params::Kind;

constexpr int32_t kA = 1 << 28;
constexpr int32_t kB = -(1 << 28);
// The automation every collection gets: kA from the loop's start and kB from half way through its 96 ticks.
constexpr int32_t kSecond = 48;

constexpr int32_t routeId(PatchSource source, int32_t param) {
	ParamDescriptor route;
	route.setToHaveParamAndSource(param, source);
	return static_cast<int32_t>(route.data);
}

// The parameter the tests automate in a collection of each kind.
std::optional<int32_t> laneIdFor(Kind kind) {
	switch (kind) {
	case Kind::PATCHED:
		return params::LOCAL_LPF_FREQ;
	case Kind::UNPATCHED_SOUND:
	case Kind::UNPATCHED_GLOBAL:
		return params::UNPATCHED_STUTTER_RATE;
	case Kind::PATCH_CABLE:
		return routeId(PatchSource::LFO_GLOBAL_2, params::LOCAL_LPF_FREQ);
	case Kind::EXPRESSION:
		return 2; // Z, a controller's pressure
	case Kind::MIDI:
		return 74;
	case Kind::SEQUENCER:
		return params::SEQUENCER_NOTE_PROBABILITY;
	default:
		return std::nullopt;
	}
}

std::string kindName(Kind kind) {
	switch (kind) {
	case Kind::PATCHED:
		return "patched";
	case Kind::UNPATCHED_SOUND:
		return "unpatched sound";
	case Kind::UNPATCHED_GLOBAL:
		return "unpatched global";
	case Kind::PATCH_CABLE:
		return "patch cables";
	case Kind::EXPRESSION:
		return "expression";
	case Kind::MIDI:
		return "MIDI CCs";
	case Kind::SEQUENCER:
		return "sequencer";
	default:
		return std::format("kind {}", static_cast<int32_t>(kind));
	}
}

// A clip's parameters, or its kit row's, and what owns them.
struct Subject {
	std::string name;
	Clip* clip;
	ModControllable* owner;
	ParamManagerForTimeline* manager;
	NoteRow* row = nullptr; // A kit's row: the clip's first

	[[nodiscard]] bool isAudio() const { return name == "audio"; }
};

using Memory = std::array<char, MODEL_STACK_MAX_SIZE>;

ModelStackWithThreeMainThings* stackFor(Memory& memory, Song& song, Subject const& subject) {
	ModelStackWithTimelineCounter* clip =
	    setupModelStackWithSong(memory.data(), &song)->addTimelineCounter(subject.clip);
	if (subject.row != nullptr) {
		return clip->addNoteRow(0, subject.row)->addOtherTwoThings(subject.owner, subject.manager);
	}
	return clip->addOtherTwoThingsButNoNoteRow(subject.owner, subject.manager);
}

// A collection's automated parameter, with the model stack which reaches it.
struct Lane {
	std::string name;
	Kind kind;
	bool audio;
	std::shared_ptr<Memory> memory;
	ModelStackWithAutoParam* param;

	[[nodiscard]] AutoParam* autoParam() const { return param != nullptr ? param->autoParam : nullptr; }
	[[nodiscard]] bool isExpression() const { return kind == Kind::EXPRESSION; }
};

// The automated parameter of each of the subject's collections, created if create. Fails for a collection of a kind
// laneIdFor() gives no parameter.
std::vector<Lane> lanesOf(Song& song, Subject const& subject, bool create) {
	std::vector<Lane> found;
	for (ParamCollectionSummary* summary = subject.manager->summaries;
	     summary != subject.manager->paramCollectionsEnd(); ++summary) {
		ParamCollection* collection = summary->paramCollection;
		Kind kind = collection->getParamKind();
		if (kind == Kind::SEQUENCER && static_cast<ParamSet*>(collection)->getNumParams() == 0) {
			continue; // Nothing in it yet to automate
		}
		std::optional<int32_t> id = laneIdFor(kind);
		if (!id) {
			FAIL(std::format("{}'s {} collection has no parameter these tests automate: give its kind one in "
			                 "laneIdFor()",
			                 subject.name, kindName(kind))
			         .c_str());
		}
		auto memory = std::make_shared<Memory>();
		ModelStackWithAutoParam* param = collection->getAutoParamFromId(
		    stackFor(*memory, song, subject)->addParamCollectionAndId(collection, summary, *id), create);
		found.push_back({std::format("{} {}", subject.name, kindName(kind)), kind, subject.isAudio(), memory, param});
	}
	return found;
}

// The kinds of a manager's collections, in their slots' order.
std::string layoutOf(ParamManager& manager) {
	std::string text;
	for (ParamCollectionSummary* summary = manager.summaries; summary != manager.paramCollectionsEnd(); ++summary) {
		text += (text.empty() ? "" : ", ") + kindName(summary->paramCollection->getParamKind());
	}
	return text;
}

using Nodes = std::vector<std::pair<int32_t, int32_t>>; // Each node's position and value

Nodes nodesOf(Lane const& lane) {
	Nodes nodes;
	AutoParam* param = lane.autoParam();
	for (int32_t i = 0; param != nullptr && i < param->nodeCount(); ++i) {
		ParamNode const* node = param->nodeAt(i);
		nodes.emplace_back(node->pos, param->getNodeValue(node));
	}
	return nodes;
}

std::string describe(Nodes const& nodes) {
	std::string text;
	for (auto [pos, value] : nodes) {
		text += std::format(" {}={}", pos, value);
	}
	return text.empty() ? " none" : text;
}

Nodes asAutomated() {
	return {{0, kA}, {kSecond, kB}};
}

// The subjects of a song like the tests', as loading one makes them too.
std::vector<Subject> subjectsOf(Song& song) {
	std::vector<Subject> found;
	for (int32_t i = 0; i < song.sessionClips.getNumElements(); ++i) {
		Clip* clip = song.sessionClips.getClipAtIndex(i);
		ModControllable* owner = clip->output->toModControllable();
		switch (clip->output->type) {
		case OutputType::SYNTH:
			found.push_back({"synth", clip, owner, &clip->paramManager});
			break;
		case OutputType::KIT: {
			found.push_back({"kit", clip, owner, &clip->paramManager});
			NoteRow* row = static_cast<InstrumentClip*>(clip)->noteRows.getElement(0);
			found.push_back({"kit row", clip, static_cast<SoundDrum*>(row->drum), &row->paramManager, row});
			break;
		}
		case OutputType::MIDI_OUT:
			found.push_back({"MIDI", clip, owner, &clip->paramManager});
			break;
		case OutputType::CV:
			found.push_back({"CV", clip, owner, &clip->paramManager});
			break;
		case OutputType::AUDIO:
			found.push_back({"audio", clip, owner, &clip->paramManager});
			break;
		default:
			break;
		}
	}
	return found;
}

// Each subject's collections' kinds, and the song's.
std::string layoutsOf(Song& song) {
	std::string text;
	for (Subject const& subject : subjectsOf(song)) {
		text += subject.name + ": " + layoutOf(*subject.manager) + "\n";
	}
	return text + "song: " + layoutOf(song.paramManager) + "\n";
}

// Every instrument clip's and sound kit row's collections, the sequencer's last of its main ones, before expression.
// Not yet a CV clip's, which has only expression, and not an audio clip's or the song's, which have no arpeggiator.
constexpr char const* kLayouts = "synth: unpatched sound, patched, patch cables, sequencer, expression\n"
                                 "kit: unpatched global, sequencer\n"
                                 "kit row: unpatched sound, patched, patch cables, sequencer, expression\n"
                                 "audio: unpatched global\n"
                                 "MIDI: MIDI CCs, sequencer, expression\n"
                                 "CV: expression\n"
                                 "song: unpatched global\n";

// The subject's sequencer collection, if it has one, failing if it has more than one.
ParamSet* sequencerOf(ParamManager& manager) {
	ParamSet* found = nullptr;
	for (ParamCollectionSummary* summary = manager.summaries; summary != manager.paramCollectionsEnd(); ++summary) {
		if (summary->paramCollection->getParamKind() == Kind::SEQUENCER) {
			CHECK_TEXT(found == nullptr, "a second sequencer collection");
			found = static_cast<ParamSet*>(summary->paramCollection);
		}
	}
	return found;
}

// The subjects a clip's clone has, in place of the original's.
std::vector<Subject> subjectsOfClone(std::vector<Subject> const& originals, Clip* original, Clip* clone) {
	std::vector<Subject> found;
	for (Subject subject : originals) {
		if (subject.clip != original) {
			continue;
		}
		subject.clip = clone;
		if (subject.row != nullptr) {
			subject.row = static_cast<InstrumentClip*>(clone)->noteRows.getElement(0);
			subject.manager = &subject.row->paramManager;
		}
		else {
			subject.manager = &clone->paramManager;
		}
		found.push_back(subject);
	}
	return found;
}

// Lists each lane of the subjects whose automation isn't what expected() gives it.
std::string misautomated(Song& song, std::vector<Subject> const& subjects,
                         std::function<Nodes(Lane const&)> const& expected) {
	std::string wrong;
	for (Subject const& subject : subjects) {
		for (Lane const& lane : lanesOf(song, subject, false)) {
			Nodes want = expected(lane);
			Nodes has = nodesOf(lane);
			if (has != want) {
				wrong += std::format("{}: wanted{}, has{}\n", lane.name, describe(want), describe(has));
			}
		}
	}
	return wrong;
}

// The tests' song, with a MIDI clip and a CV clip after its synth's, kit's and audio output's, and expression in each
// sound, kit row and MIDI or CV clip, as a load makes it. A kit clip has none: its rows do.
class Collections {
public:
	Instruments world;
	InstrumentClip* midi_clip = world.addMidiClip();
	InstrumentClip* cv_clip = world.addCvClip();

	Collections() {
		CHECK(world.synth_clip->paramManager.getOrCreateExpressionParamSet() != nullptr);
		CHECK(world.row->paramManager.getOrCreateExpressionParamSet(true) != nullptr);
		CHECK(midi_clip->paramManager.getOrCreateExpressionParamSet() != nullptr);
		CHECK(cv_clip->paramManager.getOrCreateExpressionParamSet() != nullptr);
	}

	[[nodiscard]] Song& song() const { return *world.song; }
	[[nodiscard]] std::vector<Subject> subjects() const { return subjectsOf(song()); }
	// The instrument clips: every clip but the audio clip.
	[[nodiscard]] std::vector<InstrumentClip*> instrumentClips() const {
		return {world.synth_clip, world.kit_clip, midi_clip, cv_clip};
	}
	ModelStackWithTimelineCounter* clipStack(Memory& memory, Clip* clip) const {
		return world.stack(memory)->addTimelineCounter(clip);
	}

	// Automates the subject's collections which which() picks, by their place in its manager: kA from the loop's start
	// and kB from half way.
	void automate(Subject const& subject, std::function<bool(size_t)> const& which = [](size_t) { return true; }) {
		std::vector<Lane> lanes = lanesOf(song(), subject, true);
		for (size_t i = 0; i < lanes.size(); ++i) {
			if (!which(i)) {
				continue;
			}
			AutoParam* param = lanes[i].autoParam();
			CHECK_TEXT(param != nullptr, lanes[i].name.c_str());
			int32_t old_value = param->getCurrentValue();
			CHECK(param->setNodeAtPos(0, kA, false) >= 0);
			CHECK(param->setNodeAtPos(kSecond, kB, false) >= 0);
			lanes[i].param->paramCollection->notifyParamModifiedInSomeWay(lanes[i].param, old_value, true, false, true);
		}
	}
	void automateEverything() {
		for (Subject const& subject : subjects()) {
			automate(subject);
		}
	}

	void check(std::function<Nodes(Lane const&)> const& expected) const {
		std::string wrong = misautomated(song(), subjects(), expected);
		if (!wrong.empty()) {
			FAIL(wrong.c_str());
		}
	}
	// Checks each instrument clip's lanes' current value, which playback sets from their automation.
	void checkCurrent(int32_t expected) const {
		std::string wrong;
		for (Subject const& subject : subjects()) {
			if (subject.isAudio()) {
				continue;
			}
			for (Lane const& lane : lanesOf(song(), subject, false)) {
				int32_t has = lane.autoParam()->getCurrentValue();
				if (has != expected) {
					wrong += std::format("{}: wanted {}, has {}\n", lane.name, expected, has);
				}
			}
		}
		if (!wrong.empty()) {
			FAIL(wrong.c_str());
		}
	}
};
} // namespace

// CppUTest macros generate owning factories, static registration, and assertion
// branches. These diagnostics describe framework expansion rather than test logic.
// NOLINTBEGIN(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
TEST_GROUP(ParamCollectionTests){};

// Every collection of every clip's parameters takes the tests' automation. The list is every collection the tests'
// clips hold, so a new one shows here first.
TEST(ParamCollectionTests, EveryCollectionTakesAutomation) {
	Collections world;
	world.automateEverything();

	world.check([](Lane const&) { return asAutomated(); });
	std::string names;
	for (Subject const& subject : world.subjects()) {
		for (Lane const& lane : lanesOf(world.song(), subject, false)) {
			names += lane.name + "\n";
		}
	}
	STRCMP_EQUAL("synth unpatched sound\n"
	             "synth patched\n"
	             "synth patch cables\n"
	             "synth sequencer\n"
	             "synth expression\n"
	             "kit unpatched global\n"
	             "kit sequencer\n"
	             "kit row unpatched sound\n"
	             "kit row patched\n"
	             "kit row patch cables\n"
	             "kit row sequencer\n"
	             "kit row expression\n"
	             "audio unpatched global\n"
	             "MIDI MIDI CCs\n"
	             "MIDI expression\n"
	             "CV expression\n",
	             names.c_str());
}

// Automation in any one collection makes its manager one with automation to play, and a manager without any has
// none, but for one with MIDI CCs: a MIDI collection always says it may have automation (MIDIParamCollection()).
TEST(ParamCollectionTests, AutomationInAnyOneCollectionIsPlayed) {
	std::string unplayed;
	size_t num_subjects = Collections().subjects().size();
	for (size_t s = 0; s < num_subjects; ++s) {
		size_t num_lanes = 0;
		{
			Collections probe;
			num_lanes = lanesOf(probe.song(), probe.subjects()[s], true).size();
		}
		for (size_t l = 0; l < num_lanes; ++l) {
			Collections world;
			Subject subject = world.subjects()[s];
			std::vector<Lane> lanes = lanesOf(world.song(), subject, false);
			std::string name = lanes[l].name;
			bool has_ccs = std::ranges::any_of(lanes, [](Lane const& lane) { return lane.kind == Kind::MIDI; });
			if (!has_ccs && subject.manager->mightContainAutomation()) {
				unplayed += name + " had automation before any was given\n";
			}
			world.automate(subject, [&](size_t i) { return i == l; });
			if (!subject.manager->mightContainAutomation()) {
				unplayed += name + "\n";
			}
		}
	}
	STRCMP_EQUAL("", unplayed.c_str());
}

// Playback sets every collection's value from its automation, as a clip's position is set and as it plays on.
TEST(ParamCollectionTests, PlaybackPlaysEveryCollection) {
	Collections world;
	world.automateEverything();
	Memory memory{};
	currentPlaybackMode = &session;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;

	for (InstrumentClip* clip : world.instrumentClips()) {
		clip->setPos(world.clipStack(memory, clip), kSecond + 12, true);
	}
	world.checkCurrent(kB);
	for (InstrumentClip* clip : world.instrumentClips()) {
		clip->setPos(world.clipStack(memory, clip), 0, true);
	}
	world.checkCurrent(kA);
	// Then on through the loop to the second node.
	for (InstrumentClip* clip : world.instrumentClips()) {
		clip->incrementPos(world.clipStack(memory, clip), kSecond);
		clip->processCurrentPos(world.clipStack(memory, clip), kSecond);
	}
	world.checkCurrent(kB);

	playbackHandler.playbackState = 0;
	currentPlaybackMode = nullptr;
}

// Shifting a clip with its automation shifts every collection but MPE expression, which goes with the notes.
TEST(ParamCollectionTests, ShiftingAutomationShiftsEveryCollectionButExpression) {
	Collections world;
	world.automateEverything();
	Memory memory{};
	for (InstrumentClip* clip : world.instrumentClips()) {
		CHECK(clip->shiftHorizontally(world.clipStack(memory, clip), 12, true, false));
	}

	world.check([](Lane const& lane) {
		return lane.isExpression() || lane.audio ? asAutomated() : Nodes{{12, kA}, {kSecond + 12, kB}};
	});
}

// Shifting a clip's notes shifts MPE expression with them, and no other collection.
TEST(ParamCollectionTests, ShiftingTheSequenceShiftsOnlyExpression) {
	Collections world;
	world.automateEverything();
	Memory memory{};
	for (InstrumentClip* clip : world.instrumentClips()) {
		CHECK(clip->shiftHorizontally(world.clipStack(memory, clip), 12, false, true));
	}

	world.check(
	    [](Lane const& lane) { return lane.isExpression() ? Nodes{{12, kA}, {kSecond + 12, kB}} : asAutomated(); });
}

// Nudging automation at a position, as a clip's nudge does, moves every collection's node there. Expression is
// automation here too: it's MPE only for a nudge of a note's region.
TEST(ParamCollectionTests, NudgingAutomationMovesEveryCollectionsNode) {
	Collections world;
	world.automateEverything();
	for (Subject const& subject : world.subjects()) {
		Memory memory{};
		subject.manager->nudgeAutomationHorizontallyAtPos(kSecond, 1, subject.clip->loopLength, nullptr,
		                                                  stackFor(memory, world.song(), subject), true, false);
	}

	world.check([](Lane const&) { return Nodes{{0, kA}, {kSecond + 1, kB}}; });
}

// Nudging a note's region, as a row's nudge does, moves every collection's automation node there but MPE
// expression's, which moves only with the note's MPE.
TEST(ParamCollectionTests, NudgingANotesRegionMovesEveryCollectionsNodeButExpressions) {
	Collections world;
	world.automateEverything();
	for (Subject const& subject : world.subjects()) {
		Memory memory{};
		subject.manager->nudgeAutomationHorizontallyAtPos(kSecond, 1, subject.clip->loopLength, nullptr,
		                                                  stackFor(memory, world.song(), subject), true, false, 12);
	}

	world.check(
	    [](Lane const& lane) { return lane.isExpression() ? asAutomated() : Nodes{{0, kA}, {kSecond + 1, kB}}; });
}

// Clearing a clip's automation clears every collection but MPE expression, and undoing it restores them all.
TEST(ParamCollectionTests, ClearingAutomationClearsEveryCollectionButExpressionAndUndoRestoresThem) {
	Collections world;
	world.automateEverything();
	Memory memory{};
	Action* action = actionLogger.getNewAction(ActionType::CLIP_CLEAR, ActionAddition::NOT_ALLOWED);
	CHECK(action != nullptr);
	for (InstrumentClip* clip : world.instrumentClips()) {
		clip->clear(action, world.clipStack(memory, clip), true, false);
	}
	actionLogger.closeAction(ActionType::CLIP_CLEAR);

	world.check([](Lane const& lane) {
		if (lane.audio) {
			return asAutomated();
		}
		return lane.isExpression() ? asAutomated() : Nodes{};
	});
	CHECK(actionLogger.revert(BEFORE, false, false));
	world.check([](Lane const&) { return asAutomated(); });
}

// Clearing a clip's notes clears MPE expression with them, and no other collection.
TEST(ParamCollectionTests, ClearingTheSequenceClearsOnlyExpression) {
	Collections world;
	world.automateEverything();
	Memory memory{};
	for (InstrumentClip* clip : world.instrumentClips()) {
		clip->clear(nullptr, world.clipStack(memory, clip), false, true);
	}

	world.check([](Lane const& lane) { return lane.isExpression() ? Nodes{} : asAutomated(); });
}

// Lengthening a clip with repeats repeats every collection's automation.
TEST(ParamCollectionTests, RepeatingAClipRepeatsEveryCollection) {
	Collections world;
	world.automateEverything();
	Memory memory{};
	for (InstrumentClip* clip : world.instrumentClips()) {
		clip->increaseLengthWithRepeats(world.clipStack(memory, clip), 192, IndependentNoteRowLengthIncrease::DOUBLE);
	}

	world.check([](Lane const& lane) {
		return lane.audio ? asAutomated() : Nodes{{0, kA}, {kSecond, kB}, {96, kA}, {96 + kSecond, kB}};
	});
}

// Chopping a clip short trims every collection's automation. Chopped to before its second node, each collection is
// left with one value, so it's no longer automated but keeps the value it was playing as its clip value.
TEST(ParamCollectionTests, ChoppingAClipTrimsEveryCollection) {
	Collections world;
	world.automateEverything();
	Memory memory{};
	for (InstrumentClip* clip : world.instrumentClips()) {
		clip->setPos(world.clipStack(memory, clip), 0, true);
		clip->repeatOrChopToExactLength(world.clipStack(memory, clip), 24);
	}

	world.check([](Lane const& lane) { return lane.audio ? asAutomated() : Nodes{}; });
	world.checkCurrent(kA);
}

// A clone of a clip has its own copy of every collection's automation.
TEST(ParamCollectionTests, ACloneCopiesEveryCollection) {
	Collections world;
	world.automateEverything();
	std::vector<Subject> originals = world.subjects();
	std::string wrong;
	for (Clip* clip : {static_cast<Clip*>(world.world.synth_clip), static_cast<Clip*>(world.world.kit_clip),
	                   static_cast<Clip*>(world.midi_clip), static_cast<Clip*>(world.cv_clip),
	                   static_cast<Clip*>(world.world.audio_clip)}) {
		Memory memory{};
		ModelStackWithTimelineCounter* stack = world.clipStack(memory, clip);
		CHECK(clip->clone(stack) == Error::NONE);
		auto* clone = static_cast<Clip*>(stack->getTimelineCounter());
		std::vector<Subject> copies = subjectsOfClone(originals, clip, clone);
		wrong += misautomated(world.song(), copies, [](Lane const&) { return asAutomated(); });
		// Its own copy: not the original's nodes.
		for (Subject const& copy : copies) {
			Subject const& original = *std::ranges::find(originals, copy.name, &Subject::name);
			std::vector<Lane> from = lanesOf(world.song(), original, false);
			std::vector<Lane> to = lanesOf(world.song(), copy, false);
			for (size_t l = 0; l < from.size() && l < to.size(); ++l) {
				if (to[l].autoParam() != nullptr
				    && to[l].autoParam()->nodeStorageIdentity() == from[l].autoParam()->nodeStorageIdentity()) {
					wrong += to[l].name + ": shares the original's nodes\n";
				}
			}
		}
		clone->~Clip();
		delugeDealloc(clone);
	}
	STRCMP_EQUAL("", wrong.c_str());
}

// A reversed clip's clone, flattened to play forwards, has every collection's automation reversed.
TEST(ParamCollectionTests, AFlattenedCloneOfAReversedClipReversesEveryCollection) {
	Collections world;
	world.automateEverything();
	std::vector<Subject> originals = world.subjects();
	std::string wrong;
	for (InstrumentClip* clip : world.instrumentClips()) {
		clip->sequenceDirectionMode = SequenceDirection::REVERSE;
		Memory memory{};
		ModelStackWithTimelineCounter* stack = world.clipStack(memory, clip);
		CHECK(clip->clone(stack, true) == Error::NONE);
		auto* clone = static_cast<Clip*>(stack->getTimelineCounter());
		wrong += misautomated(world.song(), subjectsOfClone(originals, clip, clone),
		                      [](Lane const&) { return Nodes{{0, kB}, {kSecond, kA}}; });
		clone->~Clip();
		delugeDealloc(clone);
	}
	STRCMP_EQUAL("", wrong.c_str());
}

// Changing a clip's instrument to another type of output backs up the collections the new one hasn't, and changing
// it back restores them with their automation: a synth's, which the song backs up, and a MIDI clip's CCs, which the
// clip backs up. Expression stays with the clip across the change (InstrumentClip::changeInstrument()).
TEST(ParamCollectionTests, ChangingAClipsTypeAndBackRestoresEveryCollection) {
	Collections world;
	// Another clip of the synth, so the synth stays in the song while its first clip is MIDI.
	world.world.addSynthClip();
	InstrumentClip* clip = world.world.synth_clip;
	Subject synth = world.subjects()[0];
	world.automate(synth);
	bool already_in_song = false;
	auto* midi = static_cast<Instrument*>(world.song().getNonAudioInstrumentToSwitchTo(
	    OutputType::MIDI_OUT, Availability::INSTRUMENT_UNUSED, 0, -1, &already_in_song));
	CHECK(midi != nullptr);
	if (!already_in_song) {
		world.song().addOutput(midi);
	}
	auto change = [&](Instrument* to) {
		Memory memory{};
		CHECK(clip->changeInstrument(world.clipStack(memory, clip), to, nullptr, InstrumentRemoval::NONE)
		      == Error::NONE);
	};
	// The clip's lanes, as the clip's output now has them.
	auto listing = [&] {
		std::string text;
		for (Subject const& subject : world.subjects()) {
			if (subject.clip == clip) {
				for (Lane const& lane : lanesOf(world.song(), subject, false)) {
					text += lane.name + ":" + describe(nodesOf(lane)) + "\n";
				}
			}
		}
		return text;
	};
	std::string automated = describe(asAutomated());

	change(midi);
	STRCMP_EQUAL(("MIDI MIDI CCs: none\nMIDI expression:" + automated + "\n").c_str(), listing().c_str());
	// The clip's CCs, its first collection now.
	std::vector<Subject> subjects = world.subjects();
	world.automate(*std::ranges::find(subjects, clip, &Subject::clip), [](size_t i) { return i == 0; });
	change(world.world.synth);
	STRCMP_EQUAL(("synth unpatched sound:" + automated + "\nsynth patched:" + automated + "\nsynth patch cables:"
	              + automated + "\nsynth sequencer:" + automated + "\nsynth expression:" + automated + "\n")
	                 .c_str(),
	             listing().c_str());
	change(midi);
	STRCMP_EQUAL(("MIDI MIDI CCs:" + automated + "\nMIDI expression:" + automated + "\n").c_str(), listing().c_str());
}

// Each instrument clip, and each kit row with a sound, has a sequencer collection after its other main collections and
// before any expression, holding its arpeggiator's parameters: a sound's 15, and a kit's those and its own arp rate. A
// MIDI clip's is empty: its arpeggiator's parameters stay with its arp settings for now. A sound with expression then
// uses every slot its manager has.
TEST(ParamCollectionTests, EachInstrumentClipAndSoundKitRowsSequencerCollectionHoldsItsArpsParameters) {
	Collections world;
	STRCMP_EQUAL(kLayouts, layoutsOf(world.song()).c_str());
	std::string counts;
	for (Subject const& subject : world.subjects()) {
		ParamSet* sequencer = sequencerOf(*subject.manager);
		if (sequencer != nullptr) {
			counts += std::format("{}: {}\n", subject.name, sequencer->getNumParams());
		}
	}
	STRCMP_EQUAL(std::format("synth: {0}\nkit: {1}\nkit row: {0}\nMIDI: 0\n",
	                         static_cast<int32_t>(params::SEQUENCER_SOUND_NUM_PARAMS),
	                         static_cast<int32_t>(params::SEQUENCER_KIT_NUM_PARAMS))
	                 .c_str(),
	             counts.c_str());
	CHECK_EQUAL(PARAM_COLLECTIONS_STORAGE_NUM, world.world.synth_clip->paramManager.numParamCollections());
	CHECK_EQUAL(PARAM_COLLECTIONS_STORAGE_NUM, world.world.row->paramManager.numParamCollections());
}

// The arpeggiator's parameters start in the sequencer collection where they started in the unpatched one: the gate at
// its middle for a sound and at its most for a kit's arp (affect-entire), note probability at its most, the kit's arp
// rate at its middle, and the rest at their least.
TEST(ParamCollectionTests, TheArpsParametersStartInTheSequencerCollectionAtTheirDefaults) {
	Collections world;
	std::string values;
	std::string expected;
	for (Subject const& subject : world.subjects()) {
		ParamSet* sequencer = sequencerOf(*subject.manager);
		if (sequencer == nullptr || subject.name == "MIDI") {
			continue;
		}
		const bool kit = subject.name == "kit";
		const int32_t num_params = kit ? params::SEQUENCER_KIT_NUM_PARAMS : params::SEQUENCER_SOUND_NUM_PARAMS;
		CHECK_EQUAL_TEXT(num_params, sequencer->getNumParams(), subject.name.c_str());
		for (int32_t p = 0; p < num_params; ++p) {
			values += std::format("{} {}: {}\n", subject.name, p, sequencer->params[p].getCurrentValue());
			int32_t wanted = INT32_MIN;
			if (p == params::SEQUENCER_ARP_GATE) {
				wanted = kit ? INT32_MAX : 0;
			}
			else if (p == params::SEQUENCER_NOTE_PROBABILITY) {
				wanted = INT32_MAX;
			}
			else if (p == params::SEQUENCER_KIT_ARP_RATE) {
				wanted = 0;
			}
			expected += std::format("{} {}: {}\n", subject.name, p, wanted);
		}
	}
	STRCMP_EQUAL(expected.c_str(), values.c_str());
}

// With the arpeggiator's parameters in the sequencer collection, an unpatched collection keeps no room for them: a
// kit's, an audio output's and the song's have their 28 parameters, and a sound's, which shares the size, its 13.
TEST(ParamCollectionTests, AnUnpatchedCollectionKeepsNoRoomForTheArpsParameters) {
	Collections world;
	std::string sizes;
	auto size_of = [&](std::string const& name, ParamManager& manager) {
		if (UnpatchedParamSet* unpatched = manager.getUnpatchedParamSet(); unpatched != nullptr) {
			sizes += std::format("{}: {}\n", name, unpatched->getNumParams());
		}
	};
	for (Subject const& subject : world.subjects()) {
		if (subject.name != "MIDI" && subject.name != "CV") {
			size_of(subject.name, *subject.manager);
		}
	}
	size_of("song", world.song().paramManager);
	STRCMP_EQUAL("synth: 28\nkit: 28\nkit row: 28\naudio: 28\nsong: 28\n", sizes.c_str());
}

// A clone of each clip has its own sequencer collection, in the same place as the original's.
TEST(ParamCollectionTests, ACloneHasItsOwnSequencerCollection) {
	Collections world;
	std::vector<Subject> originals = world.subjects();
	std::string wrong;
	for (Clip* clip : {static_cast<Clip*>(world.world.synth_clip), static_cast<Clip*>(world.world.kit_clip),
	                   static_cast<Clip*>(world.midi_clip), static_cast<Clip*>(world.cv_clip),
	                   static_cast<Clip*>(world.world.audio_clip)}) {
		Memory memory{};
		ModelStackWithTimelineCounter* stack = world.clipStack(memory, clip);
		CHECK(clip->clone(stack) == Error::NONE);
		auto* clone = static_cast<Clip*>(stack->getTimelineCounter());
		for (Subject const& copy : subjectsOfClone(originals, clip, clone)) {
			Subject const& original = *std::ranges::find(originals, copy.name, &Subject::name);
			if (layoutOf(*copy.manager) != layoutOf(*original.manager)) {
				wrong +=
				    std::format("{}: {}, not {}\n", copy.name, layoutOf(*copy.manager), layoutOf(*original.manager));
			}
			ParamSet* sequencer = sequencerOf(*copy.manager);
			if (sequencer != nullptr && sequencer == sequencerOf(*original.manager)) {
				wrong += copy.name + ": shares the original's sequencer collection\n";
			}
		}
		clone->~Clip();
		delugeDealloc(clone);
	}
	STRCMP_EQUAL("", wrong.c_str());
}

// Changing a synth's clip to a MIDI one and back gives it each output's collections, with one sequencer collection.
TEST(ParamCollectionTests, ChangingAClipsTypeAndBackKeepsOneSequencerCollection) {
	Collections world;
	// Another clip of the synth, so the synth stays in the song while its first clip is MIDI.
	world.world.addSynthClip();
	InstrumentClip* clip = world.world.synth_clip;
	bool already_in_song = false;
	auto* midi = static_cast<Instrument*>(world.song().getNonAudioInstrumentToSwitchTo(
	    OutputType::MIDI_OUT, Availability::INSTRUMENT_UNUSED, 0, -1, &already_in_song));
	CHECK(midi != nullptr);
	if (!already_in_song) {
		world.song().addOutput(midi);
	}
	auto change = [&](Instrument* to) {
		Memory memory{};
		CHECK(clip->changeInstrument(world.clipStack(memory, clip), to, nullptr, InstrumentRemoval::NONE)
		      == Error::NONE);
		return layoutOf(clip->paramManager);
	};
	STRCMP_EQUAL("MIDI CCs, sequencer, expression", change(midi).c_str());
	STRCMP_EQUAL("unpatched sound, patched, patch cables, sequencer, expression", change(world.world.synth).c_str());
	STRCMP_EQUAL("MIDI CCs, sequencer, expression", change(midi).c_str());
}

// A saved song loads back with each sequencer collection, from memory and from a card.
TEST(ParamCollectionTests, ASavedSongLoadsBackWithItsSequencerCollections) {
	Collections world;
	std::string text = save(world.song());
	Song* loaded = load(text);
	CHECK(loaded != nullptr);
	std::string from_memory = layoutsOf(*loaded);
	loaded->~Song();
	delugeDealloc(loaded);
	STRCMP_EQUAL(kLayouts, from_memory.c_str());

	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	saveToCard(world.song(), "SONGS/SONG001.XML");
	loaded = loadFromCard("SONGS/SONG001.XML");
	CHECK(loaded != nullptr);
	std::string from_card = layoutsOf(*loaded);
	loaded->~Song();
	delugeDealloc(loaded);
	STRCMP_EQUAL(kLayouts, from_card.c_str());
}

// A saved song loads back with every collection's automation.
namespace {
// Every collection's automation saved and loaded back through saveAndLoad loads back as saved.
void everyCollectionsAutomationLoadsBack(Collections& world, std::function<Song*(Song&)> const& saveAndLoad) {
	world.automateEverything();
	Song* loaded = saveAndLoad(world.song());
	CHECK(loaded != nullptr);

	auto listing = [](Song& song) {
		std::string text;
		for (Subject const& subject : subjectsOf(song)) {
			for (Lane const& lane : lanesOf(song, subject, false)) {
				text += lane.name + ":" + describe(nodesOf(lane)) + "\n";
			}
		}
		return text;
	};
	std::string saved = listing(world.song());
	std::string read = listing(*loaded);
	loaded->~Song();
	delugeDealloc(loaded);
	STRCMP_EQUAL(saved.c_str(), read.c_str());
}
} // namespace

// Saved to memory and loaded from it.
TEST(ParamCollectionTests, EveryCollectionsAutomationLoadsBack) {
	Collections world;
	everyCollectionsAutomationLoadsBack(world, [](Song& song) {
		std::string text = save(song);
		return load(text);
	});
}

// Saved to a card and loaded from it, as the song save and load screens do.
TEST(ParamCollectionTests, EveryCollectionsAutomationLoadsBackFromACard) {
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	Collections world;
	everyCollectionsAutomationLoadsBack(world, [](Song& song) {
		saveToCard(song, "SONGS/SONG001.XML");
		return loadFromCard("SONGS/SONG001.XML");
	});
}
// A song with every parameter of every collection of each kind of clip automated, its expression too, and the song's
// own parameters, tempo among them, saved to a card and loaded back, loads with each value and node as it was saved:
// the synth's, the kit's, its row's drum's, the audio clip's, the MIDI clip's CCs and expression, the CV clip's
// expression, and the song's. Presets keep neither automation nor expression, so this is where both are kept.
TEST(ParamCollectionTests, EveryParametersAutomationAndExpressionInEveryClipAndTheSongLoadsBackFromACard) {
	firmware_host::CardIn card;
	CHECK(card.mounted == Error::NONE);
	Collections world;
	for (ParamManager* sound : {static_cast<ParamManager*>(&world.world.synth_clip->paramManager),
	                            static_cast<ParamManager*>(&world.world.row->paramManager)}) {
		param_contents::addRoute(*sound, PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST);
		param_contents::addRoute(*sound, PatchSource::ENVELOPE_1, params::LOCAL_LPF_FREQ);
		param_contents::addRoute(*sound, PatchSource::VELOCITY, params::GLOBAL_VOLUME_POST_FX);
	}
	uint32_t next = 0;
	for (Subject const& subject : world.subjects()) {
		Memory memory{};
		param_contents::automateAll(stackFor(memory, world.song(), subject), next, subject.clip->loopLength);
	}
	// The song's own parameters, automated along the arrangement.
	Memory memory{};
	param_contents::automateAll(world.song().addToModelStack(setupModelStackWithSong(memory.data(), &world.song())),
	                            next, 960);
	const std::vector<std::string> saved = param_contents::contents(world.song(), true);

	// Every parameter is automated, the song's tempo and each expression's three among them, but those nothing sets: a
	// sound's volumes which only routes reach (the synth's, clip 0, and the kit row's), and the kit's and the audio
	// output's own tempo (clips 1 and 2), which only the song's plays.
	std::string unautomated;
	for (std::string const& line : saved) {
		if (line.find(" 0:") == std::string::npos) {
			unautomated += line + "\n";
		}
	}
	const auto patched = static_cast<int32_t>(Kind::PATCHED);
	const auto global = static_cast<int32_t>(Kind::UNPATCHED_GLOBAL);
	STRCMP_EQUAL(std::format("clip 0 kind {0} param {2} 0\n"
	                         "clip 0 kind {0} param {3} 0\n"
	                         "clip 1 kind {1} param {4} 0\n"
	                         "clip 1 row 0 kind {0} param {2} 0\n"
	                         "clip 1 row 0 kind {0} param {3} 0\n"
	                         "clip 2 kind {1} param {4} 0\n",
	                         patched, global, static_cast<int32_t>(params::LOCAL_VOLUME),
	                         static_cast<int32_t>(params::GLOBAL_VOLUME_POST_REVERB_SEND),
	                         static_cast<int32_t>(params::UNPATCHED_TEMPO))
	                 .c_str(),
	             unautomated.c_str());

	saveToCard(world.song(), "SONGS/EVERY.XML");
	Song* loaded = loadFromCard("SONGS/EVERY.XML");
	CHECK(loaded != nullptr);
	const std::vector<std::string> read = param_contents::contents(*loaded, false);
	loaded->~Song();
	delugeDealloc(loaded);
	std::string differences = param_contents::differences(saved, read);
	if (!differences.empty()) {
		FAIL(("loaded otherwise than saved:\n" + differences).c_str());
	}
}
// NOLINTEND(cppcoreguidelines-owning-memory,bugprone-throwing-static-initialization,readability-function-cognitive-complexity)
