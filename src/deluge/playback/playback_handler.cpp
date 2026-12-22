/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "playback/playback_handler.h"
#include "base/function_ref.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "control/midi_dispatch.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "host/chains/params.h"
#include "io/midi/learned_dispatch.h"
#include "io/midi/mapping_index.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_bindings.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_transpose.h"
#include "libdeluge/audio_io.h"
#include "libdeluge/storage_busy.h"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/reversion.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_begin_playback.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_song_settings.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/delay_type.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/sample/sample_holder.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/sync.h"
#include "playback/clock_output_scheduler.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/launch_command.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/move_section.h"
#include "playback/playhead_checks.h"
#include "playback/recording_pass.h"
#include "playback/render_requests.h"
#include "playback/trigger_clock_input.h"
#include "plugin/types/sync.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/metronome/metronome.h"
#include "processing/players/playing_value.h"
#include "processing/recording/foreground_recording.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "project/device_settings.h"
#include "project/lane_write_scope.h"
#include "project/midi_settings.h"
#include "project/param_address.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "runtime/app_loop.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/etl_string.h"
#include "util/functions.h"
#include "util/misc.h"
#include "util/notify.h"
#include "util/shell_slice_out.h"
#include <cassert>
#include <etl/string.h>
#include <math.h>

#include "libdeluge/signals.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/topology/topology_publication.h"
#include "playback/playback_log.h"

import std.compat;
import deluge.midi.protocol;
import deluge.midi.wire;
import deluge.dsp.core;
import deluge.base.contract;
import deluge.base.text.number_format;

using namespace deluge::site::literals;

using deluge::playback::playback_log;

PlaybackHandler playbackHandler{};

extern void songLoaded(Song* song);

#define slowpassedTimePerInternalTickSlowness 8

namespace {
/// @brief A quarter of the tick time @p t (a sample count's word, read as Q31) raised by the Q30 @p factor (1.05 or
/// 1.01): the high word, to compare with t >> 2.
int32_t quarter_raised(deluge::dsp::Q<30> factor, int32_t t) {
	return mul(factor, deluge::dsp::Q<31>::from_raw(t)).raw();
}
} // namespace

GlobalMIDICommand pendingGlobalMIDICommand = GlobalMIDICommand::NONE; // -1 means none
int32_t pendingGlobalMIDICommandNumClustersWritten;

// FineTempoKnob variable
int32_t tempoKnobMode = 1;

bool currentlyActioningSwungTickOrResettingPlayPos = false;

PlaybackHandler::PlaybackHandler() {
	tapTempoNumPresses = 0;
	playbackState = 0;
	analogInTicksPPQN = 24;
	analogOutTicksPPQN = 24;
	analogClockInputAutoStart = true;
	metronomeOn = false;
	midiOutClockEnabled = true;
	midiInClockEnabled = true;
	tempoMagnitudeMatchingEnabled = false;
	posToNextContinuePlaybackFrom = 0;
	stopOutputRecordingAtLoopEnd = false;
	recording = RecordingMode::OFF;
	countInBars = 1;
	timeLastMIDIStartOrContinueMessageSent = 0;
	currentVisualCountForCountIn = 0;
	skipAnalogClocks = 0;
	skipMidiClocks = 0;
}

void PlaybackHandler::midiRoutine() {
	if ((stemExport.processStarted && stemExport.renderOffline)) [[unlikely]] {
		//  todo - should add the ability to block the task in the task manager instead but whatever
		return;
	}
	// The song's tick may have left the MIDI mapping index work: an overdub's cloned knobs, a changed song.
	deluge::midi::refreshMappingIndex();

	// Check incoming USB MIDI
	midiEngine.checkIncomingUsbMidi();

	// Check incoming DIN MIDI
	midiEngine.checkIncomingDinMidi();

	// Send what fits of each SysEx going out
	midiEngine.pumpOutgoingSysex();
}

// This function will be called repeatedly, at all times, to see if it's time to do a tick, and such
void PlaybackHandler::routine() {
	if ((stemExport.processStarted && stemExport.renderOffline)) [[unlikely]] {
		//  todo - should add the ability to block the task in the task manager instead but whatever
		return;
	}
	// Check analog clock input
	if (const auto stamp = deluge::playback::triggerClockEdges.pop()) {
		analogClockRisingEdge(*stamp);
	}

	// If we're playing synced to analog clock input, auto-start mode, and there hasn't been a rising edge for a while,
	// then stop
	if (isExternalClockActive() && usingAnalogClockInput && analogClockInputAutoStart
	    && (int32_t)(AudioEngine::audioSampleTimer - timeLastAnalogClockInputRisingEdge) > (kSampleRate >> 1)) {
		endPlayback();
	}
}

bool PlaybackHandler::holdNextSongIfBusy() {
	// A song load takes down every UI over the song, the recorder's included, and arms the swap that retires the song
	// an input take attaches to: held back until the take ends, the take attaches where it was recorded and the next
	// song follows (see slowRoutine()). A slice out is held the same way: it lands its drums in the outgoing song's
	// kit, and only the guest it would take down finishes it. Each hold says so.
	if (deluge::recording::inputTakeInProgress()) {
		nextSongPending_ = true;
		deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_NEXT_SONG_AFTER_TAKE);
		return true;
	}
	if (deluge::gui::ui::shellSliceOut()) {
		nextSongPending_ = true;
		deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_NEXT_SONG_AFTER_SLICE);
		deluge::runtime::appLoop.request(slowJob);
		return true;
	}
	return false;
}

void PlaybackHandler::slowRoutine() {
	// A next-song held back by an input take goes once the take is over: clearing the foreground recording asks for
	// this job's run (AudioEngine::setForegroundRecording). One held back by a slice is tried again until the slice is
	// in: nothing publishes its end.
	if (nextSongPending_ && !deluge::recording::inputTakeInProgress()) {
		if (deluge::gui::ui::shellSliceOut()) {
			deluge::runtime::appLoop.requestAt(slowJob, deluge::runtime::nowUs() + kSlowRetryUs);
		}
		else {
			nextSongPending_ = false;
			currentSong->loadNextSong();
		}
	}

	// See if any MIDI commands are pending which couldn't be actioned before (see comments in tryGlobalMIDICommands())
	if (pendingGlobalMIDICommand != GlobalMIDICommand::NONE && deluge_storage_fs_busy()) {
		deluge::runtime::appLoop.requestAt(slowJob, deluge::runtime::nowUs() + kSlowRetryUs);
		return;
	}
	if (pendingGlobalMIDICommand != GlobalMIDICommand::NONE) {

		playback_log::debug("actioning pending command -----------------------------------------"_f);

		// Snapshot which command (UNDO vs REDO) and clear the pending flag now, before handing it over. A
		// reversion whose samples have to be loaded outlives this call, and slowRoutine() can be re-entered
		// before it ends — e.g. from this same job's own next run (deluge.cpp). Clearing
		// pendingGlobalMIDICommand here means a re-entrant call sees NONE and does nothing, instead of asking
		// for the same command twice.
		GlobalMIDICommand command = pendingGlobalMIDICommand;
		pendingGlobalMIDICommand = GlobalMIDICommand::NONE;

		if (actionLogger.allowedToDoReversion()) {

			if (ALPHA_OR_BETA_VERSION && pendingGlobalMIDICommandNumClustersWritten) {
				std::array<char, 12> buffer{};
				deluge::base::notify::notice(
				    deluge::base::text::format_int(buffer, pendingGlobalMIDICommandNumClustersWritten));
			}

			// The reversion runs on the interaction tier: it loads the files its consequences will bind
			// first, then reverts card-free. One already in flight refuses this one rather than queueing
			// it -- see deluge::model::Reversion.
			(void)deluge::model::reversion.request(command == GlobalMIDICommand::REDO
			                                           ? deluge::model::Reversion::Direction::Redo
													   : deluge::model::Reversion::Direction::Undo);
		}
	}
}

void PlaybackHandler::playButtonPressed(int32_t buttonPressLatency) {

	// If not currently playing
	if (!playbackState) {
		setupPlaybackUsingInternalClock(buttonPressLatency);
		playback_log::debug("Play"_f);
	}

	// Or if currently playing...
	else {
		playback_log::debug("~Play"_f);

		bool accessibility = FlashStorage::accessibilityShortcuts;

		RootUI* rootUI = getRootUI();

		bool isArrangerView =
		    arrangerIs(rootUI)
		    || (rootUI == &performanceView && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1)
		    || (automation_is(rootUI) && automation_on_arranger_view());

		bool isRestartShortcutPressed =
		    (accessibility && Buttons::isButtonPressed(deluge::hid::button::CROSS_SCREEN_EDIT))
		    || (!accessibility && Buttons::isButtonPressed(deluge::hid::button::X_ENC));

		bool isArrangementPadPressed = isArrangerView && arrangerHoldingInstance();
		// placeholders:
		// isSongPadPressed = restart playhead in song view
		// isClipPadPressed = restart playhead in clip view

		bool isSequencerPadPressed = isArrangementPadPressed; // add isSongPadPressed and isClipPadPressed here

		// If holding restart shortcut down...
		// or holding pad in arranger view (and eventually song and clip views)
		if (isRestartShortcutPressed || isSequencerPadPressed) {
			// If wanting to switch into arranger...
			if (currentPlaybackMode == &session && isArrangerView) {
				if (isArrangementPadPressed) {
					arrangementPosToStartAtOnSwitch = arrangerLastInteractedArrangementPos();
				}
				else {
					arrangementPosToStartAtOnSwitch = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
				}
				session.armForSwitchToArrangement();
				deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
				deluge::base::notify::notice_cancel_popup();
			}

			// Otherwise, if internal clock, restart playback
			else {
				if (isInternalClockActive() && recording != RecordingMode::ARRANGEMENT) {
					forceResetPlayPos(currentSong);
				}
				else {
					deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_FOLLOWING_EXTERNAL_CLOCK);
				}
			}
		}

		// Or, normal
		else {

			// If playing synced to analog clock input and it's on auto-start mode, don't let them stop, because it'd
			// just auto-start again
			if (isExternalClockActive()) {
				if (usingAnalogClockInput && analogClockInputAutoStart) {
					return;
				}
			}
			else if (!isEitherClockActive()) {
				finishTempolessRecording(false, buttonPressLatency);
				return;
			}

			endPlayback();
		}
	}
}

static const uint32_t recordButtonUIModes[] = {UI_MODE_HORIZONTAL_ZOOM, UI_MODE_HORIZONTAL_SCROLL,
                                               UI_MODE_RECORD_COUNT_IN, UI_MODE_AUDITIONING, 0};

void PlaybackHandler::recordButtonPressed() {

	// A root whose own hold is not a UI mode answers for it.
	if (isUIModeWithinRange(recordButtonUIModes) && !rootUIRefusesRecordToggle()) {

		if (recording == RecordingMode::OFF) {
			deluge::playback::begin_pass(); // record start: what follows is a take of its own
		}

		// Disallow recording to begin if song pre-loaded
		if (recording == RecordingMode::OFF && preLoadedSong) {
			return;
		}

		bool wasRecordingArrangement = (recording == RecordingMode::ARRANGEMENT);

		if (recording == RecordingMode::OFF) {
			recording = RecordingMode::NORMAL;
		}
		else {
			switch_recording_off();
		}

		if (recording == RecordingMode::OFF) {

			if (!wasRecordingArrangement && playbackState) {
				if (currentPlaybackMode == &session) {
					bool anyClipsRemoved = currentSong->deletePendingOverdubs(nullptr, nullptr, true);
					if (anyClipsRemoved) {
						// use root UI in case this is called from performance view
						sessionRequestRendering(getRootUI());
					}
				}
				else {
					arrangement.endAnyLinearRecording();
				}
			}
		}
		setLedStates();
		if (wasRecordingArrangement) {
			currentSong->setParamsInAutomationMode(false);
			currentSong->endInstancesOfActiveClips(getActualArrangementRecordPos());
			currentSong->resumeClipsClonedForArrangementRecording();
			deluge::base::notify::raise(deluge::base::notify::Dirty::ViewLeds); // the song LED back
		}
	}
}

void PlaybackHandler::setupPlaybackUsingInternalClock(int32_t buttonPressLatency, bool allowCountIn,
                                                      bool restartingPlayback, bool restartingPlaybackAtBeginning) {
	if (!currentSong) {
		return;
	}

	decideOnCurrentPlaybackMode(); // Must be done up here - we reference currentPlaybackMode a bit below

	int32_t newPos = 0;

	RootUI* rootUI = getRootUI();
	// The arranger as the root, whichever view hosts it.
	const bool arrangerRoot = arrangerIs(rootUI);

	// here we will figure out if we should start playback from the current screen or arrangement pad pressed
	bool startFromCurrentScreen = false;
	bool isArrangementPadPressed = false;

	// if we're restarting playback from beginning, do that
	if (!restartingPlaybackAtBeginning) {
		bool isArrangerView =
		    arrangerRoot
		    || (rootUI == &performanceView && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1)
		    || (automation_is(rootUI) && automation_on_arranger_view());

		// second priority - if we're holding pad in arranger, play from that pad
		isArrangementPadPressed = isArrangerView && arrangerHoldingInstance();

		// if not holding arranger pad, we'll check the scenarios for starting playback from current screen
		if (!isArrangementPadPressed) {
			// if playback was already on and you pressed restart shortcut
			if (restartingPlayback) {
				startFromCurrentScreen = true;
			}
			// if playback was off
			else {
				bool accessibility = FlashStorage::accessibilityShortcuts;
				bool isRestartShortcutPressed =
				    (accessibility && Buttons::isButtonPressed(deluge::hid::button::CROSS_SCREEN_EDIT))
				    || (!accessibility && Buttons::isButtonPressed(deluge::hid::button::X_ENC));

				bool alternativePlaybackStartBehaviour =
				    runtimeFeatureSettings.get(RuntimeFeatureSettingType::AlternativePlaybackStartBehaviour)
				    == RuntimeFeatureStateToggle::On;

				bool recordingToArranger = isArrangerView && (recording == RecordingMode::NORMAL);
				bool inArrangerCrossScreen = isArrangerView && currentSong->persistentView.arrangerAutoScrollModeActive;

				// Cross screen (arranger auto scroll) and alternativePlaybackStartBehaviour both flip the
				// *default* direction so that plain play starts from the current screen; the restart shortcut
				// always toggles the other way. This guarantees one combo starts from the current screen and
				// the other from the beginning, even when cross screen and the community setting are both on
				// (issue #3166). Recording into arranger always starts from the current screen.

				bool startFromCurrentScreenByDefault = alternativePlaybackStartBehaviour || inArrangerCrossScreen;

				startFromCurrentScreen =
				    recordingToArranger || (isRestartShortcutPressed != startFromCurrentScreenByDefault);
			}
		}
	}

	int32_t navSys;
	// we might not need this but just always grab it for simplicity
	if (arrangerRoot) {
		navSys = NAVIGATION_ARRANGEMENT;
	}
	else {
		navSys = NAVIGATION_CLIP;
	}

	// playback restart command - restart should always restart, regardless of what else you're doing. playback
	// restart command follows play button logic
	if (restartingPlaybackAtBeginning) {
		newPos = 0;
	}
	// second priority - if you're holding an arranger pad then restart from there
	else if (isArrangementPadPressed) {
		newPos = arrangerLastInteractedArrangementPos();
	}
	// next is <> + play / cross screen + play, or recording into arranger - start from the current left edge scroll
	// position this is good even for cross screen playback since the last cursor position isn't visible
	else if (startFromCurrentScreen) {
		newPos = currentSong->persistentView.xScroll[navSys];
	}

	// See if we're gonna do a tempoless record
	bool doingTempolessRecord = currentPlaybackMode->wantsToDoTempolessRecord(newPos);

	if (!doingTempolessRecord) {
		buttonPressLatency = 0;
	}

	// See if we want a count-in
	if (allowCountIn && !doingTempolessRecord && recording == RecordingMode::NORMAL && countInBars
	    && (!currentUIMode || currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON) && getCurrentUI() == rootUI) {

		ticksLeftInCountIn = currentSong->getBarLength() * countInBars;
		currentVisualCountForCountIn = 0; // Reset it. In a moment it'll display as 4 - 12.
		currentUIMode = UI_MODE_RECORD_COUNT_IN;
	}
	else {
		ticksLeftInCountIn = 0;
	}

	// Remember that the "next" tick (the one we're gonna do right now) is to happen at now-time

	numOutputClocksWaitingToBeSent = 0;

	// Want to send start / continue message, probably
	if (currentlySendingMIDIOutputClocks()) {
		if (newPos) { // "continue"
			sendOutPositionViaMIDI(newPos,
			                       !ticksLeftInCountIn); // "Continue" message will only be sent if no count-in
		}
		else { // "start"
			if (!doingTempolessRecord && !ticksLeftInCountIn) {
				midiEngine.sendStart(this);
			}
		}
	}

	int32_t newPlaybackState = PLAYBACK_SWITCHED_ON;
	if (!doingTempolessRecord) {
		newPlaybackState |= PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	}

	// The next timer tick will be 0, and we need to set this here because the call to setupPlayback(), below,
	// may well do things which need to look at the current internal tick count (e.g. AudioClip::resume()), and that
	// reads from this.
	nextTimerTickScheduled = 0;

	setupPlayback(newPlaybackState, newPos, true, buttonPressLatency);
	deluge::playback::injectRenderAt(deluge::playback::InjectAt::StartBeforeClock);
	releaseTicks();
}

void PlaybackHandler::releaseTicks() {
	deluge::playback::MoveSection section{"PlaybackHandler::releaseTicks"};
	if (isInternalClockActive()) {
		// The first tick is due now, after everything setupPlayback() did
		timeNextTimerTickBig = (uint64_t)AudioEngine::audioSampleTimer << 32;
	}
	swungTicksTilNextEvent = 0; // Need to ensure this, here, otherwise, it'll be set to some weird thing by some
	                            // recent call to expectEvent()
	noteTicksResumed();
	ticksHeld_ = false;
}

bool PlaybackHandler::holdTicks() {
	deluge::playback::MoveSection section{"PlaybackHandler::holdTicks"};
	const bool wasHeld = ticksHeld_;
	if (!wasHeld) {
		noteTicksHeld();
	}
	ticksHeld_ = true;
	return wasHeld;
}

void PlaybackHandler::resumeTicks(bool wasHeld) {
	deluge::playback::MoveSection section{"PlaybackHandler::resumeTicks"};
	if (!wasHeld) {
		noteTicksResumed();
	}
	ticksHeld_ = wasHeld;
}

void PlaybackHandler::noteTicksHeld() {
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	ticksHeldSinceUs_ = deluge::memory::onRenderTier() ? 0 : deluge::playback::MaskedSpan::nowUs();
#endif
}

void PlaybackHandler::noteTicksResumed() {
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	// Ticks that fell due meanwhile run together when they resume: how long they waited is reported with the spans
	if (ticksHeldSinceUs_ != 0) {
		deluge::playback::MaskedSpan::record(
		    "PlaybackHandler ticks held",
		    static_cast<uint32_t>(deluge::playback::MaskedSpan::nowUs() - ticksHeldSinceUs_));
		ticksHeldSinceUs_ = 0;
	}
#endif
}

bool PlaybackHandler::currentlySendingMIDIOutputClocks() {
	return midiOutClockEnabled;
}

uint32_t PlaybackHandler::timerTicksToOutputTicks(uint32_t timerTicks) {
	// If inside world spinning faster than outside world
	if (clock_.inside_world_tick_magnitude() > 0) {
		timerTicks >>= clock_.inside_world_tick_magnitude();

		// If outside world spinning faster than inside world
	}
	else if (clock_.inside_world_tick_magnitude() < 0) {
		timerTicks <<= (0 - clock_.inside_world_tick_magnitude());
	}

	return timerTicks;
}

void PlaybackHandler::tapTempoAutoSwitchOff() {
	tapTempoNumPresses = 0;
	setLedStates();
}

void PlaybackHandler::decideOnCurrentPlaybackMode() {
	// If in arranger...
	if (arrangerIs(getRootUI())
	    || (!getRootUI() && currentSong && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1)) {
		goto useArranger;
	}

	if (!rootUIIsClipMinderScreen() && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1) {
		goto useArranger;
	}

	if (rootUIIsClipMinderScreen()
	    && (currentSong->persistentView.lastClipInstanceEnteredStartPos != -1
	        || getCurrentClip()->isArrangementOnlyClip())) {
useArranger:
		deluge::playback::notePositionWrite();
		currentPlaybackMode = &arrangement;
	}
	else {
		deluge::playback::notePositionWrite();
		currentPlaybackMode = &session;
	}
}

// Call decideOnCurrentPlaybackMode() before this
void PlaybackHandler::setupPlayback(int32_t newPlaybackState, int32_t playFromPos,
                                    bool shouldShiftAccordingToClipInstance,
                                    int32_t buttonPressLatencyForTempolessRecord) {

	deluge::playback::begin_pass(); // play start: what is recorded from here is a take of its own

	if (shouldShiftAccordingToClipInstance && currentPlaybackMode == &arrangement && rootUIIsClipMinderScreen()) {
		playFromPos += currentSong->persistentView.lastClipInstanceEnteredStartPos;
	}

	{
		deluge::playback::MoveSection section{"PlaybackHandler::setupPlayback"};
		// No tick until releaseTicks(): the clips are positioned, and may begin recording, first.
		if (!ticksHeld_) {
			noteTicksHeld();
		}
		ticksHeld_ = true;

		ignoringMidiClockInput = false;
		stopOutputRecordingAtLoopEnd = false;

		lastSwungTickActioned = 0;
		firstSwungTickPending = true;
		lastTriggerClockOutTickDone = -1;
		lastMIDIClockOutTickDone = -1;
		timeLastMIDIClockOutTickSent = 0;
		timeLastTriggerClockOutTickSent = 0;

		swungTickScheduled = false;
		triggerClockOutTickScheduled = false;
		midiClockOutTickScheduled = false;

		swungTicksTilNextEvent = 0; // Until recently (Aug 2019) I did not do this here for some reason I can't
		                            // remember and insanely most stuff worked

		deluge::playback::notePositionWrite();
		playbackState = newPlaybackState;
		cvEngine.playbackBegun(); // Call this *after* playbackState is set. If there's a count-in, nothing will happen

		currentPlaybackMode->setupPlayback(); // This doesn't call the audio routine

		// Start synced global LFOs with fresh state, including sounds without an active clip.
		// Periodic timer ticks only realign their phase.
		currentSong->resyncLFOs(true);
	}

	arrangerReassessFollow(playFromPos);

	setLedStates();

	deluge::base::notify::raise(deluge::base::notify::Dirty::PlaybackState);

	// The render holds its ticks until releaseTicks(), so nothing but this writes the flag meanwhile.
	currentlyActioningSwungTickOrResettingPlayPos = true;
	currentPlaybackMode->resetPlayPos(playFromPos, !ticksLeftInCountIn, buttonPressLatencyForTempolessRecord);
	currentlyActioningSwungTickOrResettingPlayPos = false;

	posToNextContinuePlaybackFrom = playFromPos;

	metronomeOffset = playFromPos;

	// We can only set these to -1 after calling the stuff above
	// lastSwungTickDone = -1;

	// when starting playback send updated feedback values for the current clip
	// or active clip selected for midi follow control
	deluge::midi::follow::send_feedback();
}

void PlaybackHandler::endPlayback() {
	if (isInternalClockActive() && currentlySendingMIDIOutputClocks()) {
		midiEngine.sendStop(this);
	}

	ignoringMidiClockInput = false;
	if (currentUIMode == UI_MODE_RECORD_COUNT_IN) {
		currentUIMode = UI_MODE_NONE;
	}

	bool wasRecordingArrangement = (recording == RecordingMode::ARRANGEMENT);

	// Rohan: Must happen after currentSong->endInstancesOfActiveClips() is called (ok I can't
	// remember why I wrote that, and now it needs to happen before so that
	// Clip::beingRecordedFrom is still set when playback ends, so notes stop)
	bool shouldDoInstantSongSwap = currentPlaybackMode->endPlayback();

	// Do this after calling currentPlaybackMode->endPlayback(), cos for arrangement that has to get the current
	// tick, which needs to refer to which clock is active, which is stored in playbackState.
	playbackState = 0;

	cvEngine.playbackEnded(); // Call this *after* playbackState is set
	// [any] The UI tick clears the tick squares once it sees playback has stopped.
	deluge::base::notify::raise(deluge::base::notify::Dirty::PlaybackState);

	// Sometimes, ending playback will trigger an instant song swap
	if (shouldDoInstantSongSwap) {
		doSongSwap(); // Has to happen after setting playbackState = 0, above
	}

	// Or if not doing a song swap, some UI stuff to do
	else {
		// if we're exporting stems, just turn recording mode off
		// we don't want to stop active clip instances because we want to let tails ring out
		if (stemExport.processStarted) {
			recording = RecordingMode::OFF;
			deluge::base::notify::raise(deluge::base::notify::Dirty::ViewLeds);
		}
		else if (wasRecordingArrangement) {
			currentSong->endInstancesOfActiveClips(getActualArrangementRecordPos(), true);
			recording = RecordingMode::OFF;
			deluge::base::notify::raise(deluge::base::notify::Dirty::ViewLeds);
		}
		// PlaybackState was already raised unconditionally above; no need to raise it again here.
	}

	if (currentVisualCountForCountIn) {
		currentVisualCountForCountIn = 0;
		deluge::base::notify::raise(deluge::base::notify::Dirty::CountIn); // its popup comes down
	}

	setLedStates();
	end_automated_tempo(); // the arrangement's tempo automation stops with it

	// How long each playhead move held the render off, so far (ALPHA builds' debug output)
	deluge::playback::MaskedSpan::report();
}

void PlaybackHandler::getMIDIClockOutTicksToInternalTicksRatio(uint32_t* internalTicksPer,
                                                               uint32_t* midiClockOutTicksPer) {
	*internalTicksPer = 1; // 12 rather than 24 so we get twice as many ticks, because only every 2nd one is rising-edge
	*midiClockOutTicksPer = 1;

	int16_t magnitudeAdjustment = clock_.inside_world_tick_magnitude();

	if (magnitudeAdjustment >= 0) {
		*internalTicksPer <<= magnitudeAdjustment;
	}
	else {
		*midiClockOutTicksPer <<= -magnitudeAdjustment;
	}
}

uint32_t PlaybackHandler::getTimePerInternalTick() {
	if (isExternalClockActive()) {
		return timePerInternalTickMovingAverage; // lowpassedTimePerInternalTick
	}
	else {
		return currentSong->getTimePerTimerTickRounded();
	}
}

uint64_t PlaybackHandler::getTimePerInternalTickBig() {
	if (isExternalClockActive()) {
		return (uint64_t)timePerInternalTickMovingAverage << 32;
	}
	else {
		return clock_.samples_per_timer_tick_big;
	}
}

float PlaybackHandler::getTimePerInternalTickFloat() {
	if (isExternalClockActive()) {
		return timePerInternalTickMovingAverage;
	}
	else {
		return currentSong->getTimePerTimerTickFloat();
	}
}

void PlaybackHandler::scheduleNextTimerTick(uint32_t doubleSwingInterval) {

	nextTimerTickScheduled = lastTimerTickActioned + doubleSwingInterval;

	uint64_t timeTilNextBig =
	    clock_.samples_per_timer_tick_big
	    * (uint64_t)doubleSwingInterval; // To improve: this can overflow if tempo down around 0.001 BPM
	timeNextTimerTickBig = timeLastTimerTickBig + timeTilNextBig;
}

bool currentlyActioningTimerTick = false;

void PlaybackHandler::actionTimerTick() {

	currentlyActioningTimerTick = true;

	// Do this timer tick
	lastTimerTickActioned = nextTimerTickScheduled;
	timeLastTimerTickBig = timeNextTimerTickBig;

	// Do any swung ticks up to and including now.
	// Warning - this could do a song swap and reset a bunch of stuff
	while (lastSwungTickActioned + swungTicksTilNextEvent < lastTimerTickActioned) {
		actionSwungTick();
	}
	// avoid infinite loop when swung ticks til next event is 0 (e.g. something wants to be rechecked next render)
	if (lastSwungTickActioned + swungTicksTilNextEvent == lastTimerTickActioned) {
		actionSwungTick();
	}

	actionTimerTickPart2();

	currentlyActioningTimerTick = false;
}

// 2nd part of timer tick action. We need to be able to call just this part if a song swap has occurred *not* at the
// same time as a timer tick
void PlaybackHandler::actionTimerTickPart2() {

	// Schedule next timer tick. Normal case is two swing intervals away.
	int32_t leftShift = 10 - deluge::plugin::index_of(clock_.swing_interval);
	leftShift = std::max(leftShift, 0_i32);
	uint32_t timeTilNextTimerTick = 3 << (leftShift); // That's doubleSwingInterval

	// But if count-in happening, limit it to one bar's length (or perhaps this should be one beat, to avoid slight
	// screwiness with very long swing intervals?)
	if (ticksLeftInCountIn) {
		uint32_t limit = currentSong->getBarLength();
		if (timeTilNextTimerTick > limit) {
			timeTilNextTimerTick = limit;
		}
	}

	scheduleNextTimerTick(timeTilNextTimerTick);

	// Schedule another swung tick
	scheduleSwungTickFromInternalClock();

	// If not in count-in...
	if (!ticksLeftInCountIn) {
		currentSong->resyncLFOs();
	}

	if (!stemExport.processStarted || (stemExport.processStarted && !stemExport.renderOffline)) {
		// Trigger clock output ticks
		if (cvEngine.isTriggerClockOutputEnabled()) {
			// Do any trigger clock output ticks up to and including now
			uint32_t internalTicksPer;
			uint32_t analogOutTicksPer;
			getAnalogOutTicksToInternalTicksRatio(&internalTicksPer, &analogOutTicksPer);
			uint64_t fractionLastTimerTick = lastTimerTickActioned * analogOutTicksPer;
			uint64_t fractionNextAnalogOutTick = (lastTriggerClockOutTickDone + 1) * internalTicksPer;

			// if we've fallen behind the timer ticks somehow then scheduling won't work properly so output
			// immediately otherwise set it to be done by the audio engine
			if (fractionNextAnalogOutTick < fractionLastTimerTick) {
				doTriggerClockOutTick();
				fractionNextAnalogOutTick += internalTicksPer;
			}
			// Schedule another trigger clock output tick
			scheduleTriggerClockOutTickParamsKnown(analogOutTicksPer, fractionLastTimerTick, fractionNextAnalogOutTick);
		}

		// MIDI clock output ticks
		if (currentlySendingMIDIOutputClocks()) {
			// Do any MIDI clock output ticks up to and including now
			uint32_t internalTicksPer;
			uint32_t midiClockOutTicksPer;
			getMIDIClockOutTicksToInternalTicksRatio(&internalTicksPer, &midiClockOutTicksPer);
			uint64_t fractionLastTimerTick = lastTimerTickActioned * midiClockOutTicksPer;

			uint64_t fractionNextMIDIClockOutTick = (lastMIDIClockOutTickDone + 1) * internalTicksPer;
			// if we've fallen behind the timer ticks somehow then scheduling won't work properly so output
			// immediately otherwise set it to be done by the audio engine
			if (fractionNextMIDIClockOutTick < fractionLastTimerTick) {
				doMIDIClockOutTick();
				fractionNextMIDIClockOutTick += midiClockOutTicksPer;
			}

			// Schedule another MIDI clock output tick
			scheduleMIDIClockOutTickParamsKnown(midiClockOutTicksPer, fractionLastTimerTick,
			                                    fractionNextMIDIClockOutTick);
		}
	}
}

void PlaybackHandler::doTriggerClockOutTick() {
	triggerClockOutTickScheduled = false;
	lastTriggerClockOutTickDone++;
	timeLastTriggerClockOutTickSent = AudioEngine::audioSampleTimer;
	if (skipAnalogClocks) {
		skipAnalogClocks--;
	}
	else {
		cvEngine.analogOutTick();
	}
}

// Check these are enabled before calling this!
void PlaybackHandler::scheduleTriggerClockOutTick() {

	if (isExternalClockActive()) {
		scheduleTriggerClockOutTickFromExternalClock();
		return;
	}

	uint32_t internalTicksPer;
	uint32_t analogOutTicksPer;
	getAnalogOutTicksToInternalTicksRatio(&internalTicksPer, &analogOutTicksPer);
	uint64_t fractionLastTimerTick = lastTimerTickActioned * analogOutTicksPer;
	uint64_t fractionNextAnalogOutTick = (lastTriggerClockOutTickDone + 1) * internalTicksPer;

	scheduleTriggerClockOutTickParamsKnown(analogOutTicksPer, fractionLastTimerTick, fractionNextAnalogOutTick);
}

void PlaybackHandler::scheduleTriggerClockOutTickParamsKnown(uint32_t analogOutTicksPer, uint64_t fractionLastTimerTick,
                                                             uint64_t fractionNextAnalogOutTick) {
	if (fractionNextAnalogOutTick < nextTimerTickScheduled * analogOutTicksPer) {
		triggerClockOutTickScheduled = true;
		timeNextTriggerClockOutTick =
		    (timeLastTimerTickBig
		     + ((uint64_t)((fractionNextAnalogOutTick - fractionLastTimerTick) * clock_.samples_per_timer_tick_big))
		           / analogOutTicksPer)
		    >> 32;
	}
}

void PlaybackHandler::scheduleTriggerClockOutTickFromExternalClock() {
	uint32_t internalTicksPer;
	uint32_t analogOutTicksPer;
	getAnalogOutTicksToInternalTicksRatio(&internalTicksPer, &analogOutTicksPer);

	uint32_t inputTicksPer;
	uint32_t internalTicksPerInput;
	getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPerInput);

	auto result = computeExternalClockSchedule(lastTriggerClockOutTickDone, lastInputTickReceived, internalTicksPer,
	                                           analogOutTicksPer, inputTicksPer, internalTicksPerInput,
	                                           timePerInputTickMovingAverage, timeLastInputTicks[0]);

	// Burst guard (issue #3587), mirroring scheduleMIDIClockOutTickFromExternalClock(). After a blocking song
	// load/save, buffered input clocks are drained in a tight loop and would each emit an output tick immediately,
	// bursting the analog clock and desyncing followers. If we'd emit sooner than is physically possible at the
	// current tempo, we're draining a backlog: skip the emit and realign instead, collapsing it to a single tick.
	bool wouldEmit =
	    (result.action == ClockScheduleAction::EmitAndSchedule || result.action == ClockScheduleAction::EmitAndResync);
	if (wouldEmit && timePerInputTickMovingAverage != 0) {
		// Real time we'd expect between successive analog out ticks at the current tempo.
		uint64_t timePerAnalogOutTick = (uint64_t)timePerInputTickMovingAverage * internalTicksPer * inputTicksPer
		                                / ((uint64_t)analogOutTicksPer * internalTicksPerInput);
		uint32_t timeSinceLastSent = AudioEngine::audioSampleTimer - timeLastTriggerClockOutTickSent;
		if (timeSinceLastSent < (timePerAnalogOutTick >> 1)) {
			resyncAnalogOutTicksToInternalTicks();
			return;
		}
	}

	switch (result.action) {
	case ClockScheduleAction::EmitAndResync:
		doTriggerClockOutTick();
		resyncAnalogOutTicksToInternalTicks();
		return;
	case ClockScheduleAction::EmitAndSchedule:
		doTriggerClockOutTick();
		[[fallthrough]];
	case ClockScheduleAction::Schedule:
		triggerClockOutTickScheduled = true;
		timeNextTriggerClockOutTick = result.scheduledTime;
		break;
	case ClockScheduleAction::None:
		break;
	}
}

// Check these are enabled before calling this!
void PlaybackHandler::scheduleMIDIClockOutTick() {

	if (isExternalClockActive()) {
		scheduleMIDIClockOutTickFromExternalClock();
		return;
	}

	uint32_t internalTicksPer;
	uint32_t midiClockOutTicksPer;
	getMIDIClockOutTicksToInternalTicksRatio(&internalTicksPer, &midiClockOutTicksPer);
	uint64_t fractionLastTimerTick = lastTimerTickActioned * midiClockOutTicksPer;
	uint64_t fractionNextMIDIClockOutTick = (lastMIDIClockOutTickDone + 1) * internalTicksPer;

	scheduleMIDIClockOutTickParamsKnown(midiClockOutTicksPer, fractionLastTimerTick, fractionNextMIDIClockOutTick);
}

void PlaybackHandler::scheduleMIDIClockOutTickParamsKnown(uint32_t midiClockOutTicksPer, uint64_t fractionLastTimerTick,
                                                          uint64_t fractionNextMIDIClockOutTick) {
	if (fractionNextMIDIClockOutTick < nextTimerTickScheduled * midiClockOutTicksPer) {
		midiClockOutTickScheduled = true;
		timeNextMIDIClockOutTick =
		    (timeLastTimerTickBig
		     + ((uint64_t)((fractionNextMIDIClockOutTick - fractionLastTimerTick) * clock_.samples_per_timer_tick_big))
		           / midiClockOutTicksPer)
		    >> 32;
	}
}

void PlaybackHandler::scheduleMIDIClockOutTickFromExternalClock() {
	uint32_t internalTicksPer;
	uint32_t midiClockOutTicksPer;
	getMIDIClockOutTicksToInternalTicksRatio(&internalTicksPer, &midiClockOutTicksPer);

	uint32_t inputTicksPer;
	uint32_t internalTicksPerInput;
	getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPerInput);

	auto result = computeExternalClockSchedule(lastMIDIClockOutTickDone, lastInputTickReceived, internalTicksPer,
	                                           midiClockOutTicksPer, inputTicksPer, internalTicksPerInput,
	                                           timePerInputTickMovingAverage, timeLastInputTicks[0]);

	// Burst guard (issue #3587). A blocking operation such as a song load or save stalls MIDI servicing, so incoming
	// clocks pile up in the input buffer and are then drained in a tight loop, each one wanting to emit an output
	// clock immediately. The emit-one-then-resync logic in computeExternalClockSchedule() can't catch this because
	// each backlog tick only puts us one tick behind. The result is a burst of clocks at a single instant that stalls
	// or desyncs followers. So if we'd emit a clock sooner than is physically possible at the current tempo, we know
	// we're draining a backlog: skip the emit and just realign the output counter, collapsing the backlog to a single
	// clock instead of a burst.
	bool wouldEmit =
	    (result.action == ClockScheduleAction::EmitAndSchedule || result.action == ClockScheduleAction::EmitAndResync);
	if (wouldEmit && timePerInputTickMovingAverage != 0) {
		// Real time we'd expect between successive output clocks at the current tempo.
		uint64_t timePerMIDIOutTick = (uint64_t)timePerInputTickMovingAverage * internalTicksPer * inputTicksPer
		                              / ((uint64_t)midiClockOutTicksPer * internalTicksPerInput);
		uint32_t timeSinceLastSent = AudioEngine::audioSampleTimer - timeLastMIDIClockOutTickSent;
		if (timeSinceLastSent < (timePerMIDIOutTick >> 1)) {
			resyncMIDIClockOutTicksToInternalTicks();
			return;
		}
	}

	switch (result.action) {
	case ClockScheduleAction::EmitAndResync:
		doMIDIClockOutTick();
		resyncMIDIClockOutTicksToInternalTicks();
		return;
	case ClockScheduleAction::EmitAndSchedule:
		doMIDIClockOutTick();
		[[fallthrough]];
	case ClockScheduleAction::Schedule:
		midiClockOutTickScheduled = true;
		timeNextMIDIClockOutTick = result.scheduledTime;
		break;
	case ClockScheduleAction::None:
		break;
	}
}

void PlaybackHandler::doMIDIClockOutTick() {
	// The clock is queued with its own due time (see AudioEngine's setOutputStampAtWindowOffset()), behind any MIDI
	// already waiting, so it neither goes out early with that MIDI nor has to wait for it to be flushed first
	midiClockOutTickScheduled = false;
	lastMIDIClockOutTickDone++;
	timeLastMIDIClockOutTickSent = AudioEngine::audioSampleTimer;
	if (skipMidiClocks) {
		skipMidiClocks--;
	}
	else {
		midiEngine.sendClock(this, true);
	}
}

void PlaybackHandler::actionSwungTick() {

	currentlyActioningSwungTickOrResettingPlayPos = true;

	swungTickScheduled = false;
	firstSwungTickPending = false;

	lastSwungTickActioned += swungTicksTilNextEvent;

	int32_t swungTickIncrement; // Set it up up here so a goto, below, works

	bool swappedSong;

	// If count-in still happening...
	if (ticksLeftInCountIn) {

		ticksLeftInCountIn -= swungTicksTilNextEvent;

		// If count-in finished right now...
		if (!ticksLeftInCountIn) {

			// Very crudely reset a bunch of stuff to 0
			nextTimerTickScheduled -= lastTimerTickActioned;
			lastTimerTickActioned = 0;
			lastSwungTickActioned = 0;
			swungTicksTilNextEvent = 0;

			lastTriggerClockOutTickDone = -1;
			lastMIDIClockOutTickDone = -1;

			// May not call audio routine during this, cos that'd try doing ticks before everything's set up
			currentPlaybackMode->resetPlayPos(
			    posToNextContinuePlaybackFrom); // Have to do this after calling AudioEngine::routine()

			// Perhaps we'd like to send a MIDI "start" message, cos we didn't before
			cvEngine.playbackBegun();

			if (currentlySendingMIDIOutputClocks()) {
				if (posToNextContinuePlaybackFrom) {
					midiEngine.sendContinue(this); // Position pointer was already sent when "play" pressed
				}
				else {
					midiEngine.sendStart(this);
				}
			}

			// [audio] The count back at 0 takes down its popup.
			currentVisualCountForCountIn = 0;
			deluge::base::notify::raise(deluge::base::notify::Dirty::PlaybackState);
			deluge::base::notify::raise(deluge::base::notify::Dirty::CountIn);

			// And then yeah, just keep going below
		}

		// Or if there was still more count-in left...
		else {

			int32_t newVisualCount = (uint32_t)(ticksLeftInCountIn - 1) / currentSong->getQuarterNoteLength() + 1;

			// [audio] No formatting here -- just the fact, once a beat: the global controls show the digit. It
			// is a service's fact, so no surface is redrawn for it.
			if (newVisualCount != currentVisualCountForCountIn) {
				currentVisualCountForCountIn = newVisualCount;
				deluge::base::notify::raise(deluge::base::notify::Dirty::CountIn);
			}
			swungTicksTilNextEvent = 2147483647;
			goto doMetronome;
		}
	}

	// This may possibly swap song, and / or even change currentPlaybackMode.
	// The latter is why we do still have to have this as a separate function.
	swappedSong = currentPlaybackMode->considerLaunchEvent(swungTicksTilNextEvent);

	swungTickIncrement = swungTicksTilNextEvent; // This might have got reset to 0 if there was a song swap
	swungTicksTilNextEvent = 2147483647;

	if (isEitherClockActive()) { // Occasionally, considerLaunchEvent() will stop playback
		currentPlaybackMode->doTickForward(swungTickIncrement);

		if (isEitherClockActive()) { // Occasionally, doTickForward() will stop playback

			// If we swapped song on just a swung tick that wasn't concurrent with a timer tick (unusual), we need
			// to go do some stuff that would normally happen as part of the timer tick
			if (swappedSong && isInternalClockActive() && !currentlyActioningTimerTick) {
				actionTimerTickPart2();
			}

			// If metronome on, make sure we stop on the right tick for that...
			if (metronomeOn) {
doMetronome:
				uint64_t currentMetronomeTick = lastSwungTickActioned;
				if (!ticksLeftInCountIn) {
					currentMetronomeTick += metronomeOffset;
				}

				uint32_t swungTicksPerQuarterNote = currentSong->getQuarterNoteLength();

				if ((currentMetronomeTick % swungTicksPerQuarterNote) == 0) {
					uint32_t phaseIncrement =
					    ((currentMetronomeTick % (swungTicksPerQuarterNote << 2)) == 0) ? 128411753 : 50960238;
					AudioEngine::metronome.trigger(phaseIncrement);
				}

				int32_t ticksIntoCurrentBeep = currentMetronomeTick % swungTicksPerQuarterNote;
				int32_t swungTicksTilNextMetronomeEvent =
				    swungTicksPerQuarterNote - ticksIntoCurrentBeep; // Ticks til next beep
				swungTicksTilNextEvent = std::min(swungTicksTilNextEvent, swungTicksTilNextMetronomeEvent);
			}
		}
	}

	currentlyActioningSwungTickOrResettingPlayPos = false;
}

void PlaybackHandler::scheduleSwungTick() {
	if (isInternalClockActive()) {
		scheduleSwungTickFromInternalClock();
	}
	else {
		scheduleSwungTickFromExternalClock();
	}
}

// This may be called when there already is one scheduled, to reschedule it, if the tempo has changed
void PlaybackHandler::scheduleSwungTickFromInternalClock() {

	// Tick-based MIDI/CV interpolation can produce a zero next-event interval via
	// ParamManagerForTimeline::processCurrentPos. That value can propagate into swungTicksTilNextEvent
	// during playback scheduling (see Clip::processCurrentPos). Clamp here so we always advance at least one swung
	// tick instead of re-actioning the current tick forever.
	if (swungTicksTilNextEvent < 1) {
		swungTicksTilNextEvent = 1; // Shouldn't ultimately be necessary, but...
	}

	int64_t nextSwungTick = lastSwungTickActioned + swungTicksTilNextEvent;

	if (nextSwungTick < nextTimerTickScheduled) {
		swungTickScheduled = true;
		uint32_t swungTicksIntoTimerBit = nextSwungTick - lastTimerTickActioned;

		if (currentSong->hasAnySwing()) {
			int32_t leftShift = 9 - deluge::plugin::index_of(clock_.swing_interval);
			leftShift = std::max(leftShift, 0_i32);
			uint32_t swingInterval = 3 << (leftShift);

			// Before swing mid-point
			if (swungTicksIntoTimerBit <= swingInterval) {
				uint64_t timeInBig = clock_.samples_per_timer_tick_big * swungTicksIntoTimerBit
				                     * (uint32_t)(50 + clock_.swing_amount) / 50;
				scheduledSwungTickTime = (uint64_t)(timeLastTimerTickBig + timeInBig) >> 32;
			}

			// After swing mid-point
			else {
				uint32_t swungTicksTilEnd = (swingInterval << 1) - swungTicksIntoTimerBit;
				uint64_t timeTilEndBig =
				    clock_.samples_per_timer_tick_big * swungTicksTilEnd * (uint32_t)(50 - clock_.swing_amount) / 50;
				scheduledSwungTickTime = (uint64_t)(timeNextTimerTickBig - timeTilEndBig) >> 32;
			}
		}
		else {
			scheduledSwungTickTime =
			    (timeLastTimerTickBig + swungTicksIntoTimerBit * clock_.samples_per_timer_tick_big) >> 32;
		}
	}
}

// This just uses the rounded timePerTimerTick. Should be adequate
int32_t PlaybackHandler::getNumSwungTicksInSinceLastTimerTick(uint32_t* timeRemainder) {

	// If first timer tick not actioned yet (currently the only function that calls this function already separately
	// deals with this though)...
	if (!nextTimerTickScheduled) {
		if (timeRemainder) {
			*timeRemainder = 0;
		}
		return 0;
	}

	uint32_t timePerTimerTick = currentSong->getTimePerTimerTickRounded();

	uint32_t timePassed = AudioEngine::audioSampleTimer - (uint32_t)(timeLastTimerTickBig >> 32);

	if (currentSong->hasAnySwing()) {

		if (timeRemainder) {
			*timeRemainder = 0; // To be improved
		}

		int32_t leftShift = 9 - deluge::plugin::index_of(clock_.swing_interval);
		leftShift = std::max(leftShift, 0_i32);
		uint32_t swingInterval = 3 << (leftShift);

		// First, see if we're in the first half still
		uint32_t timePassedFiddledWith = (uint32_t)(timePassed * 50) / (uint32_t)(50 + clock_.swing_amount);
		uint32_t ticksIn = timePassedFiddledWith / timePerTimerTick;
		if (ticksIn < swingInterval) {
			return ticksIn;
		}

		// Or if we're still here, it's in the second half
		uint32_t timeTilNextTimerTick = (uint32_t)(timeNextTimerTickBig >> 32) - AudioEngine::audioSampleTimer;
		uint32_t timeTilNextFiddledWith = (uint32_t)(timeTilNextTimerTick * 50) / (uint32_t)(50 - clock_.swing_amount);
		if (!timeTilNextFiddledWith) {
			return 1; // Otherwise we'd get a negative number when subtracting 1 below
		}
		int32_t ticksTilEnd = (uint32_t)(timeTilNextFiddledWith - 1) / (uint32_t)timePerTimerTick + 1; // Rounds up.
		return (swingInterval << 1) - ticksTilEnd;
	}

	else {
		int32_t numSwungTicks = timePassed / timePerTimerTick;
		if (timeRemainder) {
			*timeRemainder = timePassed - numSwungTicks * timePerTimerTick;
		}
		return numSwungTicks;
	}
}

int32_t PlaybackHandler::getNumSwungTicksInSinceLastActionedSwungTick(uint32_t* timeRemainder) {
	if (currentlyActioningSwungTickOrResettingPlayPos) {
		if (timeRemainder) {
			*timeRemainder = 0;
		}
		return 0; // This will save some time, even though it was already returning the correct result.
	}

	return getActualSwungTickCount(timeRemainder) - lastSwungTickActioned;
}

int64_t PlaybackHandler::getActualSwungTickCount(uint32_t* timeRemainder) {

	int64_t actualSwungTick;

	// Internal clock
	if (isInternalClockActive()) {

		// If first timer tick not actioned yet (not sure if we ever get called in this case, though)...
		if (!nextTimerTickScheduled) {
			if (timeRemainder) {
				*timeRemainder = 0;
			}
			return 0;
		}

		actualSwungTick = lastTimerTickActioned + getNumSwungTicksInSinceLastTimerTick(timeRemainder);
	}

	// External clock
	else {

		if (timeRemainder) {
			*timeRemainder = 0; // TODO: fix this!
		}

		float currentInternalTick = getCurrentInternalTickFloatFollowingExternalClock();

		// No swing
		if (!currentSong->hasAnySwing()) {
			actualSwungTick = currentInternalTick;
		}

		// Yes swing
		else {

			int32_t leftShift = 9 - deluge::plugin::index_of(clock_.swing_interval);
			leftShift = std::max(leftShift, 0_i32);
			uint32_t swingInterval = 3 << (leftShift);
			uint32_t doubleSwingInterval = swingInterval << 1;

			uint64_t startOfSwingBlock = (uint64_t)currentInternalTick / doubleSwingInterval * doubleSwingInterval;
			float posWithinSwingBlock = currentInternalTick - startOfSwingBlock;

			// First, see if we're in the first half still
			float swungTicksIn = (uint32_t)(posWithinSwingBlock * 50) / (uint32_t)(50 + clock_.swing_amount);
			if (swungTicksIn < swingInterval) {
				actualSwungTick = startOfSwingBlock + swungTicksIn;
			}

			// Or, if we're in the second half
			else {
				float posTilEndOfSwingBlock = (float)doubleSwingInterval - posWithinSwingBlock;
				float swungTicksTilEnd = (uint32_t)(posTilEndOfSwingBlock * 50) / (uint32_t)(50 - clock_.swing_amount);
				actualSwungTick = startOfSwingBlock + doubleSwingInterval - (swungTicksTilEnd + 1); // Round that bit up
			}
		}
	}

	// Make sure the result isn't outside of its possible range

	if (actualSwungTick < lastSwungTickActioned) {
		actualSwungTick = lastSwungTickActioned;
		if (timeRemainder) {
			*timeRemainder = 0;
		}
	}

	else {
		int64_t nextSwungTickToAction = lastSwungTickActioned + swungTicksTilNextEvent;
		if (nextSwungTickToAction // Checking for special case when nextSwungTickToAction == 0, when playback first
		                          // starts. Unchecked, that would sometimes lead to us returning -1 when following
		                          // external clock.
		    && actualSwungTick >= nextSwungTickToAction) {
			actualSwungTick = nextSwungTickToAction - 1;
			if (timeRemainder) {
				*timeRemainder = getTimePerInternalTick() - 1; // A bit cheesy...
			}
		}
	}

	return actualSwungTick;
}

int64_t PlaybackHandler::getCurrentInternalTickCount(uint32_t* timeRemainder) {

	uint32_t timePerTimerTick = currentSong->getTimePerTimerTickRounded();

	int64_t internalTickCount;

	// Internal clock
	if (isInternalClockActive()) {

		// If no timer ticks have occurred yet, the answer is a resounding zero, and we have to have this as a
		// special case because timeLastTimerTickBig won't have been set yet. This will happen all the time during
		// playback setup, e.g. in AudioClip::resumePlayback()
		if (!nextTimerTickScheduled) {
			if (timeRemainder) {
				*timeRemainder = 0;
			}
			internalTickCount = 0;
		}

		// Or, the normal case - calculate the answer
		else {
			uint32_t timeSinceLastTimerTick = AudioEngine::audioSampleTimer - (uint32_t)(timeLastTimerTickBig >> 32);
			int32_t ticksSinceLastTimerTick = timeSinceLastTimerTick / timePerTimerTick;
			if (timeRemainder) {
				*timeRemainder = timeSinceLastTimerTick - (ticksSinceLastTimerTick * timePerTimerTick);
			}
			internalTickCount = lastTimerTickActioned + ticksSinceLastTimerTick;

			// Safety against rounding errors - make sure we don't give an internal tick count that's less than a
			// swung tick we already actioned. I've seen this happen (or at least become apparent) when at 6144
			// resolution with very shortened audio clip.
			if (internalTickCount < lastSwungTickActioned) {
				internalTickCount = lastSwungTickActioned;
			}
		}
	}

	// External clock
	else {

		if (timeRemainder) {
			*timeRemainder = 0; // TODO: fix this!
		}

		internalTickCount = getCurrentInternalTickFloatFollowingExternalClock();
	}

#if ALPHA_OR_BETA_VERSION
	deluge::contract::check(internalTickCount >= 0, "E429"_f);
#endif

	return internalTickCount;
}

float PlaybackHandler::getCurrentInternalTickFloatFollowingExternalClock() {

	// If we've only actually received one (or none - is that possible?) input tick...
	if (lastInputTickReceived <= 0) {
		// We're before it, which won't make sense to the caller, so just say we're at 0
		return 0;
	}

	int32_t t = 0;

	int32_t timeSinceLastInputTick = AudioEngine::audioSampleTimer - timeLastInputTicks[t];

	float currentInputTick;

	// If that input tick hasn't "happened" yet and is currently just scheduled to happen soon, then the current
	// internal tick is before it
	if (timeSinceLastInputTick < 0) {

goAgain:
		int32_t timeSincePreviousInputTick = AudioEngine::audioSampleTimer - timeLastInputTicks[t + 1];

		// If the previous one also hasn't happened yet, look a further one back
		if (timeSincePreviousInputTick < 0) {
			timeSinceLastInputTick = timeSincePreviousInputTick;
			t++;
			if (t >= lastInputTickReceived) {
				return 0; // If all the input ticks received so far have not yet "happened"
			}
			// If we just didn't remember that far back - should never really happen
			if (t >= kNumInputTicksForMovingAverage - 1) {
				// Gonna be inexact, sorry!
				currentInputTick = lastInputTickReceived - kNumInputTicksForMovingAverage;
				goto gotCurrentInputTick;
			}
			goto goAgain;
		}

		// Just see how far apart the last two received input ticks were (even though we haven't actually actioned
		// the most recent one yet)
		int32_t timeBetweenInputTicks = timeLastInputTicks[t] - timeLastInputTicks[t + 1];

		// Should now be impossible for them to be at the same time, since we should be looking at one in the future
		// and one not
		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::check(timeBetweenInputTicks > 0, "E337"_f);
		}

		currentInputTick =
		    (float)timeSincePreviousInputTick / (uint32_t)timeBetweenInputTicks + lastInputTickReceived - t - 1;
	}

	// Or if it has happened...
	else {
		// Zero until the first input tick sets the moving average; clamped so the division below stays finite.
		const uint32_t timePerInputTick = std::max<uint32_t>(timePerInputTickMovingAverage, 1);
		if (timeSinceLastInputTick >= timePerInputTick) {
			timeSinceLastInputTick = timePerInputTick - 1;
		}
		currentInputTick = (float)timeSinceLastInputTick / timePerInputTick + lastInputTickReceived;
	}

gotCurrentInputTick:
	uint32_t internalTicksPer;
	uint32_t inputTicksPer;
	getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPer);

	float currentInternalTick = currentInputTick / inputTicksPer * internalTicksPer;

	return currentInternalTick;
}

int32_t PlaybackHandler::getInternalTickTime(int64_t internalTickCount) {

	// Internal clock
	if (isInternalClockActive()) {

		// If first timer tick hasn't even occurred yet, various values will not yet be valid. The time of the first
		// tick will not even have been decided. So, use audioDriver.audioSampleTimer in its place, since that is
		// what our returned value will be compared to.
		if (!nextTimerTickScheduled) {
			return AudioEngine::audioSampleTimer
			       + (((int64_t)clock_.samples_per_timer_tick_big * internalTickCount) >> 32);
		}

		int32_t numTicksAfterLastTimerTick = internalTickCount - lastTimerTickActioned; // Could be negative
		return (int64_t)(timeLastTimerTickBig + (int64_t)clock_.samples_per_timer_tick_big * numTicksAfterLastTimerTick)
		       >> 32;
	}

	// External clock
	else {
		uint32_t internalTicksPer;
		uint32_t inputTicksPer;
		getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPer);

		float inputTickCount = (float)(internalTickCount * inputTicksPer) / internalTicksPer;

		return (int32_t)timeLastInputTicks[0]
		       + (int32_t)((inputTickCount - lastInputTickReceived) * (int32_t)timePerInputTickMovingAverage);
	}
}

// Caller must remove OLED working animation.
void PlaybackHandler::doSongSwap(bool preservePlayPosition) {

	if (currentSong) {

		// If playing...
		if (isEitherClockActive()) {

			// If we're preserving the tempo (either cos we chose to or because we're following external clock)
			if (isExternalClockActive() || songSwapShouldPreserveTempo) {
				// The incoming song's settings take the tempo playing now, as its load would: it is not yet
				// current, and no history holds it. The two songs might have different magnitudes, so the
				// difference is applied to the tick length before it is copied or compared.
				const deluge::project::DefaultWriteScope swap_scope{deluge::project::LaneWrite::Load};
				const deluge::project::SongSettings& incoming = preLoadedSong->settings();
				int32_t clock_scale = incoming.clock_scale;
				uint64_t playing = clock_.samples_per_timer_tick_big;
				const int32_t magnitudeDifference = clock_scale - clock_.inside_world_tick_magnitude();
				if (magnitudeDifference >= 0) {
					playing >>= magnitudeDifference;
				}
				else {
					playing <<= (0 - magnitudeDifference);
				}

				// If tempo magnitude matching, we now need to look at how similar the (potentially modified)
				// tick lengths are, and shift magnitudes if they're really different
				if (tempoMagnitudeMatchingEnabled) {
					while (incoming.samples_per_timer_tick_big > playing * 1.414) {
						playing <<= 1;
						clock_scale--;
					}
					while (incoming.samples_per_timer_tick_big < playing * 0.707) {
						playing >>= 1;
						clock_scale++;
					}
				}

				auto written = preLoadedSong->project.settings.write();
				written->clock_scale = clock_scale;
				written->samples_per_timer_tick_big = playing;
			}

			// Any MIDI or gate notes wouldn't be stopped by our killAllVoices() call below
			currentSong->stopAllMIDIAndGateNotesPlaying();
		}
	}

	// Swap stuff over
	AudioEngine::killAllVoices(true);
	Song* const outgoing = currentSong;
	deluge::bridge::discardPendingMappingOps(); // the table writes the render held were for the song going
	{
		AudioExcludedSection section; // the render's song and its snapshot change together
		currentSong = preLoadedSong;
		deluge::model::promote_incoming(*currentSong);
		adopt_clock(*currentSong);
	}
	MIDIDeviceManager::forgetHeldNotes(); // the notes the cables hold were the outgoing song's
	// The index and the takeover states are the current song's. A swap may run on the song's tick, so the app loop
	// acts on it.
	deluge::markSongChanged();
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	preLoadedSong = nullptr;
	preLoadedSongIsComplete.store(false, std::memory_order_release);

	currentSong->sendAllMIDIPGMs();
	AudioEngine::getReverbParamsFromSong(currentSong);

	// Some more "if we're playing" stuff - this needs to happen after currentSong is swapped over, because
	// resyncInternalTicksToInputTicks() references it
	if (isEitherClockActive()) {
		// The incoming song's clock position, its LFOs and (beginning in the arranger) its arrangement are set in
		// steps: no tick runs until they all are.
		const bool wasHeld = holdTicks();

		// If beginning in arranger, not allowed to preserve play position (the caller never actually tries to do
		// this anyway)
		if (currentSong->persistentView.lastClipInstanceEnteredStartPos != -1) {
			preservePlayPosition = false;
		}

		// If we are (still) preserving position, do that
		if (preservePlayPosition) {
			resyncInternalTicksToInputTicks(currentSong);
		}

		// Otherwise, reset play position
		else {
			deluge::playback::MoveSection section{"PlaybackHandler::doSongSwap ticks"};
			lastTimerTickActioned = 0;
			lastInputTickReceived = 0;
			lastSwungTickActioned = 0;

			lastTriggerClockOutTickDone = -1;
			lastMIDIClockOutTickDone = -1;

			// Set it so the tick which we're gonna do right now, at the start of the new song, has 0 increment
			swungTicksTilNextEvent = 0;
		}

		{
			// A live song swap bypasses setupPlayback(). Reset the incoming song's
			// synced LFO state after establishing its clock position, before starting clips.
			deluge::playback::MoveSection section{"PlaybackHandler::doSongSwap LFOs"};
			currentSong->resyncLFOs(true);
		}

		// And now, if switching to arranger (in which case, remember, we definitely didn't preserve play position),
		// do that
		if (currentSong->persistentView.lastClipInstanceEnteredStartPos != -1) {
			{
				deluge::playback::MoveSection section{"PlaybackHandler::doSongSwap arranger"};
				deluge::playback::notePositionWrite();
				currentPlaybackMode = &arrangement;
				arrangement.setupPlayback();
			}
			arrangement.resetPlayPos(currentSong->persistentView.lastClipInstanceEnteredStartPos);
		}
		resumeTicks(wasHeld);

		// Or if we weren't switching to the arranger, the equivalent of that would get called from
		// Session::considerLaunchEvent()
	}

	AudioEngine::bypassCulling = true;

	// What the swap changes that only the interaction tier writes -- the knobs, MIDI follow's stored clips, the load's
	// mode and animation: done at once on the interaction tier, asked for on the render (an armed launch).
	deluge::playback::songSwappedOut(outgoing);
}

void PlaybackHandler::analogClockRisingEdge(uint32_t time) {

	// If not already playing, start now, if set to auto-start. But not if the settings haven't yet been read
	if (!playbackState) {
		if (analogClockInputAutoStart && FlashStorage::settingsBeenRead) {
			usingAnalogClockInput = true;
			setupPlaybackUsingExternalClock(false);
		}
	}

	if (playbackState) {
		inputTick(true, time);
	}

	timeLastAnalogClockInputRisingEdge = AudioEngine::audioSampleTimer;
}

void PlaybackHandler::setupPlaybackUsingExternalClock(bool switchingFromInternalClock, bool fromContinueCommand) {
	if (!currentSong) {
		return;
	}

	ticksLeftInCountIn = 0;

	numInputTicksToSkip = 0;

	if (switchingFromInternalClock) {

		uint32_t internalTicksPer;
		uint32_t inputTicksPer;
		getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPer);

		lastInputTickReceived = round((uint64_t)getCurrentInternalTickCount() * inputTicksPer / internalTicksPer) - 1;

		playbackState &= ~PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	}
	else {
		lastInputTickReceived = -1;
	}

	// internalTickScheduled = false;

	tempoMagnitudeMatchingActiveNow = (!switchingFromInternalClock && !fromContinueCommand
	                                   && tempoMagnitudeMatchingEnabled && !usingAnalogClockInput);
	if (tempoMagnitudeMatchingActiveNow) {
		clock_.match_adjustment = 0; // a match starts from the clock scale as set
		publish_match();
	}
	// Tempo magnitude matching just wouldn't really make sense if playing from a "continue" command, because each
	// time we realise the tempo is actually double or half, that'd mean we'd have to re-interpret the
	// start-position at the new magnitude, so completely jump the play-cursor to a different place, whose first
	// beat we already missed hearing. Also, Logic, and for that matter the Deluge itself, when outputting a
	// "continue", will output several "clock" messages simultaneously to achieve a finer resolution start position,
	// and when hearing these, well, this looks like infinite tempo.

	numInputTickTimesCounted = 0;

	stickyCurrentTimePerInternalTickInverse = veryCurrentTimePerInternalTickInverse =
	    clock_.inverse_samples_per_timer_tick; // Sets defaults
	timePerInternalTickMovingAverage = lowpassedTimePerInternalTick = stickyTimePerInternalTick =
	    currentSong->getTimePerTimerTickRounded();

	slowpassedTimePerInternalTick = stickyTimePerInternalTick << slowpassedTimePerInternalTickSlowness;

	// Imagine the user had just hit the play button - how fast would we expect to see internal ticks happening?
	uint64_t targetedTimePerInternalTick = stickyTimePerInternalTick;

	// Convert this to input tick time - and that's how often we're expecting to see input ticks.
	uint32_t internalTicksPer;
	uint32_t inputTicksPer;
	getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPer);
	targetedTimePerInputTick = targetedTimePerInternalTick * internalTicksPer / inputTicksPer;

	// If we don't yet know the time per input tick, go with the estimation we just made
	if (timePerInputTickMovingAverage == 0) {
		timePerInputTickMovingAverage = targetedTimePerInputTick;
	}

	int32_t newPlaybackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_EXTERNAL_ACTIVE;

	if (!switchingFromInternalClock) {
		bool shouldShiftAccordingToClipInstance = (!fromContinueCommand && posToNextContinuePlaybackFrom == 0);
		decideOnCurrentPlaybackMode();
		setupPlayback(newPlaybackState, posToNextContinuePlaybackFrom, shouldShiftAccordingToClipInstance);
		posToNextContinuePlaybackFrom = 0;
		deluge::playback::injectRenderAt(deluge::playback::InjectAt::StartBeforeClock);
		releaseTicks();
	}
	else {
		deluge::playback::notePositionWrite();
		playbackState = newPlaybackState;
		setLedStates();
	}
}

void PlaybackHandler::positionPointerReceived(uint16_t position) {
	playback_log::debug("position"_f);
	uint32_t pos = static_cast<uint32_t>(position) * 6;

	if (clock_.inside_world_tick_magnitude() >= 0) {
		pos <<= clock_.inside_world_tick_magnitude();
	}
	else {
		pos >>= (0 - clock_.inside_world_tick_magnitude());
	}

	// If following external clock right now, jump to the position (actually 1 tick before the position, so the next
	// "clock" message will play that pos)
	if (isExternalClockActive()) {

		// But, to get around a weird "bug" with Ableton and my Mbox, don't do this if pos is 0 and we've only done
		// the first input tick
		if (pos == 0 && lastInputTickReceived == 0) {
			return;
		}

		// No tick between the clips' moves and what follows them (linear recording from pos 0)
		const bool wasHeld = holdTicks();
		currentPlaybackMode->resetPlayPos((int32_t)pos);
		resumeTicks(wasHeld);
	}

	// Otherwise, even if playing to internal clock, just store the position, to use if we receive a "continue"
	// message
	else {
		posToNextContinuePlaybackFrom = pos;
	}
}

void PlaybackHandler::startMessageReceived() {
	if (ignoringMidiClockInput || !midiInClockEnabled) {
		return;
	}
	playback_log::debug("start"_f);
	// If we already are playing
	if (playbackState) {

		// If we received this message only just after having started playback ourself, assume we're getting our
		// output echoed back to us, and just ignore it
		if (startIgnoringMidiClockInputIfNecessary()) {
			return;
		}

		// Otherwise, end our internal playback so we can start playing following an external clock.
		endPlayback();
	}

	usingAnalogClockInput = false;
	posToNextContinuePlaybackFrom = 0; // Start from pos 0
	setupPlaybackUsingExternalClock(false);
}

bool PlaybackHandler::startIgnoringMidiClockInputIfNecessary() {

	if (isInternalClockActive()
	    && (int32_t)(AudioEngine::audioSampleTimer - timeLastMIDIStartOrContinueMessageSent) < 50 * 44) {
		playback_log::debug("ignoring midi clock input"_f);
		ignoringMidiClockInput = true;
		return true;
	}

	else {
		return false;
	}
}

void PlaybackHandler::continueMessageReceived() {
	if (ignoringMidiClockInput || !midiInClockEnabled) {
		return;
	}

	playback_log::debug("continue"_f);
	// If we already are playing
	if (playbackState) {

		// If we received this message only just after having started playback ourself, assume we're getting our
		// output echoed back to us, and just ignore it
		if (startIgnoringMidiClockInputIfNecessary()) {
			return;
		}

		// If already following external clock, there's nothing to do: if we already received a song position
		// pointer, that will have already taken effect
		if (isExternalClockActive()) {
			return;
		}

		endPlayback();
	}

	usingAnalogClockInput = false;
	// posToNextContinuePlaybackFrom is left at whatever value it's at - playback will continue from there.
	setupPlaybackUsingExternalClock(false, true);
}

void PlaybackHandler::stopMessageReceived() {
	if (ignoringMidiClockInput || !midiInClockEnabled) {
		return;
	}
	if (isExternalClockActive()) {
		endPlayback();
	}
}

void PlaybackHandler::clockMessageReceived(uint32_t time) {
	if (ignoringMidiClockInput || !midiInClockEnabled) {
		return;
	}

	if (playbackState) {
		inputTick(false, time);
	}
}

void PlaybackHandler::scheduleSwungTickFromExternalClock() {
	// Tick-based MIDI/CV interpolation can produce a zero next-event interval via
	// ParamManagerForTimeline::processCurrentPos. That value can propagate into swungTicksTilNextEvent
	// during playback scheduling (see Clip::processCurrentPos). Clamp here so we always advance at least one swung
	// tick instead of re-actioning the current tick forever. But at the start of playback, tick 0 hasn't been actioned
	// yet and a 0 here is what schedules it - clamping then would skip everything on the first tick.
	if (swungTicksTilNextEvent < 1 && !firstSwungTickPending) {
		swungTicksTilNextEvent = 1;
	}

	uint64_t nextSwungTick = lastSwungTickActioned + swungTicksTilNextEvent;
	uint64_t internalTickPositionForNextSwungTickTimes50;
	if (!currentSong->hasAnySwing()) {
		internalTickPositionForNextSwungTickTimes50 = nextSwungTick * 50;
	}
	else {

		int32_t leftShift = 10 - deluge::plugin::index_of(clock_.swing_interval);
		leftShift = std::max(leftShift, 0_i32);
		uint32_t doubleSwingInterval = 3 << (leftShift);

		uint32_t swungTickWithinInterval = nextSwungTick % doubleSwingInterval;
		uint64_t startOfSwingInterval = nextSwungTick - swungTickWithinInterval;

		uint32_t internalTickWithinIntervalTimes50;

		// If in first half of interval
		if (swungTickWithinInterval <= (doubleSwingInterval >> 1)) {
			internalTickWithinIntervalTimes50 = swungTickWithinInterval * (50 + clock_.swing_amount);
		}

		// Or if in second half of interval
		else {
			int32_t ticksTilEnd = doubleSwingInterval - swungTickWithinInterval;
			internalTickWithinIntervalTimes50 = doubleSwingInterval * 50 - ticksTilEnd * (50 - clock_.swing_amount);
		}

		internalTickPositionForNextSwungTickTimes50 = internalTickWithinIntervalTimes50 + (startOfSwingInterval * 50);
	}

	uint32_t internalTicksPer;
	uint32_t inputTicksPer;
	getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPer);

	int64_t inputTickPositionForNextSwungTickTimes50TimesInternalTicksPer =
	    internalTickPositionForNextSwungTickTimes50 * inputTicksPer;

	int64_t lastInputTickReceivedTimes50 = lastInputTickReceived * 50;

	// If this next swung tick is gonna happen before we're going to receive the *next* input tick
	// (possibly right on this current input tick that we've just received but haven't actually processed yet)...
	if (inputTickPositionForNextSwungTickTimes50TimesInternalTicksPer
	    < (lastInputTickReceivedTimes50 + 50) * internalTicksPer) {
		swungTickScheduled = true;
		uint64_t inputTickFractionTimes50TimesInternalTicksPer =
		    inputTickPositionForNextSwungTickTimes50TimesInternalTicksPer
		    - (lastInputTickReceivedTimes50 * internalTicksPer);
		// TODO: if we're scheduling a swung tick which corresponds to a couple of input ticks back in time, which
		// could happen if they haven't actually "happened" yet and only been "received", I feel like the current
		// method would be quite inexact and we should be looking at timeLastInputTicks[some_higher_number]. Though
		// would that do less smoothing out of jitter?

		// Another important note here: inputTickFractionTimes50TimesInternalTicksPer may be negative because the
		// scheduled swung tick might be further back in time than the scheduled time of the most recently received
		// input tick - I think particularly for very high resolution songs? This is fine, and even if we end up
		// with a time which has already passed, the swung tick will still get actioned on the next audio routine
		// call. The key point is just that the below calculation must correctly deal with negative numbers.
		scheduledSwungTickTime =
		    timeLastInputTicks[0]
		    + (int64_t)(inputTickFractionTimes50TimesInternalTicksPer * timePerInputTickMovingAverage)
		          / (int32_t)(internalTicksPer * 50);
	}
}

void PlaybackHandler::inputTick(bool fromTriggerClock, uint32_t time) {

	if (numInputTicksToSkip > 0) {
		numInputTicksToSkip--;
		return;
	}

	// If we were using the internal clock, we want to start again using the external clock, kinda
	if (isInternalClockActive()) {

		// If we're in our count-in, that's incompatible with following external clock, so we'll just have to ignore
		// the incoming clock for now. This has the slightly weird effect that after the count-in is over, we'll
		// switch to following external clock, so tempo might abruptly change. But that's probably better than just
		// permanently ignoring incoming clock, which could create more unclearness.
		if (ticksLeftInCountIn) {
			return;
		}
		usingAnalogClockInput = fromTriggerClock;
		setupPlaybackUsingExternalClock(true);
	}

	// The offset counts from the sample the next render starts with, so it and the sample timer must be read between
	// the same two renders: the render preempts this tier, so read the timer again and retry if one ran in between.
	std::atomic_ref<uint32_t> sampleTimer(AudioEngine::audioSampleTimer);
	uint32_t timerAtRead;
	uint32_t timeTilInputTick;
	do {
		timerAtRead = sampleTimer.load(std::memory_order_relaxed);
		timeTilInputTick = (time != 0) ? deluge_audio_stamp_to_render_offset(time) : 0;
	} while (sampleTimer.load(std::memory_order_relaxed) != timerAtRead);

	uint32_t timeThisInputTick = timerAtRead + timeTilInputTick;

	// If we're doing tempo magnitude matching, do all that
	if (tempoMagnitudeMatchingActiveNow) {
		if (lastInputTickReceived == -1) {
			timeVeryFirstInputTick = timeThisInputTick; // Remember, lastInputTickReceived hasn't been increased yet
			                                            // for the input-tick we're processing right now
		}
		else {
			uint32_t timeSinceVeryFirst = timeThisInputTick - timeVeryFirstInputTick;
			uint32_t expectedTimeSinceVeryFirst =
			    targetedTimePerInputTick
			    * (lastInputTickReceived + 1); // Remember, lastInputTickReceived hasn't been increased yet for the
			                                   // input-tick we're processing right now
			if (expectedTimeSinceVeryFirst < 1) {
				expectedTimeSinceVeryFirst = 1;
			}

			// If input ticks coming in too slow (and not about to overflow any numbers)...
			while (expectedTimeSinceVeryFirst < 2147483648uL
			       && timeSinceVeryFirst > expectedTimeSinceVeryFirst * 1.46) {
				clock_.match_adjustment++; // the clock alone: the clock scale as set stays
				publish_match();
				expectedTimeSinceVeryFirst <<= 1;
				targetedTimePerInputTick <<= 1;
			}

			// If input ticks coming in too fast (and not about to make any numbers 0)...
			while (targetedTimePerInputTick > 1 && timeSinceVeryFirst < expectedTimeSinceVeryFirst * 0.68) {
				clock_.match_adjustment--;
				publish_match();
				expectedTimeSinceVeryFirst >>= 1;
				targetedTimePerInputTick >>= 1;
			}

			// If we've done this enough times, don't do it again
			if (lastInputTickReceived >= kNumInputTicksToAllowTempoTargeting) {
				tempoMagnitudeMatchingActiveNow = false;
				playback_log::debug("finished tempo magnitude matching. magnitude =  {}"_f,
				                    clock_.inside_world_tick_magnitude());
			}
		}
	}

	lastInputTickReceived++;

	// We do need an accurate measure of internal tick time immediately, for syncing LFOs
	if (lastInputTickReceived != 0) {
		uint32_t timeLastInputTickTook = timeThisInputTick - timeLastInputTicks[0];

		playback_log::debug("time since last:  {}"_f, timeLastInputTickTook);

		uint32_t internalTicksPer;
		uint32_t inputTicksPer;
		getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPer);

		uint32_t thisTimePerInternalTick = timeLastInputTickTook * inputTicksPer / internalTicksPer;

		// Zero when two input ticks land before audioSampleTimer has advanced at all between them; clamped to
		// avoid dividing by zero below.
		const uint32_t divisor = std::max<uint32_t>((thisTimePerInternalTick * 3) >> 1, 1);
		veryCurrentTimePerInternalTickInverse = 2147483647 / divisor;

		// Lowpass
		int32_t distanceToGo = thisTimePerInternalTick - lowpassedTimePerInternalTick;
		lowpassedTimePerInternalTick += (distanceToGo + (1 << 1)) >> 2;

		// Slowpass
		distanceToGo =
		    thisTimePerInternalTick
		    - (slowpassedTimePerInternalTick >> slowpassedTimePerInternalTickSlowness); // Ok this looks weird...
		slowpassedTimePerInternalTick += distanceToGo;

		// Sticky
		// Or, if new value is just 10% different than lowpassed value, we'll change, too

		// 0.1% = 1074815565
		// 0.2% = 1075889307
		// 0.5% = 1079110533
		// 1% = 1084479242
		// 2% = 1095216660
		// 5% = 1127428915
		if ((lowpassedTimePerInternalTick >> 2) > quarter_raised(deluge::dsp::q<30>(1.05), stickyTimePerInternalTick)
		    || (stickyTimePerInternalTick >> 2)
		           > quarter_raised(deluge::dsp::q<30>(1.05), lowpassedTimePerInternalTick)) {
			slowpassedTimePerInternalTick = lowpassedTimePerInternalTick << slowpassedTimePerInternalTickSlowness;
			stickyTimePerInternalTick = lowpassedTimePerInternalTick;

			stickyCurrentTimePerInternalTickInverse =
			    2147483647 / std::max<uint32_t>((stickyTimePerInternalTick * 3) >> 1, 1);
		}
		else if ((slowpassedTimePerInternalTick >> (slowpassedTimePerInternalTickSlowness + 2))
		             > quarter_raised(deluge::dsp::q<30>(1.01), stickyTimePerInternalTick)
		         || (stickyTimePerInternalTick >> 2)
		                > quarter_raised(deluge::dsp::q<30>(1.01),
		                                 slowpassedTimePerInternalTick >> slowpassedTimePerInternalTickSlowness)) {
			stickyTimePerInternalTick = lowpassedTimePerInternalTick =
			    slowpassedTimePerInternalTick >> slowpassedTimePerInternalTickSlowness;

			stickyCurrentTimePerInternalTickInverse =
			    2147483647 / std::max<uint32_t>((stickyTimePerInternalTick * 3) >> 1, 1);
		}
	}

	// Calculating time per input tick for the purpose of scheduling internal ticks. TODO: this code largely mirrors
	// what the tempo magnitude matching code above does - could be combined. Or not?
	if (numInputTickTimesCounted) {
		// Zero when the counted input ticks span less time than their count, as two ticks sharing one stamp do
		// right after playback starts; clamped because the tick position divides by it.
		timePerInputTickMovingAverage = std::max<uint32_t>(
		    (uint32_t)(timeThisInputTick - timeLastInputTicks[numInputTickTimesCounted - 1]) / numInputTickTimesCounted,
		    1);
		resetTimePerInternalTickMovingAverage();
	}

	if (numInputTickTimesCounted < kNumInputTicksForMovingAverage) {
		numInputTickTimesCounted++;
	}
	for (int32_t i = numInputTickTimesCounted - 1; i >= 1; i--) {
		timeLastInputTicks[i] = timeLastInputTicks[i - 1];
	}

	timeLastInputTicks[0] = timeThisInputTick;

	// Schedule an upcoming swung tick. Can only do this after updating timeLastInputTicks[0], just above.
	// TODO: would it be better, in the case where swungTickScheduled is already true, to go and adjust /
	// re-schedule it now we have more information?
	if (!swungTickScheduled) {
		scheduleSwungTickFromExternalClock();
	}

	// Schedule clock output ticks. Under external clock, timer ticks don't fire, so we must
	// schedule clock output from here using the input tick time base. Unlike swung ticks, we
	// always reschedule on every input tick to keep timing aligned with the latest tempo estimate.
	if (cvEngine.isTriggerClockOutputEnabled()) {
		scheduleTriggerClockOutTick();
	}
	if (currentlySendingMIDIOutputClocks()) {
		scheduleMIDIClockOutTick();
	}
}

uint32_t PlaybackHandler::getTimePerInternalTickInverse(bool getStickyValue) {
	if (isExternalClockActive()) {
		if (getStickyValue) {
			return stickyCurrentTimePerInternalTickInverse;
		}
		else {
			return veryCurrentTimePerInternalTickInverse;
		}
	}
	else {
		return clock_.inverse_samples_per_timer_tick;
	}
}

void PlaybackHandler::resetTimePerInternalTickMovingAverage() {
	// Only do this if no tempo-targeting (that'd be a disaster!!), and if some input ticks have actually been
	// received
	if (!tempoMagnitudeMatchingActiveNow && lastInputTickReceived > 0) {

		uint32_t internalTicksPer;
		uint32_t inputTicksPer;
		getInternalTicksToInputTicksRatio(&inputTicksPer, &internalTicksPer);

		timePerInternalTickMovingAverage = timePerInputTickMovingAverage * inputTicksPer / internalTicksPer;
	}
}

void PlaybackHandler::getAnalogOutTicksToInternalTicksRatio(uint32_t* internalTicksPer, uint32_t* analogOutTicksPer) {
	*internalTicksPer =
	    12; // 12 rather than 24 so we get twice as many ticks, because only every 2nd one is rising-edge
	*analogOutTicksPer = analogOutTicksPPQN;

	int16_t magnitudeAdjustment = clock_.inside_world_tick_magnitude();

	if (magnitudeAdjustment >= 0) {
		*internalTicksPer <<= magnitudeAdjustment;
	}
	else {
		*analogOutTicksPer <<= -magnitudeAdjustment;
	}
}

void PlaybackHandler::getInternalTicksToInputTicksRatio(uint32_t* inputTicksPer, uint32_t* internalTicksPer) {

	int16_t inputTickMagnitude;
	uint32_t inputTickScale;

	inputTickMagnitude = clock_.inside_world_tick_magnitude();
	inputTickScale = currentSong->getInputTickScale();

	if (usingAnalogClockInput) {
		*inputTicksPer = analogInTicksPPQN;
		*internalTicksPer = 8; // Will usually get multiplied by 3 ( *= inputTickScale below ) to make 24
	}
	else {
		*inputTicksPer = 3;
		*internalTicksPer = 1; // Will usually get multiplied by 3 ( *= inputTickScale below ) to make 3
	}

	*internalTicksPer *= inputTickScale;

	if (inputTickMagnitude >= 0) {
		*internalTicksPer <<= inputTickMagnitude;
	}
	else {
		*inputTicksPer <<= (0 - inputTickMagnitude);
	}
}

// To be called if we need to skip the analog-out tick count to a different place, because some scaling stuff has
// changed. At this point, whatever device is following our clock will cease to be correctly synced to us
void PlaybackHandler::resyncAnalogOutTicksToInternalTicks() {

	if (!cvEngine.isTriggerClockOutputEnabled()) {
		return;
	}

	uint32_t internalTicksPer;
	uint32_t analogOutTicksPer;
	getAnalogOutTicksToInternalTicksRatio(&internalTicksPer, &analogOutTicksPer);
	lastTriggerClockOutTickDone = (uint64_t)getCurrentInternalTickCount() * analogOutTicksPer / internalTicksPer;

	// The clock output is a square wave toggled by analogOutTick(). After jumping the tick
	// counter, clockState must match the new counter's parity to avoid phase inversion
	// (which would halve the apparent clock rate for edge-triggered followers like Pam's).
	cvEngine.clockState = (lastTriggerClockOutTickDone & 1);
}

void PlaybackHandler::resyncMIDIClockOutTicksToInternalTicks() {

	if (!currentlySendingMIDIOutputClocks()) {
		return;
	}

	uint32_t internalTicksPer;
	uint32_t midiClockOutTicksPer;
	getMIDIClockOutTicksToInternalTicksRatio(&internalTicksPer, &midiClockOutTicksPer);
	lastMIDIClockOutTickDone = (uint64_t)getCurrentInternalTickCount() * midiClockOutTicksPer / internalTicksPer;
}

/** On OLED displayes both Swing amount and interval, on 7seg only the interval. */
void PlaybackHandler::commandDisplaySwingInterval() {
	etl::string<30> text;
	text.append("Swing: ");
	if (clock_.swing_amount == 0) {
		text.append("off");
	}
	else {
		deluge::string::appendInt(text, clock_.swing_amount + 50);
	}
	text.append("\n");
	syncValueToString(deluge::plugin::index_of(clock_.swing_interval), text, currentSong->getInputTickMagnitude());
	swing_popup_ = deluge::base::notify::notice_popup(text.c_str(), static_cast<uint8_t>(PopupType::SWING), false);
}

void PlaybackHandler::commandClearTempoAutomation() {
	currentSong->clearTempoAutomation();
}

/** On OLED displayes both Swing amount and interval, on 7seg only the amount. */
void PlaybackHandler::commandDisplaySwingAmount() {
	etl::string<30> text;
	text.append("Swing: ");
	if (clock_.swing_amount == 0) {
		text.append("off");
	}
	else {
		deluge::string::appendInt(text, clock_.swing_amount + 50);
	}
	text.append("\n");
	syncValueToString(deluge::plugin::index_of(clock_.swing_interval), text, currentSong->getInputTickMagnitude());
	swing_popup_ = deluge::base::notify::notice_popup(text.c_str(), static_cast<uint8_t>(PopupType::SWING), false);
}

void PlaybackHandler::commandEditSwingInterval(int8_t offset) {
	deluge::edits::songSettingFor(
	    "swingInterval", deluge::serialization::Value::make_integer(
	                         wrapSwingIntervalSyncLevel(deluge::plugin::index_of(clock_.swing_interval) + offset)));
	commandDisplaySwingInterval();
}

void PlaybackHandler::commandEditSwingAmount(int8_t offset) {
	int32_t newSwingAmount = std::clamp(clock_.swing_amount + offset, -49, 49);
	if (newSwingAmount != clock_.swing_amount) {
		// Successive turns join one step, which keeps the first turn's swing for undo to return to.
		deluge::edits::Context swing_ctx{*currentSong, currentSong->project};
		deluge::edits::SetSongSettings swing_edit{
		    [newSwingAmount](Song& song) { song.setSwingAmount(static_cast<int8_t>(newSwingAmount)); }};
		(void)deluge::edits::apply(swing_ctx, swing_edit,
		                           {.type = ActionType::SWING_CHANGE, .addition = ActionAddition::ALLOWED});
	}
	commandDisplaySwingAmount();
}

void PlaybackHandler::commandNudgeClock(int8_t offset) {
	if (!isEitherClockActive()) {
		// Nothing to nudge
		return;
	}
	if (isInternalClockActive()) {
		if (currentlySendingMIDIOutputClocks()) {
			if (offset < 0) {
				// Send one extra clock
				midiEngine.sendClock(this);
				cvEngine.analogOutTick();
			}
			else if (offset > 0) {
				// Skip one clock
				skipAnalogClocks++;
				skipMidiClocks++;
			}
		}
		else {
			// Nothing to nudge? TODO: Should we instead nudge the internal clock? Could be
			// useful for manual beat syncs.
			return;
		}
	}
	else if (isExternalClockActive()) {
		if (offset < 0) {
			inputTick(); // Perform extra tick
		}
		else {
			numInputTicksToSkip++; // Perform one less tick
		}
	}
	deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_SYNC_NUDGED);
}

void PlaybackHandler::commandEditClockOutScale(int8_t offset) {
	// If playing synced, double or halve our own playing speed relative to the outside world
	if (isExternalClockActive()) {
		if (offset < 0 || currentSong->mayDoubleTempo()) { // Know when to disallow tempo doubling

			// Get current tempo
			int32_t magnitude;
			int8_t whichValue;
			getCurrentTempoParams(&magnitude, &whichValue);

			magnitude -= offset;

			// The tempo at the old scale, then the scale: one step. The internal ticks speed up (and resync)
			// relative to incoming clocks as the clock follows; the clock outputs, scaled the other way, need nothing
			const float tempoBPM = currentSong->bpmFromParams(magnitude, whichValue);
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::SetSongSettings scale{[tempoBPM, offset](Song& song) {
				song.setBPMInner(tempoBPM);
				deluge::project::SongSettings after = song.settings();
				after.clock_scale += offset;
				song.writeSettings(after);
			}};
			(void)deluge::edits::apply(ctx, scale,
			                           {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
			currentSong->setTempoLane(tempoBPM);
		}
	}

	// Otherwise, change the output-tick scale: the clock outputs resync as the clock follows
	else {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetSongSettings scale{[offset](Song& song) {
			deluge::project::SongSettings after = song.settings();
			after.clock_scale -= offset;
			song.writeSettings(after);
		}};
		(void)deluge::edits::apply(ctx, scale,
		                           {.type = ActionType::SETTING_EDIT, .addition = ActionAddition::NOT_ALLOWED});
		commandDisplayTempo();
	}
}

void PlaybackHandler::commandEditTempoCoarse(int8_t offset) {
	// Get current tempo
	int32_t magnitude;
	int8_t whichValue;
	if (const std::optional<int32_t> pos = arrangerPressedPos()) [[unlikely]] {
		getTempoParamsAtArrangementPos(*pos, &magnitude, &whichValue);
	}
	else {
		getCurrentTempoParams(&magnitude, &whichValue);
	}

	whichValue += offset;

	if (whichValue >= 16) {
		whichValue -= 16;
		magnitude--;
	}
	else if (whichValue < 0) {
		whichValue += 16;
		magnitude++;
	}

	deluge::edits::set_tempo_bpm(*currentSong, currentSong->bpmFromParams(magnitude, whichValue),
	                             {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::ALLOWED});

	displayTempoFromParams(magnitude, whichValue);
}

void PlaybackHandler::commandEditTempoFine(int8_t offset) {
	int32_t tempoBPM = calculateBPMForDisplay() + 0.5f;
	tempoBPM += offset;
	if (tempoBPM > 0) {
		deluge::edits::set_tempo_bpm(*currentSong, static_cast<float>(tempoBPM),
		                             {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::ALLOWED});
		displayTempoBPM(tempoBPM);
	}
}

void PlaybackHandler::tempoEncoderAction(int8_t offset, bool encoderButtonPressed, bool shiftButtonPressed) {
	if (currentSong == nullptr) {
		return; // a stopped song load is between songs: there is no tempo or swing to show or change
	}

	if (Buttons::isButtonPressed(deluge::hid::button::TAP_TEMPO)) {
		if (deluge::base::notify::popup_up(swing_popup_)) {
			// If not yet displaying, don't change the value
			return commandEditSwingInterval(offset);
		}
		else {
			return commandDisplaySwingInterval();
		}
	}

	offset = std::max((int8_t)-1, std::min((int8_t)1, offset));

	// Nudging sync
	if (Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		return commandNudgeClock(offset);
	}

	// Adjust swing
	else if (shiftButtonPressed) {
		if (deluge::base::notify::popup_up(swing_popup_)) {
			return commandEditSwingAmount(offset);
		}
		else {
			return commandDisplaySwingAmount();
		}
	}

	// If MIDI learn button down, change clock out scale
	else if (Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		return commandEditClockOutScale(offset);
	}

	// Otherwise, change tempo
	else {
		// if external clock is not active
		if (!isExternalClockActive()) {
			// allow tempo editing if the following conditions are met:
			// a) the tempo popup is displayed
			// b) we have an OLED display and are in session view
			// c) we have an OLED display, are in arranger view and are not holding a pad
			//   - if you are holding a pad in arranger view, tempo is edited with a popup
			UI* currentUI = getCurrentUI();
			bool isOLEDSessionView = currentUI == &sessionView || arrangerShowsSongScreen(currentUI);
			if (deluge::base::notify::popup_up(tempo_popup_) || isOLEDSessionView) {
				// Truth table for how we decide between adjusting coarse and fine tempo:
				//
				// Setting | Button | Mode
				// -----------------------
				//  On     | Off    | Fine
				//  On     | On     | Coarse
				//  Off    | Off    | Coarse
				//  Off    | On     | Fine
				//
				bool feature = runtimeFeatureSettings.get(RuntimeFeatureSettingType::FineTempoKnob)
				               == RuntimeFeatureStateToggle::On;
				bool button = Buttons::isButtonPressed(deluge::hid::button::TEMPO_ENC);

				if (feature == button) {
					return commandEditTempoCoarse(offset);
				}
				else {
					return commandEditTempoFine(offset);
				}
			}
			else {
				commandDisplayTempo();
			}
		}
	}
}

void PlaybackHandler::sendOutPositionViaMIDI(int32_t pos, bool sendContinueMessageToo) {
	uint32_t newOutputTicksDone = timerTicksToOutputTicks(pos);
	uint32_t positionPointer = newOutputTicksDone / 6;
	int32_t surplusOutputTicks = (newOutputTicksDone % 6);

	// Or if position pointer too big to fit into 14-bit number...
	if (positionPointer >= 16384) {

		if (currentPlaybackMode == &session) {
			Clip* longestClip = currentSong->getLongestClip(false, true);
			// In rare case of no play-enabled Clip, we'll just have to send position-0
			if (!longestClip) {
				positionPointer = 0;
				surplusOutputTicks = 0;
			}

			// Or, more normally, get the position from our current play-position within the longest Clip
			else {
				// Have to do a fair bit of working-backwards to get output clock ticks from Song ticks
				uint32_t internalTicks = longestClip->getActualCurrentPosAsIfPlayingInForwardDirection();
				newOutputTicksDone = timerTicksToOutputTicks(internalTicks);
				positionPointer = newOutputTicksDone / 6;
				surplusOutputTicks = newOutputTicksDone % 6;
			}
		}

		else {
			positionPointer &= 16383;
		}
	}

	surplusOutputTicks++; // Need one extra one to make the follower "play" the position the pointer points to,
	                      // right now.

	midiEngine.sendPositionPointer(this, positionPointer);

	// If we've just switched output clocks back on and they were off, we'd better send a continue message
	// BUT this didn't work in Ableton! In Live 8, you could instead put a "start" message *before* sending the
	// position pointer. But this doesn't work anymore in Live 9, so let's just do it the "proper" MIDI way always.
	if (sendContinueMessageToo) {
		midiEngine.sendContinue(this);
	}

	for (int32_t i = 0; i < surplusOutputTicks; i++) {
		midiEngine.sendClock(this, i != 0);
	}
}

void PlaybackHandler::setMidiOutClockMode(bool newValue) {
	if (newValue == midiOutClockEnabled) {
		return;
	}
	int32_t oldValue = midiOutClockEnabled;
	midiOutClockEnabled = newValue;

	// If currently playing on internal clock...
	if (isInternalClockActive()) {

		// If we just enabled the output clock...
		if (!oldValue) {
			resyncMIDIClockOutTicksToInternalTicks();
			sendOutPositionViaMIDI(getCurrentInternalTickCount(), true);
		}

		// Or if we just disabled it...
		else if (!newValue) {
			midiClockOutTickScheduled = false;
			midiEngine.sendStop(this);
		}
	}
}

void PlaybackHandler::setMidiInClockEnabled(bool newValue) {
	if (newValue == midiInClockEnabled) {
		return;
	}
	midiInClockEnabled = newValue;

	// If currently playing synced...
	if (!newValue && isExternalClockActive() && !usingAnalogClockInput) {
		endPlayback();
	}
}

void PlaybackHandler::getCurrentTempoParams(int32_t* magnitude, int8_t* whichValue) {
	getTempoParamsFromTimePer(clock_.samples_per_timer_tick_big, magnitude, whichValue);
}

void PlaybackHandler::getTempoParamsFromTimePer(uint64_t timePer, int32_t* magnitude, int8_t* whichValue) {
	*magnitude = 0;
	while (timePer > ((uint64_t)metronomeValueBoundaries[15] << (1 + 32))) {
		timePer >>= 1;
		(*magnitude)++;
	}

	while (timePer <= ((uint64_t)metronomeValueBoundaries[15] << 32)) {
		timePer <<= 1;
		(*magnitude)--;
	}

	*whichValue = 15;

	for (int32_t i = 0; i < 16; i++) {
		if (timePer > ((uint64_t)metronomeValueBoundaries[i] << 32)) {
			*whichValue = i;
			break;
		}
	}
}

float PlaybackHandler::getTempoBPMAtArrangementPos(int32_t pos) {
	const std::optional<deluge::bridge::LaneTarget> tempo =
	    deluge::bridge::lane_exact(*currentSong, {.owner = deluge::project::OwnerId::song(),
		                                          .space = deluge::project::ParamSpace::ENGINE,
		                                          .id = deluge::host::chains::param::kTempo});
	if (tempo && tempo->auto_param != nullptr) {
		return deluge::players::valuePossiblyAtPos(*tempo, pos) / 100.0f; // what plays, or the lane at pos
	}

	return calculateBPM(currentSong->getTimePerTimerTickFloat());
}

void PlaybackHandler::getTempoParamsAtArrangementPos(int32_t pos, int32_t* magnitude, int8_t* whichValue) {
	float bpm = getTempoBPMAtArrangementPos(pos);
	double scaledBPM = ldexp(static_cast<double>(bpm), currentSong->getInputTickMagnitude());
	uint64_t timePer = static_cast<uint64_t>((110250.0 / scaledBPM) * 4294967296.0 + 0.5);
	getTempoParamsFromTimePer(timePer, magnitude, whichValue);
}

void PlaybackHandler::displayTempoFromParams(int32_t magnitude, int8_t whichValue) {
	float tempoBPM = metronomeValuesBPM[whichValue];
	magnitude += clock_.input_tick_magnitude();
	if (magnitude > 0) {
		tempoBPM /= ((uint32_t)1 << magnitude);
	}
	else if (magnitude < 0) {
		tempoBPM *= ((uint32_t)1 << (0 - magnitude));
	}
	displayTempoBPM(tempoBPM);
}

void PlaybackHandler::commandDisplayTempo() {
	float bpm = calculateBPMForDisplay();
	displayTempoBPM(bpm);
}
// takes into account incoming clock sync
float PlaybackHandler::calculateBPMForDisplay() {
	// if we're in arranger view and holding pad, display BPM at that position
	if (const std::optional<int32_t> pos = arrangerPressedPos()) [[unlikely]] {
		return getTempoBPMAtArrangementPos(*pos);
	}
	return calculateBPM(getTimePerInternalTickFloat());
}

float PlaybackHandler::calculateBPM(float timePerInternalTick) {
	return currentSong->calculateBPM(timePerInternalTick);
}

void PlaybackHandler::getTempoStringForOLED(float tempoBPM, etl::istring& buffer) {
	if (tempoBPM >= 9999.5) {
		buffer.append("FAST");
	}
	else {
		int32_t numDecimalPlaces = (tempoBPM >= 1000 || isExternalClockActive()) ? 0 : 2;
		deluge::string::appendFloat(buffer, tempoBPM, 0, numDecimalPlaces);
	}
}

void PlaybackHandler::displayTempoBPM(float tempoBPM) {
	// The 7-seg needs to work so much harder there's no point trying to share the code.
	etl::string<27> text;
	UI* currentUI = getCurrentUI();
	// if we're currently in song or arranger view, we'll render tempo on the display instead of a popup
	// except: if you're in arranger view and hodling a pad, show popup for tempo at the pad's position
	if ((currentUI == &sessionView || arrangerShowsSongScreen(currentUI))
	    && !deluge::hid::display::OLED::isPermanentPopupPresent()) {
		// The session's own screen draws the tempo as it moves (its graphics routine). The arranger's song screen
		// is the session's resting screen, which draws the tempo as it stands.
		if (currentUI != &sessionView) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		}
	}
	else {
		text.append("Tempo: ");
		getTempoStringForOLED(tempoBPM, text);
		tempo_popup_ = deluge::base::notify::notice_popup(text.c_str(), static_cast<uint8_t>(PopupType::TEMPO), false);
	}
}

void PlaybackHandler::setLedStates() {

	indicator_leds::setLedState(IndicatorLED::PLAY, playbackState);

	if (AudioEngine::foregroundRecordingSource() < AUDIO_INPUT_CHANNEL_FIRST_INTERNAL_OPTION
	    && recording != RecordingMode::ARRANGEMENT) {
		indicator_leds::setLedState(IndicatorLED::RECORD, recording == RecordingMode::NORMAL);
	}

	bool syncedLEDOn = isExternalClockActive();
	deluge_signal_write(DELUGE_SIGNAL_SYNC_LED, syncedLEDOn);

	indicator_leds::setLedState(IndicatorLED::TAP_TEMPO, metronomeOn);
}

void PlaybackHandler::toggleMetronomeStatus() {
	metronomeOn = !metronomeOn;
	setLedStates();
	if (isEitherClockActive() && metronomeOn) {
		expectEvent();
	}
}

// Called when playing synced and sync scaling or magnitude have been changed - e.g. when user doubles or halves
// tempo, or sync scaling is activated
void PlaybackHandler::resyncInternalTicksToInputTicks(Song* song) {
	if (isExternalClockActive()) {
		// The render's tick count and every clip's move to it, with the render held off between them
		deluge::playback::MoveSection section{"PlaybackHandler::resyncInternalTicksToInputTicks"};
		// This works. Although it doesn't do anything special to account for swing, no long-term out-of-sync-ness
		// results - I tested.
		lastSwungTickActioned = getCurrentInternalTickFloatFollowingExternalClock();
		currentPlaybackMode->resyncToSongTicks(song);

		// In most cases, if we're here, we'll want to alter the "following" internal tick tempo to "remember" what
		// time-scaling stuff we changed. This happens routinely every ~24 clocks anyway, but sometimes it makes
		// sense to store this change instantly, e.g. if we just changed time-scaling like we probably just did
		resetTimePerInternalTickMovingAverage();
	}
}

// This is that special MIDI command for Todd T
void PlaybackHandler::forceResetPlayPos(Song* song, bool restartingPlaybackAtBeginning) {
	if (playbackState) {

		endPlayback();

		if (isExternalClockActive()) {
			setupPlaybackUsingExternalClock();
		}

		else {
			setupPlaybackUsingInternalClock(0, false, true, restartingPlaybackAtBeginning);
		}
	}
}

void PlaybackHandler::grabTempoFromClip(Clip* clip) {

	if (clip->type != ClipType::AUDIO || clip->getCurrentlyRecordingLinearly()
	    || !((AudioClip*)clip)->sampleHolder.audioFile) {
		deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_CANT_GRAB_TEMPO_FROM_CLIP);
		return;
	}

	uint64_t loopLengthSamples = ((AudioClip*)clip)->sampleHolder.getLengthInSamplesAtSystemSampleRate(true);

	double timePerTick = (double)loopLengthSamples / clip->loopLength();

	deluge::edits::Context tempo_ctx{*currentSong, currentSong->project};
	deluge::edits::SetSongSettings tempo_edit{[timePerTick](Song& song) { song.setTempoFromNumSamples(timePerTick); }};
	(void)deluge::edits::apply(tempo_ctx, tempo_edit,
	                           {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::NOT_ALLOWED});

	commandDisplayTempo();
}

uint32_t PlaybackHandler::setTempoFromAudioClipLength(uint64_t loopLengthSamples) {

	uint32_t ticksLong = 3;

	float timePerTick;

	uint32_t timePerTimerTick = currentSong->getTimePerTimerTickRounded();

	while (true) {
		timePerTick = (float)loopLengthSamples / ticksLong;
		if (timePerTick < timePerTimerTick * 1.41) {
			break;
		}
		ticksLong <<= 1;
	}
	// In the take's step; with no step (a menu up), unrecorded
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetSongSettings tempo{[timePerTick](Song& song) { song.setTempoFromNumSamples(timePerTick); }};
	(void)deluge::edits::apply(
	    ctx, tempo,
	    {.type = ActionType::RECORD, .addition = ActionAddition::ALLOWED, .owner = deluge::playback::current_pass()});

	commandDisplayTempo();

	return ticksLong;
}

void PlaybackHandler::finishTempolessRecording(bool shouldStartPlaybackAgain, int32_t buttonLatencyForTempolessRecord,
                                               bool shouldExitRecordMode) {

	bool foundAnyYet = false;
	uint32_t ticksLong = 3;

	Action* action = nullptr;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
		Clip* clip = currentSong->live.clips.session_clips[c];

		if (clip->getCurrentlyRecordingLinearly()) {
			ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(clip);

			Clip* nextPendingOverdub = currentSong->getPendingOverdubWithOutput(clip->output);

			clip->finishLinearRecording(modelStackWithTimelineCounter, nullptr,
			                            buttonLatencyForTempolessRecord); // nextPendingOverdub doesn't actually get
			                                                              // used in this call, for audioClips

			// If first one found, calculate tempo and everything
			if (!foundAnyYet) {
				SampleHolder* sampleHolder = &((AudioClip*)clip)->sampleHolder;
				if (!sampleHolder->audioFile) {
					continue; // Could maybe happen if some error?
				}
				foundAnyYet = true;
				uint64_t loopLengthSamples = sampleHolder->getDurationInSamples(true);
				action = actionLogger.step_for(ActionType::RECORD, deluge::playback::current_pass());

				ticksLong = setTempoFromAudioClipLength(loopLengthSamples);
			}

			// Set length, if different
			if (clip->loopLength() != ticksLong) {
				// In the take's step with its tempo; with no step (a menu up), unrecorded
				deluge::edits::Context ctx{*currentSong, currentSong->project};
				(void)deluge::edits::set_recorded_length(ctx, deluge::project::ClipId{clip->id()}, ticksLong);
			}

			clip->originalLength =
			    ticksLong; // Reset this. After tempoless recording, actual original length is irrelevant

			if (nextPendingOverdub) {
				nextPendingOverdub->copyBasicsFrom(clip); // Copy this again, in case it's changed since it was created
			}
		}
	}

	// Used to call endPlayback() here, but it actually isn't needed
	if (!shouldStartPlaybackAgain) {
		endPlayback();
	}

	if (shouldExitRecordMode && recording == RecordingMode::NORMAL) {
		switch_recording_off();
		setLedStates();
	}

	// Unless the user just hit the play button to stop playback, we probably just want it to start again - so they
	// hear the loop they just recorded
	if (shouldStartPlaybackAgain) {

		// And remember that this tempoless-record Action included beginning playback, so undoing / redoing it later
		// will stop and start playback respectively
		if (action) {
			void* consMemory = deluge::memory::alloc_sdram(sizeof(ConsequenceBeginPlayback));

			if (consMemory) {
				ConsequenceBeginPlayback* newConsequence = new (consMemory) ConsequenceBeginPlayback();
				action->addConsequence(newConsequence);
			}
			else {
				actionLogger.note_record_failed();
			}
		}

		setupPlaybackUsingInternalClock(0,
		                                false); // Send 0 for buttonPressLatency - cos we know that another
		                                        // tempoless record is not about to begin, cos we just finished one
	}
}

static const uint32_t noteRecordingUIModes[] = {UI_MODE_HORIZONTAL_ZOOM, UI_MODE_HORIZONTAL_SCROLL, UI_MODE_AUDITIONING,
                                                UI_MODE_RECORD_COUNT_IN, 0};

bool PlaybackHandler::shouldRecordNotesNow() {
	return (isEitherClockActive() && recording != RecordingMode::OFF && isUIModeWithinRange(noteRecordingUIModes)
	        && (!playbackHandler.ticksLeftInCountIn
	            || getTimeLeftInCountIn()
	                   <= kLinearRecordingEarlyFirstNoteAllowance) // If doing a count-in, only allow notes to be
	                                                               // recorded up to 100mS early
	);
}

int32_t PlaybackHandler::getTimeLeftInCountIn() {
	uint32_t remainder;
	uint32_t ticks =
	    playbackHandler.ticksLeftInCountIn - playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick(&remainder);
	int32_t timeLeft = ticks * playbackHandler.getTimePerInternalTick() - remainder;
	if (timeLeft < 0) {
		timeLeft = 0;
	}
	return timeLeft;
}

void PlaybackHandler::switch_recording_off() {
	recording = RecordingMode::OFF;
	deluge::playback::begin_pass(); // record off ends the pass: armed again, a take is one of its own
}

void PlaybackHandler::stopAnyRecording() {
	if (playbackState && recording != RecordingMode::OFF) {
		bool wasRecordingArrangement = (recording == RecordingMode::ARRANGEMENT);
		switch_recording_off();

		setLedStates();
		if (wasRecordingArrangement) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::ViewLeds);
		}
	}
}

void PlaybackHandler::tapTempoButtonPress(bool useNormalTapTempoBehaviour) {
	if (tapTempoNumPresses == 0) {
		tapTempoFirstPressTime = AudioEngine::audioSampleTimer;
	}
	else {
		uint64_t totalTimeBetweenBig = (uint64_t)(uint32_t)(AudioEngine::audioSampleTimer - tapTempoFirstPressTime)
		                               << 32;
		uint64_t timePerQuarterNoteBig = totalTimeBetweenBig / tapTempoNumPresses;

		int16_t magnitudeChange = clock_.inside_world_tick_magnitude() + 3;

		if (magnitudeChange >= 0) {
			timePerQuarterNoteBig >>= magnitudeChange;
		}
		else {
			timePerQuarterNoteBig <<= (-magnitudeChange);
		}
		// timePerQuarterNote no longer represents quarter notes, but 3-ticks's

		if (useNormalTapTempoBehaviour || (tapTempoNumPresses > 2)) {
			// Each tap's tempo a step of its own. Put the fraction in the middle; it's more likely to be accurate
			// since we've been rounding down
			const uint64_t tapped = timePerQuarterNoteBig / 3;
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			deluge::edits::SetSongSettings tap{[tapped](Song& song) { song.setTimePerTimerTick(tapped); }};
			(void)deluge::edits::apply(ctx, tap,
			                           {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
			actionLogger.closeAction(ActionType::TEMPO_CHANGE); // Don't allow next action to add to this one

			commandDisplayTempo();
		}
	}
	tapTempoNumPresses++;

	indicator_leds::blinkLed(IndicatorLED::TAP_TEMPO, 255, 1);

	uiTimerManager.setTimer(TimerName::TAP_TEMPO_SWITCH_OFF, 1100);
}

void PlaybackHandler::midiCommandPressed(GlobalMIDICommand command, int32_t note) {
	switch (command) {
	case GlobalMIDICommand::TRANSPOSE:
		MIDITranspose::doTranspose(true, note);
		break;

	case GlobalMIDICommand::PLAYBACK_RESTART:
		if (recording != RecordingMode::ARRANGEMENT) {
			forceResetPlayPos(currentSong, true);
		}
		break;

	case GlobalMIDICommand::PLAY:
		playButtonPressed(kMIDIKeyInputLatency);
		break;

	case GlobalMIDICommand::RECORD:
		recordButtonPressed();
		break;

	case GlobalMIDICommand::LOOP:
	case GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING:
		tryLoopCommand(command);
		break;

	case GlobalMIDICommand::REDO:
	case GlobalMIDICommand::UNDO:
		if (actionLogger.allowedToDoReversion()) {
			// We're going to "pend" it rather than do it right now in any case.
			// Firstly, we don't want to do it while we may be in some card access routine - e.g. by a
			// SampleRecorder. Secondly, reversion can take a lot of time, and may want to call the audio
			// routine - which is locked cos we're in it!
			pendingGlobalMIDICommand = command;
			pendingGlobalMIDICommandNumClustersWritten = 0;
			deluge::runtime::appLoop.request(slowJob);
		}
		break;

	case GlobalMIDICommand::FILL:
		currentSong->changeFillMode(true);
		break;

	case GlobalMIDICommand::NEXT_SONG:
		if (!holdNextSongIfBusy()) {
			currentSong->loadNextSong();
		}
		break;

	case GlobalMIDICommand::SHIFT:
		Buttons::commandToggleShift(true);
		indicator_leds::setLedState(indicator_leds::LED::SHIFT, Buttons::isShiftButtonPressed());
		break;

	// case GlobalMIDICommand::TAP:
	default:
		if (getCurrentUI() == getRootUI()) {
			if (currentUIMode == UI_MODE_NONE) {
				tapTempoButtonPress(true);
			}
		}
		break;
	}
}

void PlaybackHandler::tryLoopCommand(GlobalMIDICommand command) {
	if (actionLogger.allowedToDoReversion()
	    // Not quite sure if this describes exactly what we want but it'll do...
	    || currentUIMode == UI_MODE_RECORD_COUNT_IN) {
		OverDubType overdubNature =
		    (command == GlobalMIDICommand::LOOP) ? OverDubType::Normal : OverDubType::ContinuousLayering;
		loopCommand(overdubNature);
	}
}

void PlaybackHandler::midiCommandReleased(GlobalMIDICommand command, int32_t note) {
	switch (command) {
	case GlobalMIDICommand::TRANSPOSE:
		MIDITranspose::doTranspose(false, note);
		break;
	case GlobalMIDICommand::FILL:
		currentSong->changeFillMode(false);
		break;
	case GlobalMIDICommand::SHIFT:
		Buttons::commandToggleShift(false);
		indicator_leds::setLedState(indicator_leds::LED::SHIFT, Buttons::isShiftButtonPressed());
		break;
	default:
		break;
	}
}

void PlaybackHandler::midiMappingPressed(const deluge::project::SectionLaunchTarget& target) {
	if (arrangement.hasPlaybackActive()) {
		switchToSession();
	}
	session.armSection(target.section, kMIDIKeyInputLatency);
}

void PlaybackHandler::midiMappingPressed(const deluge::project::ClipMuteTarget& target) {
	if (arrangement.hasPlaybackActive()) {
		switchToSession();
	}

	session.apply({.kind = deluge::playback::LaunchCommand::Kind::TOGGLE,
	               .clip = deluge::project::ClipId{target.clip_id},
	               .immediate = Buttons::isShiftButtonPressed(),
	               .button_latency = kMIDIKeyInputLatency});

	// use root UI in case this is called from performance view
	sessionRequestRendering(getRootUI(), 0, 0xFFFFFFFF);
}

void PlaybackHandler::expectEvent() {
	// The next-event schedule is the render's tick's: an edit on the interaction tier sets it with the render held off.
	if (deluge::memory::onRenderTier()) {
		scheduleNextEvent();
		return;
	}
	deluge::playback::MoveSection section{"PlaybackHandler::expectEvent"};
	deluge::playback::notePositionWrite();
	scheduleNextEvent();
}

void PlaybackHandler::scheduleNextEvent() {
	if (!currentlyActioningSwungTickOrResettingPlayPos && isEitherClockActive()) {
		int32_t newSwungTicksTilNextEvent = getNumSwungTicksInSinceLastActionedSwungTick() + 1;
		if (newSwungTicksTilNextEvent < swungTicksTilNextEvent) {
			swungTicksTilNextEvent = newSwungTicksTilNextEvent;
			scheduleSwungTick();
		}
	}
}

bool PlaybackHandler::subModeAllowsRecording() {
	return (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_HORIZONTAL_ZOOM
	        || currentUIMode == UI_MODE_HORIZONTAL_SCROLL);
}

bool PlaybackHandler::isCurrentlyRecording() {
	return (playbackState && recording != RecordingMode::OFF);
}

void PlaybackHandler::switchToArrangement() {
	// The session ends (its overdubs deleted, its sound stopped) between the mode's switch and the arrangement's
	// moves, so no tick runs until the arrangement is positioned.
	const bool wasHeld = holdTicks();
	{
		deluge::playback::MoveSection section{"PlaybackHandler::switchToArrangement"};
		deluge::playback::notePositionWrite();
		currentPlaybackMode = &arrangement;
	}
	stopOutputRecordingAtLoopEnd = false;
	session.endPlayback();
	{
		deluge::playback::MoveSection section{"PlaybackHandler::switchToArrangement setup"};
		arrangement.setupPlayback();
	}
	arrangement.resetPlayPos(arrangementPosToStartAtOnSwitch);
	resumeTicks(wasHeld);
	arrangerReassessFollow();
	if (!isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW)
	    && !isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION)) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
	}

	if (getCurrentUI() == &sessionView) {
		PadLEDs::reassessGreyout();
	}
}

void PlaybackHandler::switchToSession() {
	if (recording != RecordingMode::OFF) {
		arrangement.endAnyLinearRecording();
	}
	{
		deluge::playback::MoveSection section{"PlaybackHandler::switchToSession"};
		deluge::playback::notePositionWrite();
		currentPlaybackMode = &session;

		session.setupPlayback();
	}
	end_automated_tempo(); // the arrangement's tempo automation stops with it
	stopOutputRecordingAtLoopEnd = false;

	if (getCurrentUI() == &sessionView) {
		PadLEDs::reassessGreyout();
	}
}

int32_t PlaybackHandler::getActualArrangementRecordPos() {
	return getActualSwungTickCount() + arrangement.playbackStartedAtPos;
}

int32_t PlaybackHandler::getArrangementRecordPosAtLastActionedSwungTick() {
	return lastSwungTickActioned + arrangement.playbackStartedAtPos;
}

// Warning - this might get called during card routine!
void PlaybackHandler::loopCommand(OverDubType overdubNature) {
	bool anyGotArmedToStop;
	bool mustEndTempolessRecordingAfter = false;

	// If not playing yet, start
	if (!playbackState) {
		if (recording == RecordingMode::OFF) {
			recording = RecordingMode::NORMAL;
		}
		playButtonPressed(kMIDIKeyInputLatency);
	}

	// Or, if doing count-in, stop that and playback altogether
	else if (ticksLeftInCountIn) {
		endPlayback();

probablyExitRecordMode:
		// Exit RECORD mode, as indicated on LED
		if (playbackHandler.recording == RecordingMode::NORMAL) {
			playbackHandler.switch_recording_off();
			playbackHandler.setLedStates();
		}
	}

	// Or if in arranger, do nothing
	else if (currentPlaybackMode == &arrangement) {}

	// Or if recording from session to arrangement, we're not allowed to do any loopy stuff during that
	else if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {}

	// Or if tempoless recording, close that
	else if (!isEitherClockActive()) {

		mustEndTempolessRecordingAfter = true;

		// And if LAYERING command, make an overdub too
		if (overdubNature == OverDubType::ContinuousLayering) {
			goto doCreateNextOverdub;
		}
	}

	// If pending overdubs already exist, then delete those.
	else if (currentSong->deletePendingOverdubs()) {
		// TODO: this traverses all Clips. So does further down. This could be combined
		session.launchSchedulingMightNeedCancelling();
		// use root UI in case this is called from performance view
		sessionRequestRendering(getRootUI());

		goto probablyExitRecordMode;
	}

	else {

		// If any Clips are currently already recording, arm them to stop
		anyGotArmedToStop = false;

		{
			// For each Clip in session, from the bottom: arming one to stop can take a pending overdub out of the list,
			// so the walk goes on from where the clip is after it
			ClipArray& clips = currentSong->live.clips.session_clips;
			for (int32_t c = std::ssize(clips) - 1; c >= 0; c--) {
				Clip* clip = clips[c];
				if (clip->armState == ArmState::OFF && clip->getCurrentlyRecordingLinearly()) {
					anyGotArmedToStop = true;
					session.apply({.kind = deluge::playback::LaunchCommand::Kind::TOGGLE,
					               .clip = deluge::project::ClipId{clip->id()},
					               .button_latency = kMIDIKeyInputLatency});
					if (const int32_t at = clips.getIndexForClip(clip); at >= 0) {
						c = std::min(c, at);
					}
				}
			}
		}

		// Or if none were recording, or if it was the LAYERING command, then create a new overdub (potentially in
		// addition to having armed the old one to stop
		if (!anyGotArmedToStop || overdubNature == OverDubType::ContinuousLayering) {

doCreateNextOverdub:

			Clip* clipToCreateOverdubFrom = nullptr;
			int32_t clipIndexToCreateOverdubFrom;

			// If we're holding down a Clip in Session View, prioritize that
			if (getRootUI() == &sessionView && sessionClipForLayout() != nullptr) {
				clipToCreateOverdubFrom = sessionClipForLayout();
				clipIndexToCreateOverdubFrom = sessionClipIndexForLayout();
				sessionKeepPressFromActing();
			}

			// Otherwise, prioritize the currentClip - so long as it's not arrangement-only
			else if (getCurrentClip() && !getCurrentClip()->isArrangementOnlyClip()) {
				clipToCreateOverdubFrom = getCurrentClip();
				clipIndexToCreateOverdubFrom =
				    currentSong->live.clips.session_clips.getIndexForClip(clipToCreateOverdubFrom);
			}

			// If we've decided which Clip to create overdub from...
			if (clipToCreateOverdubFrom) {

				// So long as it's got an input source...
				if (clipToCreateOverdubFrom->type != ClipType::AUDIO
				    || ((AudioOutput*)clipToCreateOverdubFrom->output)->inputChannel > AudioInputChannel::NONE) {

					// If that Clip wasn't armed to record linearly...
					if (!clipToCreateOverdubFrom->armedForRecording) {

						// Ron's suggestion - just exit out of record mode.
						if (recording != RecordingMode::OFF) {
							switch_recording_off();
						}

						// Or if we weren't in record mode... heck, who knows, maybe just switch it back on?
						else {
							recording = RecordingMode::NORMAL;
						}
						setLedStates();
					}

					// Or if that Clip was armed to record linearly...
					else {
						// ensure that audio clips will clone outputs to layer continuously
						if (overdubNature == OverDubType::ContinuousLayering
						    && clipToCreateOverdubFrom->type == ClipType::AUDIO) {
							((AudioClip*)clipToCreateOverdubFrom)->setOverdubsShouldCloneOutput(true);
						}

						if (recording == RecordingMode::OFF) {
							recording = RecordingMode::NORMAL;
							setLedStates();
						}

						Clip* overdub = currentSong->createPendingNextOverdubBelowClip(
						    clipToCreateOverdubFrom, clipIndexToCreateOverdubFrom, overdubNature);
						if (overdub) {
							session.scheduleOverdubToStartRecording(overdub, clipToCreateOverdubFrom);
						}
					}
				}
				else {
					deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_AUDIO_TRACK_HAS_NO_INPUT_CHANNEL);
				}
			}
			else {
				deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_CREATE_OVERDUB_FROM_WHICH_CLIP);
			}
		}
	}

	if (mustEndTempolessRecordingAfter) {
		bool shouldExitRecordMode = (overdubNature != OverDubType::ContinuousLayering);
		finishTempolessRecording(true, kMIDIKeyInputLatency, shouldExitRecordMode);
	}
}

namespace {

using deluge::control::Arrival;
using deluge::control::ChannelRole;
using deluge::control::Control;
using deluge::control::ControlKind;
using deluge::control::Edge;
using deluge::control::kAllNotes;
using deluge::control::kAllNotesOffCc;
using deluge::control::Target;
using deluge::midi::Kind;
using deluge::midi::Message;
using deluge::project::GlobalCommand;

/// A note message as the follow and output offers take it: all notes off is a note-off of kAllNotes.
struct NoteEvent {
	bool on;
	int32_t note;
	int32_t velocity;
};

NoteEvent noteOf(const Message& message) {
	if (message.kind == Kind::ControlChange) {
		return {.on = false, .note = kAllNotes, .velocity = kDefaultLiftValue};
	}
	if (message.kind == Kind::NoteOn && message.data2 != 0) {
		return {.on = true, .note = message.data1, .velocity = message.data2};
	}
	return {.on = false,
	        .note = message.data1,
	        .velocity = message.kind == Kind::NoteOn ? kDefaultLiftValue : message.data2};
}

/// Whether @p message is a note, or all notes off (a CC 123, the only channel-mode CC the dispatcher passes on).
bool isNoteEvent(const Message& message) {
	return message.kind == Kind::NoteOn || message.kind == Kind::NoteOff
	       || (message.kind == Kind::ControlChange && message.data1 == kAllNotesOffCc);
}

/// The global commands MidiBindings says a control hits, then the sections and session clips the mapping index does.
class FirmwareLookup final : public deluge::control::Lookup {
public:
	explicit FirmwareLookup(deluge::midi::GroupRef from) : from_{from} {}

	void visit(const Control& control, deluge::control::CommandScope scope,
	           deluge::base::function_ref<void(const Target&)> hit) const override {
		const MidiBindings& bindings = midiBindings();
		std::array<bool, deluge::project::kGlobalCommandCount> commands{};
		for (size_t c = 0; c < commands.size(); c++) {
			const auto command = static_cast<GlobalCommand>(c);
			const bool asked = scope == deluge::control::CommandScope::All
			                   || std::ranges::contains(deluge::control::kMomentaryCommands, command);
			commands[c] = asked && bindings.commandAnswers(command, from_.device(), control);
		}
		// Every hit is collected before any acts: a clip toggle can delete clips (a pending overdub) or reach a write
		// that rebuilds the index.
		deluge::midi::IndexedHits hits;
		deluge::midi::mappingIndex().forEachCommand(
		    from_, control, [&](const deluge::midi::IndexedEntry& entry) { hits.push_back(entry); });

		for (size_t c = 0; c < commands.size(); c++) {
			if (commands[c]) {
				hit(deluge::project::CommandBindingTarget{.command = static_cast<GlobalCommand>(c)});
			}
		}
		for (const deluge::midi::IndexedEntry& entry : hits) {
			if (const auto* section = std::get_if<deluge::project::SectionLaunchTarget>(&entry.target)) {
				hit(*section);
			}
			else if (const auto* mute = std::get_if<deluge::project::ClipMuteTarget>(&entry.target)) {
				// A session clip, by its id: a toggle before this one may have taken it out of the list, and a clip
				// no longer there neither acts nor claims
				if (std::ranges::any_of(currentSong->live.clips.session_clips,
				                        [&](const Clip* clip) { return clip->id() == mute->clip_id; })) {
					hit(*mute);
				}
			}
		}
	}

private:
	deluge::midi::GroupRef from_;
};

/// What each part of the app does with a received message, as PlaybackHandler's receive functions did.
class FirmwareReceivers final : public deluge::control::Receivers {
public:
	FirmwareReceivers(deluge::midi::GroupRef from, bool* doingMidiThru) : from_{from}, thru_{doingMidiThru} {}

	bool learn(const Arrival& arrival) override {
		const Message& m = arrival.message;
		// the channel, or the zone the shim found it in, as learn records note-ons and CCs
		const int32_t corz = arrival.zone.value_or(m.channel);
		switch (m.kind) {
		case Kind::NoteOn:
			return getCurrentUI()->noteOnReceivedForMidiLearn(from_, corz, m.data1, m.data2);
		case Kind::ControlChange:
			return getCurrentUI()->ccReceivedForMidiLearn(from_, corz, m.data1, m.data2);
		case Kind::ProgramChange:
			return getCurrentUI()->pcReceivedForMidiLearn(from_, m.channel, m.data1);
		case Kind::PitchBend:
			return getCurrentUI()->pitchBendReceivedForMidiLearn(from_, m.channel, m.data1, m.data2);
		default:
			return false;
		}
	}

	void expression(const Arrival& arrival) override {
		const Message& m = arrival.message;
		switch (m.kind) {
		case Kind::PitchBend:
			from_.group().set_expression_value(
			    m.channel, 0, static_cast<int16_t>((((uint32_t)m.data1 | ((uint32_t)m.data2 << 7)) - 8192) << 2));
			break;
		case Kind::ControlChange:
			from_.group().set_expression_value(m.channel, 1, static_cast<int16_t>((m.data2 - 64) << 9));
			break;
		case Kind::ChannelAftertouch:
			from_.group().set_expression_value(m.channel, 2, static_cast<int16_t>(m.data1 << 8));
			break;
		default:
			break;
		}
	}

	void command(GlobalCommand command, Edge edge, const Control& control) override {
		const auto legacy = static_cast<GlobalMIDICommand>(std::to_underlying(command));
		if (edge == Edge::Press) {
			playbackHandler.midiCommandPressed(legacy, control.number);
		}
		else {
			playbackHandler.midiCommandReleased(legacy, control.number);
		}
	}

	void mapping(const Target& target, Edge edge) override {
		if (edge != Edge::Press) {
			return;
		}
		if (const auto* section = std::get_if<deluge::project::SectionLaunchTarget>(&target)) {
			playbackHandler.midiMappingPressed(*section);
		}
		else if (const auto* mute = std::get_if<deluge::project::ClipMuteTarget>(&target)) {
			playbackHandler.midiMappingPressed(*mute);
		}
	}

	void follow(const Arrival& arrival) override {
		const Message& m = arrival.message;
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
		if (isNoteEvent(m)) {
			const NoteEvent note = noteOf(m);
			midiFollow.noteMessageReceived(from_, note.on, m.channel, note.note, note.velocity, thru_,
			                               shouldRecordNotes(), modelStack);
			return;
		}
		switch (m.kind) {
		case Kind::ControlChange:
			midiFollow.midiCCReceived(from_, m.channel, m.data1, m.data2, thru_, modelStack);
			break;
		case Kind::PitchBend:
			midiFollow.pitchBendReceived(from_, m.channel, m.data1, m.data2, thru_, modelStack);
			break;
		case Kind::ChannelAftertouch:
			midiFollow.aftertouchReceived(from_, m.channel, m.data1, -1, thru_, modelStack);
			break;
		case Kind::PolyAftertouch:
			midiFollow.aftertouchReceived(from_, m.channel, m.data2, m.data1, thru_, modelStack);
			break;
		default:
			break;
		}
	}

	void song_knobs(const Arrival& arrival) override {
		const Message& m = arrival.message;
		deluge::midi::learnedCcToSong(from_, m.channel, m.data1, m.data2);
	}

	void outputs(const Arrival& arrival, bool knobs_may_act) override {
		const Message& m = arrival.message;
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
		for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
			if (isNoteEvent(m)) {
				const NoteEvent note = noteOf(m);
				// Only send if not muted, but let note-offs through always, for safety
				if (!note.on || currentSong->isOutputActiveInArrangement(output)) {
					// Definitely don't record if muted in arrangement
					const bool record = shouldRecordNotes() && currentSong->isOutputActiveInArrangement(output);
					output->offerReceivedNote(modelStack->addTimelineCounter(output->getActiveClip()), from_, note.on,
					                          m.channel, note.note, note.velocity, record, thru_);
				}
				continue;
			}
			switch (m.kind) {
			case Kind::ControlChange:
				// Only an output with an active clip is offered MIDI control, as only it is offered its learned knobs.
				if (output->getActiveClip() != nullptr) {
					if (knobs_may_act) {
						// May move the output onto the take the arrangement records, which its own offer then sees.
						deluge::midi::learnedCcToOutput(*output, from_, m.channel, m.data1, m.data2);
					}
					output->offerReceivedCC(modelStack->addTimelineCounter(output->getActiveClip()), from_, m.channel,
					                        m.data1, m.data2, thru_);
				}
				break;
			case Kind::PitchBend: {
				// A learned knob that hears it takes it from the instrument. It may move the output onto the take the
				// arrangement records, so the stack is set up after.
				const bool usedForParam =
				    knobs_may_act && output->getActiveClip() != nullptr
				    && deluge::midi::learnedPitchBendToOutput(*output, from_, m.channel,
				                                              static_cast<uint16_t>(m.data1 | (m.data2 << 7)));
				if (!usedForParam) {
					output->offerReceivedPitchBend(modelStack->addTimelineCounter(output->getActiveClip()), from_,
					                               m.channel, m.data1, m.data2, thru_);
				}
				break;
			}
			case Kind::ChannelAftertouch:
				output->offerReceivedAftertouch(modelStack->addTimelineCounter(output->getActiveClip()), from_,
				                                m.channel, m.data1, -1, thru_);
				break;
			case Kind::PolyAftertouch:
				output->offerReceivedAftertouch(modelStack->addTimelineCounter(output->getActiveClip()), from_,
				                                m.channel, m.data2, m.data1, thru_);
				break;
			default:
				break;
			}
		}
	}

private:
	/// Whether notes record now, read once per message at the first offer that needs it, as the note handler did.
	bool shouldRecordNotes() {
		if (!should_record_) {
			should_record_ = playbackHandler.shouldRecordNotesNow();
		}
		return *should_record_;
	}

	deluge::midi::GroupRef from_;
	bool* thru_;
	std::optional<bool> should_record_;
};

} // namespace

void PlaybackHandler::dispatchReceivedMidi(deluge::midi::GroupRef from, const deluge::midi::Message& message,
                                           bool* doingMidiThru) {
	const deluge::midi::MpeZones& zones = from.group().zones(deluge::midi::Direction::In);
	const bool allNotesOff = message.kind == Kind::ControlChange && message.data1 == kAllNotesOffCc;
	Arrival arrival{.message = message, .role = ChannelRole::Plain, .zone = std::nullopt};
	if (!message.is_system()) {
		if (const auto zone = zones.zone_of(message.channel)) {
			arrival.zone =
			    *zone == deluge::midi::Zone::Lower ? MIDI_CHANNEL_MPE_LOWER_ZONE : MIDI_CHANNEL_MPE_UPPER_ZONE;
			arrival.role = zones.is_member(message.channel) ? ChannelRole::ZoneMember : ChannelRole::ZoneMaster;
		}
	}
	FirmwareLookup lookup{from};
	FirmwareReceivers receivers{from, allNotesOff ? nullptr : doingMidiThru};
	deluge::control::dispatch(arrival, lookup, receivers);
}

namespace {

/// @brief @p gap samples scaled by the samples-per-tick ratio @p new_time_big / @p old_time_big (both 32.32).
///
/// The product goes through a float: @p new_time_big can be huge, and below about 2 BPM the product overflows even a
/// `uint64_t`. A product of 2^32 or more saturates to `UINT32_MAX`, as the device's float-to-unsigned conversion does;
/// every product below it converts exactly as an unchecked conversion would.
uint32_t scale_timer_tick_gap(uint32_t gap, uint64_t new_time_big, uint64_t old_time_big) {
	const float scaled = (float)gap * new_time_big / old_time_big;
	constexpr float kTwoTo32 = 4294967296.0f;
	return scaled < kTwoTo32 ? static_cast<uint32_t>(scaled) : deluge::base::numeric::kMaxOf<uint32_t>;
}

} // namespace

void PlaybackHandler::adopt_clock(const Song& song) {
	clock_ = deluge::playback::ClockTiming::of(song.settings());
	followed_tick_ = clock_.samples_per_timer_tick_big;
	if (&song == currentSong) {
		currentSong->project.clock_match = 0;
	}
}

void PlaybackHandler::publish_match() {
	if (currentSong != nullptr) {
		currentSong->project.clock_match = clock_.match_adjustment;
	}
}

void PlaybackHandler::follow_settings(const Song& song) {
	if (&song != currentSong) {
		return;
	}
	const deluge::project::SongSettings& settings = song.settings();
	if (settings.samples_per_timer_tick_big != followed_tick_) {
		followed_tick_ = settings.samples_per_timer_tick_big;
		clock_.tempo_from_automation = false;
		play_tick_length(settings.samples_per_timer_tick_big);
		// Synced delays' tapes follow the tempo: their reserves in the delay arena with them
		if (!deluge_in_audio_context() && !deluge::memory::inRenderBlock()) {
			deluge::model::refreshDelayReserves(*currentSong);
		}
	}
	clock_.swing_amount = settings.groove.swing_amount;
	if (settings.groove.swing_interval != clock_.swing_interval) {
		clock_.swing_interval = settings.groove.swing_interval;
		follow_swing_interval();
	}
	if (settings.clock_scale != clock_.clock_scale || settings.sync_scaling.offset_from_bpm != clock_.offset_from_bpm) {
		clock_.clock_scale = settings.clock_scale;
		clock_.offset_from_bpm = settings.sync_scaling.offset_from_bpm;
		if (isExternalClockActive()) {
			// The internal ticks re-sync to the input's; the clock outputs, scaled the other way, need nothing
			resyncInternalTicksToInputTicks(currentSong);
		}
		else if (isInternalClockActive()) {
			if (currentlySendingMIDIOutputClocks()) {
				resyncMIDIClockOutTicksToInternalTicks();
				sendOutPositionViaMIDI(getCurrentInternalTickCount());
			}
			resyncAnalogOutTicksToInternalTicks();
		}
	}
}

void PlaybackHandler::play_automated_tempo(uint64_t samples_per_timer_tick_big) {
	clock_.tempo_from_automation = true;
	play_tick_length(samples_per_timer_tick_big);
}

void PlaybackHandler::end_automated_tempo() {
	if (!clock_.tempo_from_automation) {
		return;
	}
	clock_.tempo_from_automation = false;
	play_tick_length(followed_tick_);
	if (currentSong != nullptr) {
		currentSong->forgetAutomatedTempo(); // the next tick automation plays takes the clock again
	}
}

void PlaybackHandler::play_tick_length(uint64_t samples_per_timer_tick_big) {
	const uint64_t old_tick = clock_.samples_per_timer_tick_big;
	if (isInternalClockActive()) {
		// The gaps to the last and next timer ticks keep their place in the tick
		uint32_t sinceLast = AudioEngine::audioSampleTimer - (uint32_t)(timeLastTimerTickBig >> 32);
		sinceLast = scale_timer_tick_gap(sinceLast, samples_per_timer_tick_big, old_tick);
		timeLastTimerTickBig = (uint64_t)(uint32_t)(AudioEngine::audioSampleTimer - sinceLast) << 32;

		// A next tick the render has not yet actioned lies behind the timer: its gap wraps to nearly 2^32, and a
		// slower tempo saturates it, so the tick lands one sample behind the timer and is actioned at once.
		uint32_t tilNext = (uint32_t)(timeNextTimerTickBig >> 32) - AudioEngine::audioSampleTimer;
		tilNext = scale_timer_tick_gap(tilNext, samples_per_timer_tick_big, old_tick);
		timeNextTimerTickBig = (uint64_t)(AudioEngine::audioSampleTimer + tilNext) << 32;
	}

	clock_.samples_per_timer_tick_big = samples_per_timer_tick_big;
	clock_.inverse_samples_per_timer_tick = deluge::playback::ClockTiming::inverse_of(samples_per_timer_tick_big);

	// Reschedule upcoming swung, MIDI and trigger clock out ticks
	if (isInternalClockActive()) {
		scheduleSwungTickFromInternalClock();
		if (cvEngine.isTriggerClockOutputEnabled()) {
			scheduleTriggerClockOutTick();
		}
		if (currentlySendingMIDIOutputClocks()) {
			scheduleMIDIClockOutTick();
		}
	}
}

void PlaybackHandler::follow_swing_interval() {
	if (!isInternalClockActive()) {
		return;
	}
	int32_t leftShift = 10 - deluge::plugin::index_of(clock_.swing_interval);
	leftShift = std::max(leftShift, 0_i32);
	const uint32_t doubleSwingInterval = 3 << (leftShift);

	// Rejig the timer tick stuff
	const uint64_t currentInternalTick = getCurrentInternalTickCount();
	const uint64_t startOfSwingWindow = currentInternalTick / doubleSwingInterval * doubleSwingInterval;
	if (startOfSwingWindow != lastTimerTickActioned) {
		timeLastTimerTickBig = (uint64_t)getInternalTickTime(startOfSwingWindow) << 32;
		lastTimerTickActioned = startOfSwingWindow;
	}
	scheduleNextTimerTick(doubleSwingInterval);

	// Reschedule all the other stuff
	swungTickScheduled = false;
	scheduleSwungTickFromInternalClock();
	if (currentlySendingMIDIOutputClocks()) {
		midiClockOutTickScheduled = false;
		scheduleMIDIClockOutTick();
	}
	if (cvEngine.isTriggerClockOutputEnabled()) {
		triggerClockOutTickScheduled = false;
		scheduleTriggerClockOutTick();
	}
}
