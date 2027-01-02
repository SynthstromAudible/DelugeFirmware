// The loop commands learned as global MIDI commands, sent as notes from a controller while the song plays: the MIDI
// engine's hand-off (PlaybackHandler::noteMessageReceived()) through the learned commands (tryGlobalMIDICommands()) to
// the loop command (loopCommand()), the overdubs it creates (Song::createPendingNextOverdubBelowClip()) and their
// launch (Session::doLaunch()). LOOP TAKE and LAYERING LOOP TAKE record each new clip in a section of the selected
// clip's track that it leaves free, rather than in the selected clip's section or on a new track.
#include "CppUTest/TestHarness.h"
#include "clock.h"
#include "firmware_host.h"
#include "gui/colour/palette.h"
#include "gui/ui/ui.h"
#include "gui/views/session_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "instruments.h"
#include "model/note/note.h"
#include "model/settings/runtime_feature_settings.h"
#include <array>
#include <cstdlib>
#include <utility>

TEST_GROUP(GlobalMIDICommandTests){};

namespace {
using clock_ticks::play;

[[noreturn]] void unexpected(char const* what) {
	FAIL(what);
	std::abort();
}

// The notes the loop commands are learned to, on the controller's first channel.
constexpr uint8_t kLoop = 60;
constexpr uint8_t kLayeringLoop = 61;
constexpr uint8_t kLoopTake = 62;
constexpr uint8_t kLayeringLoopTake = 63;
// The synth's own channel, for notes played into it.
constexpr uint8_t kSynthChannel = 1;
// The clips' length (Instruments).
constexpr int32_t kLoopLength = 96;

// The four loop commands learned to notes, as holding learn on each in SETTINGS > MIDI > LEARN > COMMANDS and sending
// a note does, for as long as this lives.
class LearnedLoopCommands {
public:
	explicit LearnedLoopCommands(Instruments& world) {
		for (auto [command, note] : {std::pair{GlobalMIDICommand::LOOP, kLoop},
		                             std::pair{GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING, kLayeringLoop},
		                             std::pair{GlobalMIDICommand::LOOP_TAKE, kLoopTake},
		                             std::pair{GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING_TAKE, kLayeringLoopTake}}) {
			LearnedMIDI& learned = midiEngine.globalMIDICommands[util::to_underlying(command)];
			learned.cable = &world.cable;
			learned.channelOrZone = 0;
			learned.noteOrCC = note;
		}
	}
	~LearnedLoopCommands() {
		for (LearnedMIDI& learned : midiEngine.globalMIDICommands) {
			learned.clear();
		}
	}
	LearnedLoopCommands(const LearnedLoopCommands&) = delete;
	LearnedLoopCommands& operator=(const LearnedLoopCommands&) = delete;
	LearnedLoopCommands(LearnedLoopCommands&&) = delete;
	LearnedLoopCommands& operator=(LearnedLoopCommands&&) = delete;
};

// A note pressed and released on the controller.
void send(Instruments& world, uint8_t note, uint8_t channel = 0) {
	bool thru = false;
	playbackHandler.noteMessageReceived(world.cable, true, channel, note, 100, &thru);
	playbackHandler.noteMessageReceived(world.cable, false, channel, note, 0, &thru);
}

// The song view showing, the clip given selected, as holding its pad or entering it selects it, and playing alone on
// the internal clock, as pressing play starts it, with record off, for as long as this lives.
class PlayingInSongView {
public:
	PlayingInSongView(Instruments& world, Clip* selected)
	    : world_(world), midi_clock_(playbackHandler.midiOutClockEnabled) {
		world.song->setCurrentClip(selected);
		deluge::gui::changeRootUI(&sessionView);
		for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
			Clip* clip = world.song->sessionClips.getClipAtIndex(i);
			clip->activeIfNoSolo = clip == selected;
		}
		playbackHandler.midiOutClockEnabled = false;
		playbackHandler.setupPlaybackUsingInternalClock();
		firmware_host::popupTextShown().clear();
		// Partway into the clip's first loop
		play(10);
	}
	~PlayingInSongView() {
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.endPlayback();
		playbackHandler.midiOutClockEnabled = midi_clock_;
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
		firmware_host::popupTextShown().clear();
	}
	PlayingInSongView(const PlayingInSongView&) = delete;
	PlayingInSongView& operator=(const PlayingInSongView&) = delete;
	PlayingInSongView(PlayingInSongView&&) = delete;
	PlayingInSongView& operator=(PlayingInSongView&&) = delete;

	// On to the end of the loop playing, and past it, where a pending clip launches.
	static void playToTheNextLoop() {
		play(kLoopLength - static_cast<int32_t>(playbackHandler.lastSwungTickActioned % kLoopLength) + 1);
	}

private:
	Instruments& world_;
	bool midi_clock_;
};

// The song's clip of an output in a section, if it has one.
Clip* findClipIn(Instruments& world, Output* output, int32_t section) {
	for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
		Clip* clip = world.song->sessionClips.getClipAtIndex(i);
		if (clip->output == output && clip->section == section) {
			return clip;
		}
	}
	return nullptr;
}

// The song's clip of an output in a section, which the test expects.
Clip& clipIn(Instruments& world, Output* output, int32_t section) {
	Clip* clip = findClipIn(world, output, section);
	if (clip == nullptr) {
		unexpected("no clip of the output in the section");
	}
	return *clip;
}

// The clip a loop command created, waiting to launch, which the test expects.
Clip& pendingClip(Instruments& world) {
	for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
		Clip* clip = world.song->sessionClips.getClipAtIndex(i);
		if (clip->isPendingOverdub) {
			return *clip;
		}
	}
	unexpected("no clip waiting to launch");
}

int32_t numClips(Instruments& world) {
	return world.song->sessionClips.getNumElements();
}

// How many notes an instrument clip holds, in all its rows.
int32_t numNotes(Clip& clip) {
	auto& instrument_clip = static_cast<InstrumentClip&>(clip);
	int32_t notes = 0;
	for (int32_t i = 0; i < instrument_clip.noteRows.getNumElements(); ++i) {
		notes += instrument_clip.noteRows.getElement(i)->notes.getNumElements();
	}
	return notes;
}

// A clip soloing, as the song view's solo does, for as long as this lives.
class Soloing {
public:
	Soloing(Instruments& world, Clip* clip) : world_(world), clip_(clip) {
		clip->soloingInSessionMode = true;
		world.song->anyClipsSoloing = true;
	}
	~Soloing() {
		clip_->soloingInSessionMode = false;
		world_.song->anyClipsSoloing = false;
	}
	Soloing(const Soloing&) = delete;
	Soloing& operator=(const Soloing&) = delete;
	Soloing(Soloing&&) = delete;
	Soloing& operator=(Soloing&&) = delete;

private:
	Instruments& world_;
	Clip* clip_;
};

// The take in a section of the synth, recording and playing in place of the one before it, the next waiting.
void checkRecordingTake(Instruments& world, int32_t section) {
	Clip& take = clipIn(world, world.synth, section);
	CHECK(take.getCurrentlyRecordingLinearly());
	CHECK(world.song->isClipActive(&take));
	LONGS_EQUAL(kLoopLength, take.loopLength);
	POINTERS_EQUAL(&take, world.synth->getActiveClip());
	Clip& last = clipIn(world, world.synth, section - 1);
	CHECK(!last.getCurrentlyRecordingLinearly());
	CHECK(!world.song->isClipActive(&last));
	CHECK(clipIn(world, world.synth, section + 1).isPendingOverdub);
}

// What a loop command, sent with an audio clip selected on a track with an input, a looper or not, creates.
struct AudioOverdub {
	int32_t clips_added = 0;
	bool record_on = false;
	// The clip created, if any
	bool on_the_track = false;
	int32_t section = -1;
	bool will_clone_the_track = false;
	// The selected clip, if none is created
	bool overdubbing_in_place = false;
};

AudioOverdub audioOverdub(uint8_t command, bool looper) {
	Instruments world;
	world.audio->inputChannel = AudioInputChannel::LEFT;
	if (looper) {
		world.audio->mode = AudioOutputMode::looper;
	}
	LearnedLoopCommands learned(world);
	PlayingInSongView playing(world, world.audio_clip);
	const int32_t clips_before = numClips(world);

	send(world, command);

	AudioOverdub result;
	result.clips_added = numClips(world) - clips_before;
	result.record_on = playbackHandler.recording == RecordingMode::NORMAL;
	if (result.clips_added != 0) {
		Clip& created = pendingClip(world);
		result.on_the_track = created.output == world.audio;
		result.section = created.section;
		result.will_clone_the_track = created.willCloneOutputForOverdub();
	}
	result.overdubbing_in_place = world.audio_clip->armState == ArmState::ON_TO_RECORD;
	// Before the song goes: a pending audio overdub mustn't launch, as it would record.
	world.song->deletePendingOverdubs();
	return result;
}

// What a grid view loop pad shows and does, pressed with the synth clip selected, shift held or not.
struct GridLoopPad {
	RGB colour;
	int32_t section = -1;
	OverDubType nature = OverDubType::Normal;
};

GridLoopPad gridLoopPad(GridMode pad, bool shift) {
	Instruments world;
	world.song->sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
	const uint32_t loop_pads = runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableGridViewLoopPads);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnableGridViewLoopPads, RuntimeFeatureStateToggle::On);
	PlayingInSongView playing(world, world.synth_clip);
	if (shift) {
		Buttons::buttonAction(deluge::hid::button::SHIFT, true, false);
	}

	GridLoopPad result;
	std::array<std::array<RGB, kDisplayWidth + kSideBarWidth>, kDisplayHeight> image{};
	std::array<std::array<uint8_t, kDisplayWidth + kSideBarWidth>, kDisplayHeight> occupancy{};
	// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-avoid-c-arrays): the sidebar's renderer
	// takes the pads as C arrays.
	sessionView.renderSidebar(0xFFFFFFFF, reinterpret_cast<RGB(*)[kDisplayWidth + kSideBarWidth]>(image.data()),
	                          reinterpret_cast<uint8_t(*)[kDisplayWidth + kSideBarWidth]>(occupancy.data()));
	// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-avoid-c-arrays)
	result.colour = image.at(pad).at(kDisplayWidth + 1);

	sessionView.padAction(kDisplayWidth + 1, pad, 127);
	sessionView.padAction(kDisplayWidth + 1, pad, 0);
	Clip& created = pendingClip(world);
	result.section = created.section;
	result.nature = created.overdubNature;

	if (shift) {
		Buttons::buttonAction(deluge::hid::button::SHIFT, false, false);
	}
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnableGridViewLoopPads, loop_pads);
	return result;
}

// An unlit grid view mode pad's colour.
RGB unlit(RGB colour) {
	return colour.adjust(255, 8);
}
} // namespace

// LOOP TAKE on the selected synth clip creates a clip of the same synth in the lowest section the synth has no clip in,
// and turns record on. At the selected clip's loop end, the take launches, taking the synth from the selected clip,
// and records: a note played into the synth goes into the take, leaving the selected clip as it was. LOOP TAKE sent
// again ends the take at its loop end, and creates no other.
TEST(GlobalMIDICommandTests, ALoopTakeRecordsANewClipOfTheTrackInItsLowestFreeSection) {
	Instruments world;
	world.synth->midiInput.channelOrZone = kSynthChannel;
	LearnedLoopCommands learned(world);
	PlayingInSongView playing(world, world.synth_clip);

	send(world, kLoopTake);
	Clip& take = clipIn(world, world.synth, 1);
	LONGS_EQUAL(4, numClips(world));
	CHECK(take.isPendingOverdub);
	CHECK(take.type == ClipType::INSTRUMENT);
	CHECK(playbackHandler.recording == RecordingMode::NORMAL);
	CHECK(world.song->isClipActive(world.synth_clip));

	PlayingInSongView::playToTheNextLoop();
	CHECK(!take.isPendingOverdub);
	CHECK(take.getCurrentlyRecordingLinearly());
	CHECK(world.song->isClipActive(&take));
	CHECK(!world.song->isClipActive(world.synth_clip));
	POINTERS_EQUAL(&take, world.synth->getActiveClip());

	send(world, 64, kSynthChannel);
	play(12);
	send(world, kLoopTake);
	CHECK(take.armState == ArmState::ON_NORMAL);
	PlayingInSongView::playToTheNextLoop();

	CHECK(!take.getCurrentlyRecordingLinearly());
	CHECK(world.song->isClipActive(&take));
	LONGS_EQUAL(kLoopLength, take.loopLength);
	LONGS_EQUAL(4, numClips(world));
	CHECK(!world.song->hasAnyPendingNextOverdubs());
	LONGS_EQUAL(1, numNotes(take));
	LONGS_EQUAL(0, numNotes(*world.synth_clip));
	LONGS_EQUAL(0, world.synth_clip->section);
}

// A take goes in the lowest section its own track leaves free, whichever sections other tracks' clips are in: here
// the synth has clips in sections 0, 1 and 3, and the kit one in 2, so the take goes in 2. LOOP's new clip, for
// comparison, goes in the selected clip's section, 0.
TEST(GlobalMIDICommandTests, ALoopTakeGoesInTheLowestSectionItsTrackLeavesFreeAndALoopInItsSourcesSection) {
	for (auto [command, section] : {std::pair{kLoopTake, 2}, std::pair{kLoop, 0}}) {
		Instruments world;
		world.addSynthClip()->section = 1;
		world.addSynthClip()->section = 3;
		world.kit_clip->section = 2;
		LearnedLoopCommands learned(world);
		PlayingInSongView playing(world, world.synth_clip);
		const int32_t clips_before = numClips(world);

		send(world, command);

		LONGS_EQUAL(clips_before + 1, numClips(world));
		Clip& created = pendingClip(world);
		CHECK(created.output == world.synth);
		LONGS_EQUAL(section, created.section);
	}
}

// LAYERING LOOP TAKE records a take of the selected clip's length in the synth's lowest free section, and as each
// take ends, the next starts in the next free section, each launching in place of the last. Sent again, it cancels the
// take waiting to start and turns record off, and the take recording ends at its loop end, the last.
TEST(GlobalMIDICommandTests, ALayeringLoopTakeRecordsTakesIntoFreeSectionsUntilSentAgain) {
	Instruments world;
	LearnedLoopCommands learned(world);
	PlayingInSongView playing(world, world.synth_clip);

	send(world, kLayeringLoopTake);
	CHECK(clipIn(world, world.synth, 1).isPendingOverdub);
	CHECK(playbackHandler.recording == RecordingMode::NORMAL);

	for (int32_t section = 1; section <= 3; ++section) {
		PlayingInSongView::playToTheNextLoop();
		checkRecordingTake(world, section);
	}
	LONGS_EQUAL(3 + 4, numClips(world));

	send(world, kLayeringLoopTake);
	CHECK(findClipIn(world, world.synth, 4) == nullptr);
	CHECK(!world.song->hasAnyPendingNextOverdubs());
	CHECK(playbackHandler.recording == RecordingMode::OFF);
	Clip& last = clipIn(world, world.synth, 3);
	CHECK(last.getCurrentlyRecordingLinearly());

	PlayingInSongView::playToTheNextLoop();
	CHECK(!last.getCurrentlyRecordingLinearly());
	CHECK(world.song->isClipActive(&last));
	LONGS_EQUAL(kLoopLength, last.loopLength);
	LONGS_EQUAL(3 + 3, numClips(world));
}

// With a clip of the synth in every section, LOOP TAKE and LAYERING LOOP TAKE create nothing, say there are no free
// sections for takes, and leave record off. LOOP, which puts its clip in the selected clip's section, still creates
// one.
TEST(GlobalMIDICommandTests, ATakeOnATrackWithEverySectionUsedCreatesNothing) {
	Instruments world;
	for (int32_t section = 1; section < kMaxNumSections; ++section) {
		world.addSynthClip()->section = section;
	}
	LearnedLoopCommands learned(world);
	PlayingInSongView playing(world, world.synth_clip);
	const int32_t clips_before = numClips(world);

	for (uint8_t command : {kLoopTake, kLayeringLoopTake}) {
		firmware_host::popupTextShown().clear();
		send(world, command);

		LONGS_EQUAL(clips_before, numClips(world));
		CHECK(!world.song->hasAnyPendingNextOverdubs());
		STRCMP_EQUAL("No free sections for takes", firmware_host::popupTextShown().c_str());
		CHECK(playbackHandler.recording == RecordingMode::OFF);
	}

	send(world, kLoop);
	LONGS_EQUAL(clips_before + 1, numClips(world));
	CHECK(playbackHandler.recording == RecordingMode::NORMAL);
}

// While a clip is soloing, each loop command creates nothing, says it can't create an overdub while clips solo, and
// leaves record off. Before, the song view's record and section pads said so, but a loop command turned record on
// with nothing to record.
TEST(GlobalMIDICommandTests, ALoopCommandCreatesNothingWhileAClipIsSoloing) {
	for (uint8_t command : {kLoop, kLayeringLoop, kLoopTake, kLayeringLoopTake}) {
		Instruments world;
		LearnedLoopCommands learned(world);
		PlayingInSongView playing(world, world.synth_clip);
		Soloing soloing(world, world.kit_clip);
		const int32_t clips_before = numClips(world);

		send(world, command);

		LONGS_EQUAL(clips_before, numClips(world));
		CHECK(!world.song->hasAnyPendingNextOverdubs());
		STRCMP_EQUAL("Can't create overdub while clips soloing", firmware_host::popupTextShown().c_str());
		CHECK(playbackHandler.recording == RecordingMode::OFF);
	}
}

// On an audio track with an input, LOOP's overdub goes in the selected clip's section and will launch on a copy of
// the track (its output cloned); a take stays on the track, in its lowest free section. What they record isn't
// followed: the tests can't record audio (unbuilt_audio.cpp).
TEST(GlobalMIDICommandTests, AnAudioTracksTakeStaysOnTheTrack) {
	const AudioOverdub loop = audioOverdub(kLoop, false);
	const AudioOverdub take = audioOverdub(kLoopTake, false);

	LONGS_EQUAL(1, loop.clips_added);
	CHECK(loop.record_on);
	CHECK(loop.on_the_track);
	LONGS_EQUAL(0, loop.section);
	CHECK(loop.will_clone_the_track);

	LONGS_EQUAL(1, take.clips_added);
	CHECK(take.record_on);
	CHECK(take.on_the_track);
	LONGS_EQUAL(1, take.section);
	CHECK(!take.will_clone_the_track);
}

// On an audio looper track, LOOP overdubs the selected clip itself, creating no clip, and a take is still a new clip
// on the track, in its lowest free section.
TEST(GlobalMIDICommandTests, ALooperTracksTakeIsANewClip) {
	const AudioOverdub loop = audioOverdub(kLoop, true);
	const AudioOverdub take = audioOverdub(kLoopTake, true);

	LONGS_EQUAL(0, loop.clips_added);
	CHECK(loop.record_on);
	CHECK(loop.overdubbing_in_place);

	LONGS_EQUAL(1, take.clips_added);
	CHECK(take.record_on);
	CHECK(take.on_the_track);
	LONGS_EQUAL(1, take.section);
	CHECK(!take.will_clone_the_track);
	CHECK(!take.overdubbing_in_place);
}

// A take left by LAYERING LOOP TAKE, launched again by hand with record on, records as any clip does, but doesn't
// start a new chain of takes: only a recording the loop commands arm layers on.
TEST(GlobalMIDICommandTests, ATakeLaunchedByHandWithRecordOnStartsNoMoreTakes) {
	Instruments world;
	LearnedLoopCommands learned(world);
	PlayingInSongView playing(world, world.synth_clip);
	// Two takes, in sections 1 and 2: the second plays on once they end.
	send(world, kLayeringLoopTake);
	PlayingInSongView::playToTheNextLoop();
	PlayingInSongView::playToTheNextLoop();
	send(world, kLayeringLoopTake);
	PlayingInSongView::playToTheNextLoop();
	Clip& take = clipIn(world, world.synth, 1);
	CHECK(take.overdubNature == OverDubType::ContinuousLayeringTake);
	CHECK(!world.song->isClipActive(&take));
	CHECK(world.song->isClipActive(&clipIn(world, world.synth, 2)));
	const int32_t clips_before = numClips(world);

	// The first take's pad pressed in the song view with record on.
	int32_t index = world.song->sessionClips.getIndexForClip(&take);
	playbackHandler.recording = RecordingMode::NORMAL;
	session.toggleClipStatus(&take, &index, false, 0);
	PlayingInSongView::playToTheNextLoop();

	CHECK(world.song->isClipActive(&take));
	CHECK(take.getCurrentlyRecordingLinearly());
	CHECK(!world.song->hasAnyPendingNextOverdubs());
	LONGS_EQUAL(clips_before, numClips(world));
}

// In grid view with the loop pads on, the red and magenta pads trigger LOOP and LAYERING LOOP; with shift held they
// turn orange and cyan and trigger LOOP TAKE and LAYERING LOOP TAKE, whose take goes in the synth's lowest free
// section, 1, rather than the selected clip's, 0.
TEST(GlobalMIDICommandTests, ShiftTurnsTheGridViewLoopPadsToTheTakeCommands) {
	const GridLoopPad loop = gridLoopPad(GridMode::RED, false);
	const GridLoopPad layering_loop = gridLoopPad(GridMode::MAGENTA, false);
	const GridLoopPad loop_take = gridLoopPad(GridMode::RED, true);
	const GridLoopPad layering_loop_take = gridLoopPad(GridMode::MAGENTA, true);

	CHECK(loop.colour == unlit(deluge::gui::colours::red));
	CHECK(loop.nature == OverDubType::Normal);
	LONGS_EQUAL(0, loop.section);
	CHECK(layering_loop.colour == unlit(deluge::gui::colours::magenta));
	CHECK(layering_loop.nature == OverDubType::ContinuousLayering);
	LONGS_EQUAL(0, layering_loop.section);
	CHECK(loop_take.colour == unlit(deluge::gui::colours::orange));
	CHECK(loop_take.nature == OverDubType::Take);
	LONGS_EQUAL(1, loop_take.section);
	CHECK(layering_loop_take.colour == unlit(deluge::gui::colours::cyan));
	CHECK(layering_loop_take.nature == OverDubType::ContinuousLayeringTake);
	LONGS_EQUAL(1, layering_loop_take.section);
}
