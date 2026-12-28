// What the tests built on the firmware (this directory) set and read of it in place of its hardware and the user.
#pragma once
#include "OSLikeStuff/scheduler_api.h"
#include "definitions_cxx.hpp"
#include "gui/context_menu/overwrite_file.h"
#include "gui/ui/ui.h"
#include "gui/views/session_view.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// The firmware's count of UIs open and the one it keeps for getCurrentUI() while none is, during a song's load
// (gui/ui/ui.cpp). ui.h doesn't declare them.
namespace deluge::gui {
// NOLINTBEGIN(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
extern int32_t numUIsOpen;
extern UI* lastUIBeforeNullifying;
// NOLINTEND(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
} // namespace deluge::gui

namespace firmware_host {

// What the card routine runs (routineForSD(), unbuilt_card.cpp), which the firmware's writer runs every 256 bytes it
// writes and which services MIDI input then: a test's own, as there's no card. None fails the test.
extern std::function<void()> card_routine;

// No UI shown, as before a test showed one: there's no current or root UI.
inline void showNoUI() {
	deluge::gui::numUIsOpen = 0;
	deluge::gui::lastUIBeforeNullifying = nullptr;
}

// A UI open over the root one for as long as this lives, as one is while a song is written: the confirmation to
// overwrite its file, which saves it (context_menu::OverwriteFile::acceptCurrentOption()). The save screen under it
// can't be opened, as there's no card to browse (unbuilt_card.cpp).
class SavingSong {
public:
	SavingSong() {
		deluge::gui::setRootUILowLevel(&deluge::gui::sessionView);
		deluge::gui::openUI(&deluge::gui::context_menu::overwriteFile);
	}
	SavingSong(const SavingSong&) = delete;
	SavingSong& operator=(const SavingSong&) = delete;
	SavingSong(SavingSong&&) = delete;
	SavingSong& operator=(SavingSong&&) = delete;
	~SavingSong() { showNoUI(); }
};

// A card put in, held in memory: a blank FAT16 volume (unbuilt_card.cpp), mounted as the firmware mounts a card it
// finds initialised (StorageManager::initSD()), whose error it returns. Without one, no card is in.
Error insertCard();
void removeCard();
// The card in memory in for as long as this lives. Taking it out leaves no card in, and forgets what was on it.
class CardIn {
public:
	// The mount's error, which a test checks is none.
	Error const mounted = insertCard();

	CardIn() = default;
	CardIn(const CardIn&) = delete;
	CardIn& operator=(const CardIn&) = delete;
	CardIn(CardIn&&) = delete;
	CardIn& operator=(CardIn&&) = delete;
	~CardIn() { removeCard(); }
};

// The error the firmware last showed (Display::displayError()), which a test may clear.
Error& shownError();
// How many notifications the firmware has shown, e.g. a horizontal menu's of the value an edit set.
int32_t& notificationsShown();
// The last text the firmware showed as its console's, e.g. "Clip multiplied", which a test resets.
std::string& consoleTextShown();
// The last popup's text the firmware showed, e.g. "Automation pasted", which a test resets.
std::string& popupTextShown();
// Whether a USB host has started a multitrack session (usb_audio::multitrackActive()). None has, as no host is
// connected, unless a test says so.
bool& usbMultitrackSession();
// Whether a note may start its voice at once, as in a render with time to spare. Not until a test says so: no codec
// is connected, so no render runs, and a note waits for one (DeferredNoteOns).
bool& voicesStart();

// Collects what the firmware schedules to run once (addOnceTask()) for as long as this lives, for the test to run when
// it says so. Without one, scheduling fails the test, as the scheduler isn't built (unbuilt_scheduler.cpp).
class OnceTasks {
public:
	OnceTasks();
	OnceTasks(const OnceTasks&) = delete;
	OnceTasks& operator=(const OnceTasks&) = delete;
	OnceTasks(OnceTasks&&) = delete;
	OnceTasks& operator=(OnceTasks&&) = delete;
	~OnceTasks();
	// Runs those scheduled so far, whatever they were to wait, and returns how many there were. What they schedule
	// waits for the next call.
	size_t run();
	void add(TaskHandle task) { tasks_.push_back(task); }

private:
	std::vector<TaskHandle> tasks_;
};

// Playback running on the internal clock in session, as pressing play starts it, for as long as this lives. The audio
// routine which would move it on isn't built (unbuilt_audio.cpp): a test says how many swung ticks the clock is past
// the last one playback actioned (ticksIn()). No event is scheduled yet, so nothing holds the clock back; a clip
// expecting one schedules it (PlaybackHandler::expectEvent()). samplesPerTick sets the song's tempo.
class Playing {
public:
	explicit Playing(Song& song, double samplesPerTick = 2205) {
		song.setTempoFromNumSamples(samplesPerTick, false);
		currentPlaybackMode = &session;
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE | PLAYBACK_SWITCHED_ON;
		playbackHandler.nextTimerTickScheduled = 1;
		playbackHandler.lastTimerTickActioned = 0;
		playbackHandler.timeLastTimerTickBig = static_cast<uint64_t>(AudioEngine::audioSampleTimer) << 32;
		playbackHandler.swungTicksTilNextEvent = INT32_MAX;
		ticksIn(0);
	}
	Playing(const Playing&) = delete;
	Playing& operator=(const Playing&) = delete;
	Playing(Playing&&) = delete;
	Playing& operator=(Playing&&) = delete;
	~Playing() {
		playbackHandler.playbackState = 0;
		playbackHandler.nextTimerTickScheduled = 0;
		currentPlaybackMode = nullptr;
	}
	// The clock is ticks swung ticks past the last one playback actioned.
	static void ticksIn(int32_t ticks) {
		playbackHandler.lastSwungTickActioned = playbackHandler.lastTimerTickActioned - ticks;
	}
};
} // namespace firmware_host
