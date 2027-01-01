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

#pragma once

#include "base/notify/notice_queue.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "playback/clock_timing.h"
#include "project/play_request.h"
#include "runtime/app_loop.h"
import std.compat;
import deluge.midi.device;
import deluge.midi.wire;
#include <etl/string.h>

enum class RecordingMode {
	OFF,
	NORMAL,
	ARRANGEMENT,
};

constexpr int32_t kNumInputTicksForMovingAverage = 24;

#define PLAYBACK_CLOCK_INTERNAL_ACTIVE 1
#define PLAYBACK_CLOCK_EXTERNAL_ACTIVE 2
#define PLAYBACK_SWITCHED_ON 4

#define PLAYBACK_CLOCK_EITHER_ACTIVE (PLAYBACK_CLOCK_INTERNAL_ACTIVE | PLAYBACK_CLOCK_EXTERNAL_ACTIVE)

class Action;
class Clip;
class InstrumentClip;
class Kit;
namespace deluge::project {
struct ClipMuteTarget;
struct SectionLaunchTarget;
} // namespace deluge::project
class NoteRow;
class Song;

constexpr uint16_t metronomeValuesBPM[16] = {
    60, 63, 66, 69, 72, 76, 80, 84, 88, 92, 96, 100, 104, 108, 112, 116,
};

constexpr uint16_t metronomeValueBoundaries[16] = {
    1793, 1709, 1633, 1542, 1490, 1413, 1345, 1282, 1225, 1173, 1125, 1081, 1040, 1002, 967, 934,
};

/// @brief Where a LOOP or LAYER's overdub is made from, when the UI holds a clip for it.
struct LoopSource {
	Clip* held{nullptr};     ///< the session clip held in the song view; none: the current clip
	int32_t held_index{-1};  ///< its index in the session
	void (*used)(){nullptr}; ///< called when @ref held is the clip the overdub is made from
};

class PlaybackHandler {
public:
	PlaybackHandler();
	void midiRoutine();
	void routine();

	/// @brief PLAY: start, or stop, or restart, or switch a playing session into the arrangement.
	/// @param buttonPressLatency The press's latency, which a tempoless record's start takes back.
	/// @param request            What the press asks for: the UI fills it from what is held and open; the engine's own
	///                           presses (a stem export, the stream bench) take the defaults.
	void playButtonPressed(int32_t buttonPressLatency, const deluge::project::PlayRequest& request = {});
	/// @brief The root the UI shows, as a start reads it: what it plays, and which scroll a start from the screen
	/// reads.
	///        The UI sends it whenever its root changes.
	void set_play_target(deluge::project::PlayTarget target) { play_target_ = target; }
	/// @return What the UI last sent: the session's, until it sends one.
	[[nodiscard]] deluge::project::PlayTarget play_target() const { return play_target_; }
	/// @brief Arm or disarm recording. Whether the UI allows it now is the caller's to ask.
	void recordButtonPressed();
	/// @brief Start on the internal clock, playing what the UI's target names (`play_target`).
	/// @param request The start's request: where it begins, and whether it may count in.
	void setupPlaybackUsingInternalClock(const deluge::project::PlayRequest& request = {},
	                                     int32_t buttonPressLatencyForTempolessRecord = 0,
	                                     bool restartingPlayback = false, bool restartingPlaybackAtBeginning = false);
	void setupPlaybackUsingExternalClock(bool switchingFromInternalClock = false, bool fromContinueCommand = false);
	/// @brief [interaction] Set up playback from @p playFromPos with the render's ticks held: the clips are positioned
	///        and may begin recording before any tick reads them. The caller publishes the clock with releaseTicks().
	void setupPlayback(int32_t newPlaybackState, int32_t playFromPos, bool shouldShiftAccordingToClipInstance = true,
	                   int32_t buttonPressLatencyForTempolessRecord = 0);
	void endPlayback();
	/// @brief [render] endPlayback() as the render runs it (the arrangement reaching its end, a launch that stops the
	///        song): the mode stops by PlaybackMode::endPlaybackRendered(), the take it ends is finished at the next
	///        commit, and a song swap it makes is doSongSwapRendered(). The render calls this, not endPlayback(), so
	///        the placement walk reaches none of the interaction tier's side of a stop.
	void endPlaybackRendered();
	void inputTick(bool fromTriggerClock = false, uint32_t time = 0);
	void startMessageReceived();
	void continueMessageReceived();
	void stopMessageReceived();
	void clockMessageReceived(uint32_t time);
	bool isCurrentlyRecording();
	/// A received song position pointer: @p position in MIDI beats (sixteenth notes, 14 bits).
	void positionPointerReceived(uint16_t position);
	void doSongSwap(bool preservePlayPosition = false);
	/// @brief [render] doSongSwap() as an armed launch runs it: the incoming song is positioned by its mode's
	///        resetPlayPosRendered(), and the swap's interaction side is posted (songSwappedOutRendered()).
	void doSongSwapRendered();
	/// @brief Restart playback: from the beginning, or from the screen or the held arranger pad @p request names.
	void forceResetPlayPos(Song* song, bool restartingPlaybackAtBeginning = false,
	                       const deluge::project::PlayRequest& request = {});
	void expectEvent();
	/// @brief [render], or [interaction] with the render held off: bring the next-event schedule forward to the next
	/// swung tick, if one is due. Unlike expectEvent it reaches nothing of the interaction tier's edit path, which the
	/// placement walk cannot tell apart from the render's arm at link time.
	void expectEventRendered();
	void setMidiInClockEnabled(bool newValue);
	int32_t getActualArrangementRecordPos();
	int32_t getArrangementRecordPosAtLastActionedSwungTick();
	/// @brief Action a MIDI command that had to wait: a next-song held back by an input take or a slice once it is
	///        over (a slice is polled every @ref kSlowRetryUs), and an undo or redo unless the card is busy, in which
	///        case it asks for the job's run again in @ref kSlowRetryUs.
	void slowRoutine();
	/// @brief The job slowRoutine() runs on: requested where a command is made to wait.
	deluge::runtime::JobId slowJob{deluge::runtime::kNoJob};
	/// @brief A MIDI next-song arrived during an audio-input take or a slice: @ref slowRoutine loads it once that is
	///        over.
	bool nextSongPending_{false};
	/// @brief Forget a held next-song: the user is replacing the song it was to follow (a song load or a clear).
	///        `main` loads a NEXT_SONG at once, so one never outlives the song it arrived over.
	void dropHeldNextSong() { nextSongPending_ = false; }
	/// @brief Hold a MIDI next song behind an input take or a slice, as the command does: @ref slowRoutine loads it
	///        once that is over. @return Whether it was held.
	bool holdNextSongIfBusy();
	/// @brief How soon a command held back by a busy card is tried again, in µs.
	static constexpr deluge::runtime::Micros kSlowRetryUs = 1'000;
	void scheduleSwungTickFromExternalClock();
	int32_t getNumSwungTicksInSinceLastTimerTick(uint32_t* timeRemainder = nullptr);
	int32_t getNumSwungTicksInSinceLastActionedSwungTick(uint32_t* timeRemainder = nullptr);
	int64_t getActualSwungTickCount(uint32_t* timeRemainder = nullptr);
	int64_t getCurrentInternalTickCount(uint32_t* remainder = nullptr);
	void scheduleSwungTick();
	int32_t getInternalTickTime(int64_t internalTickCount);
	void scheduleTriggerClockOutTick();
	void scheduleMIDIClockOutTick();
	void scheduleNextTimerTick(uint32_t doubleSwingInterval);

	// MIDI-clock-out ticks
	bool midiClockOutTickScheduled{};
	uint32_t timeNextMIDIClockOutTick{};
	int64_t lastMIDIClockOutTickDone{};
	// audioSampleTimer when we last actually sent a MIDI clock out tick. Used to rate-limit emission under external
	// clock so a backlog of buffered input clocks (e.g. drained after a blocking song load/save) can't burst out.
	uint32_t timeLastMIDIClockOutTickSent{};

	// Playback
	uint8_t playbackState;
	bool usingAnalogClockInput{}; // Value is only valid if usingInternalClock is false
	RecordingMode recording;
	bool ignoringMidiClockInput{};

	int32_t posToNextContinuePlaybackFrom; // This will then have 1 subtracted from it when actually physically set
	uint32_t timeLastMIDIStartOrContinueMessageSent;

	// Timer ticks
	int64_t lastTimerTickActioned{};  // Not valid while playback being set up
	int64_t nextTimerTickScheduled{}; // *Yes* valid while (internal clock) playback being set up. Will be zero during
	                                  // that time
	uint64_t timeNextTimerTickBig{};  // Not valid while playback being set up
	uint64_t timeLastTimerTickBig{};  // Not valid while playback being set up

	// Input ticks
	uint32_t timeLastInputTicks[kNumInputTicksForMovingAverage]{};
	uint32_t timePerInputTickMovingAverage{}; // 0 means that a default will be set the first time it's used
	uint8_t numInputTickTimesCounted{};

	bool tempoMagnitudeMatchingActiveNow{};
	// unsigned long timeFirstInputTick; // First tick received for current tally
	unsigned long
	    timeVeryFirstInputTick{}; // Very first tick received in playback. Only used for tempo magnitude matching
	int64_t lastInputTickReceived{};
	unsigned long targetedTimePerInputTick{};

	// Swung ticks
	bool swungTickScheduled{};
	uint32_t scheduledSwungTickTime{};
	// Now, swung ticks are only "actioned" in the following circumstances:
	// - A note starts or ends
	// - Automation event
	// - A clip loops
	// - A "launch" event
	// - Start of playback, including if count-in ends
	int64_t lastSwungTickActioned{}; // Will be set to a phony-ish "0" while playback being set up
	// True between setupPlayback() and the first actionSwungTick(): tick 0 is due but hasn't been actioned yet, so a
	// swungTicksTilNextEvent of 0 legitimately means "action tick 0" rather than "re-action the current tick".
	bool firstSwungTickPending{};

	// Trigger-clock-out ticks
	bool triggerClockOutTickScheduled{};
	uint32_t timeNextTriggerClockOutTick{};
	int64_t lastTriggerClockOutTickDone{};
	// audioSampleTimer when we last actually sent an analog/trigger clock out tick. Used to rate-limit emission under
	// external clock so a backlog of buffered input clocks (e.g. drained after a blocking song load/save) can't burst
	// out. See timeLastMIDIClockOutTickSent and issue #3587.
	uint32_t timeLastTriggerClockOutTickSent{};

	uint32_t analogOutTicksPPQN; // Relative to the "external world", which also means relative to the displayed tempo
	uint32_t analogInTicksPPQN;
	uint32_t timeLastAnalogClockInputRisingEdge{};
	bool analogClockInputAutoStart;

	bool songSwapShouldPreserveTempo{};

	// User options
	bool metronomeOn;
	bool midiOutClockEnabled;
	bool midiInClockEnabled;
	bool tempoMagnitudeMatchingEnabled;
	uint8_t countInBars;

	int32_t swungTicksTilNextEvent{};

	int32_t ticksLeftInCountIn{};
	int32_t currentVisualCountForCountIn;

	/// @brief The digit the count-in wants shown, or 0 for "no count-in".
	///
	/// Raised as a fact (Dirty::PlaybackState) from the tick tree; the UI tick owns the popup. [any]
	/// @return Current count-in digit, or 0 when no count-in is active.
	int32_t count_in_visual() const { return currentVisualCountForCountIn; }

	/// @brief Whether a count-in is currently in progress.
	/// @return True while ticks remain in the count-in.
	bool count_in_active() const { return ticksLeftInCountIn > 0; }

	int32_t metronomeOffset{};

	void setLedStates();
	/// @brief Whether a run of tempo taps is in progress: a tap was made and the run has not yet ended 1100 ms after
	///        its last tap.
	bool tapping() const { return tapTempoNumPresses != 0; }
	/// @brief The taps made in the run in progress; 0 when none.
	uint16_t tap_presses() const { return tapTempoNumPresses; }
	/// @brief Ends the run of taps once its deadline has passed, otherwise asks for the next check. @ref slowRoutine
	///        runs it.
	void endTapTempoRunWhenDue();
	void reassessInputTickScaling();
	void resyncInternalTicksToInputTicks(Song* song);
	/// @brief Whether notes played now are recorded: a clock runs, recording is on, the UI allows it, no stem export
	///        runs, and a count-in is no more than 100 ms from its end. [interaction]
	bool shouldRecordNotesNow();
	/// @brief The UI's decision that notes may record now: false while a UI mode is up that no recording is meant
	///        for (the UI sends it each time the mode changes). True until a UI says otherwise: with no UI there is
	///        no mode.
	void set_note_recording_allowed(bool allowed) { note_recording_allowed_ = allowed; }
	/// @return The UI's last decision, true before it sends one.
	[[nodiscard]] bool note_recording_allowed() const { return note_recording_allowed_; }
	/// @brief Switches record off from the record button, the stop, a loop command's exit or an aborted audio take: it
	///        ends the recording pass, so a take armed again is one of its own.  [interaction] [audio]
	void switch_recording_off();
	void stopAnyRecording();
	uint32_t getTimePerInternalTick();
	uint64_t getTimePerInternalTickBig();
	float getTimePerInternalTickFloat();
	uint32_t getTimePerInternalTickInverse(bool getStickyValue = false);
	void tapTempoButtonPress(bool useNormalTapTempoBehaviour);
	void doTriggerClockOutTick();
	void doMIDIClockOutTick();
	void resyncAnalogOutTicksToInternalTicks();
	void resyncMIDIClockOutTicksToInternalTicks();
	void analogClockRisingEdge(uint32_t time);
	void toggleMetronomeStatus();
	void commandDisplayTempo();
	void setMidiOutClockMode(bool newValue);
	/// @brief Hand a received channel-voice message to the MIDI dispatcher
	/// (deluge::host::midi::control::dispatch), which decides what hears it: MIDI learn, MPE expression, the global
	/// commands and the song's section and clip mappings (as MidiBindings and the mapping index match them), MIDI
	/// follow, the song's learned knobs and the outputs.
	/// @param from          The group the message arrived on.
	/// @param message       The message; a CC 123 at 0 is all notes off, other channel-mode CCs reach nothing.
	/// @param doingMidiThru Cleared by a receiver that wants the message not passed through (all notes off passes
	///                      none).
	void dispatchReceivedMidi(deluge::midi::GroupRef from, const deluge::midi::Message& message, bool* doingMidiThru);
	/// @name The engine's half of the global MIDI commands
	/// The UI's receivers (`host::midi::control::UiReceivers`) decide whether a command acts, and call these when it
	/// does.
	/// @{
	/// @brief PLAY by MIDI: start or stop playback with the MIDI key latency.
	/// @param request What the UI's held controls ask of the press, as for the PLAY button.
	void midiPlay(const deluge::project::PlayRequest& request);
	/// @brief PLAYBACK_RESTART: back to the start, unless the arrangement records.
	void midiRestart();
	/// @brief UNDO or REDO: pend it for the slow routine, which runs it when the card is free.
	/// @param redo Redo rather than undo.
	void midiRequestReversion(bool redo);
	/// @brief NEXT_SONG: load the next song, or hold it until the card is free.
	void midiNextSong();
	/// @}
	/// @brief A section's launch pressed by received MIDI: the section is armed (from the arrangement, the session
	/// first).
	/// @param target The section.
	void midiMappingPressed(const deluge::project::SectionLaunchTarget& target);
	/// @brief A session clip's mute pressed by received MIDI: the clip is toggled (from the arrangement, the session
	/// first).
	/// @param target The clip.
	void midiMappingPressed(const deluge::project::ClipMuteTarget& target, bool immediate);
	/// @brief The LOOP or LAYER command, once the UI has let it by.
	/// @param overdubNature Normal or continuous layering.
	/// @param source        The clip the UI holds, if any.
	/// @param request       What a start it makes asks for, as the UI's PLAY would.
	void loopCommand(OverDubType overdubNature, const LoopSource& source = {},
	                 const deluge::project::PlayRequest& request = {});
	void grabTempoFromClip(Clip* clip);
	int32_t getTimeLeftInCountIn();

	float calculateBPM(float timePerInternalTick);
	float getTempoBPMAtArrangementPos(int32_t pos);
	void getTempoParamsAtArrangementPos(int32_t pos, int32_t* magnitude, int8_t* whichValue);
	void switchToArrangement();
	/// @brief [render] switchToArrangement() as a launch event runs it: the session ends by its render form
	///        (Session::endPlaybackRendered()) and the arrangement starts by resetPlayPosRendered().
	void switchToArrangementRendered();
	void switchToSession();
	/// @param request Where playback starts again: the UI's request, when a UI command ended the record.
	void finishTempolessRecording(bool startPlaybackAgain, int32_t buttonLatencyForTempolessRecord,
	                              bool shouldExitRecordMode = true, const deluge::project::PlayRequest& request = {});

	int32_t arrangementPosToStartAtOnSwitch{};

	bool stopOutputRecordingAtLoopEnd;

	void actionTimerTick();
	void actionTimerTickPart2();
	void actionSwungTick();
	void scheduleSwungTickFromInternalClock();
	bool currentlySendingMIDIOutputClocks();

	inline bool isExternalClockActive() { return (playbackState & PLAYBACK_CLOCK_EXTERNAL_ACTIVE); }
	inline bool isInternalClockActive() { return (playbackState & PLAYBACK_CLOCK_INTERNAL_ACTIVE); }
	inline bool isEitherClockActive() { return (playbackState & PLAYBACK_CLOCK_EITHER_ACTIVE); }
	/// @brief [render] Whether a playback being set up holds the render's ticks back.
	[[nodiscard]] bool ticksHeld() const { return ticksHeld_; }

	// TEMPO encoder commands
	void commandDisplaySwingAmount();
	void commandEditSwingAmount(int8_t offset);
	void commandDisplaySwingInterval();
	void commandEditSwingInterval(int8_t offset);
	void commandNudgeClock(int8_t offset);
	void commandEditClockOutScale(int8_t offset);
	void commandEditTempoCoarse(int8_t offset);
	void commandEditTempoFine(int8_t offset);
	void commandDisplayTempo(int8_t offset);
	void commandClearTempoAutomation();
	/// @brief A tempo-encoder turn held with TAP TEMPO: the swing popup, then the interval in it.
	/// @param offset The turn as the encoder gave it.
	void turnSwingInterval(int8_t offset);
	/// @brief A tempo-encoder turn held with SHIFT: the swing popup, then the amount in it.
	/// @param offset The turn, -1 or 1.
	void turnSwingAmount(int8_t offset);
	/// @brief A plain tempo-encoder turn.
	/// @param offset The turn, -1 or 1.
	/// @param fine Edit in whole BPM rather than the coarse scale.
	/// @param song_screen The screen is the session view or the arranger's song screen.
	void turnTempo(int8_t offset, bool fine, bool song_screen);

	void getTempoStringForOLED(float tempoBPM, etl::istring& buffer);

	float calculateBPMForDisplay();

	/// @return What the clock plays (clock_timing.h): read by the render in place of the song's settings.
	[[nodiscard]] const deluge::playback::ClockTiming& clock() const { return clock_; }
	/// @brief [interaction] The clock plays @p song's settings as set, nothing playing on its own: a song made current.
	void adopt_clock(const Song& song);
	/// @brief [audio] [interaction] The clock plays @p clock: a song swap's, which writes no model (the swap's
	///        interaction side publishes the match, publish_match()).
	void adopt_clock(const deluge::playback::ClockTiming& clock);
	/// The clock's match, published on the current song's model for what shows.
	void publish_match();
	/// @brief [interaction] The clock follows the current song's settings where they differ from what it follows:
	///        the set tempo (ending automation's), the clock scale and sync offset (resyncing the ticks they scale),
	///        and the swing. An external clock's match stays.
	void follow_settings(const Song& song);
	/// @brief [render] Tempo automation plays @p samples_per_timer_tick_big: the clock alone, the settings untouched.
	void play_automated_tempo(uint64_t samples_per_timer_tick_big);
	/// @brief [interaction] Tempo automation stops playing: the set tempo plays again.
	void end_automated_tempo();
	/// @brief [interaction] A loop recorded with no tempo sets the tempo from its length, in the take's step.
	/// @return The loop's length in ticks.
	uint32_t setTempoFromAudioClipLength(uint64_t loopLengthSamples);

private:
	/// The bodies of endPlayback(), doSongSwap() and switchToArrangement(): @p kRendered for the render's forms, which
	/// call only render forms in turn.
	template <bool kRendered>
	void endPlaybackOn();
	template <bool kRendered>
	void doSongSwapOn(bool preservePlayPosition);
	template <bool kRendered>
	void switchToArrangementOn();
	bool note_recording_allowed_ = true; ///< The UI's decision: see set_note_recording_allowed().
	/// What the clock plays.
	deluge::playback::ClockTiming clock_;
	/// The set tempo the clock last followed: a settings write that leaves it plays on automation's.
	uint64_t followed_tick_{uint64_t{1} << 32};
	/// @brief The clock plays @p samples_per_timer_tick_big: the gaps to the last and next timer ticks rescale while
	///        the internal clock plays, and the swung and clock-out ticks are scheduled again.
	void play_tick_length(uint64_t samples_per_timer_tick_big);
	/// @brief The internal clock's timer ticks are laid out again for a changed swing interval.
	void follow_swing_interval();
	/// The swing readout the tempo encoder raised: a turn while it is up edits the swing it shows.
	deluge::base::notify::PopupToken swing_popup_ = 0;
	/// The tempo readout the tempo encoder raised: a turn while it is up edits the tempo.
	deluge::base::notify::PopupToken tempo_popup_ = 0;
	uint32_t timerTicksToOutputTicks(uint32_t timerTicks);
	/// @brief [interaction] Publish the clock setupPlayback() held: the internal clock's first tick is due now, and the
	///        render ticks from its next block.
	void releaseTicks();
	/// @brief [render] or [interaction] Hold the render's ticks while a switch moves the playhead in steps that run
	///        outside a section between them (a mode switch, a song swap); resumeTicks() lets them run again, catching
	///        up any that fell due.
	/// @return Whether they were held already: what resumeTicks() restores.
	bool holdTicks();
	/// @brief [render] or [interaction] End the hold holdTicks() began.
	/// @param wasHeld What that holdTicks() returned: a hold within another keeps the outer one.
	void resumeTicks(bool wasHeld);

	/// [interaction] -> [render] Set while setupPlayback() positions the clips, cleared when the clock is published;
	/// written only with the render held off.
	bool ticksHeld_ = false;
	/// @brief [render] or [interaction] Bring the next-event schedule forward to the next swung tick, if one is due.
	void scheduleNextEvent();
	/// @brief [interaction] A hold of the ticks begins: when, for the span reported when they resume.
	void noteTicksHeld();
	/// @brief [interaction] The ticks resume: record how long they were held.
	void noteTicksResumed();
#if ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
	/// When the ticks were last held from the interaction tier, in the spans' µs; 0 when not held, or held by the
	/// render.
	uint64_t ticksHeldSinceUs_ = 0;
#endif

	// These are all only relevant while playing synced.
	uint32_t timePerInternalTickMovingAverage{};        // Recalculated every ~24 clocks
	uint32_t veryCurrentTimePerInternalTickInverse{};   // Recalculated at every received clock message
	uint32_t stickyCurrentTimePerInternalTickInverse{}; // Moving average kinda thing
	uint32_t lowpassedTimePerInternalTick{};
	uint32_t slowpassedTimePerInternalTick{};
	uint32_t stickyTimePerInternalTick{};

	uint16_t tapTempoNumPresses;
	uint32_t tapTempoFirstPressTime{};
	/// @brief The sample time a run of taps ends at if no tap comes sooner: @ref kTapTempoRunSamples after the last.
	uint32_t tapTempoRunEndsAt_{};
	/// @brief How long a run of taps lasts after its last tap: 1100 ms at 44 samples a ms, the rate the UI timer
	///        counted it at.
	static constexpr int32_t kTapTempoSamplesPerMs = 44;
	static constexpr int32_t kTapTempoRunSamples = 1100 * kTapTempoSamplesPerMs;
	/// @brief Asks for @ref slowRoutine to run again when @p remainingSamples of the sample clock have passed.
	void askForTapTempoCheck(int32_t remainingSamples);

	int32_t numOutputClocksWaitingToBeSent{};
	int32_t numInputTicksToSkip{};
	uint32_t skipAnalogClocks;
	uint32_t skipMidiClocks;

	void resetTimePerInternalTickMovingAverage();
	void getCurrentTempoParams(int32_t* magnitude, int8_t* whichValue);
	void getTempoParamsFromTimePer(uint64_t timePer, int32_t* magnitude, int8_t* whichValue);
	void displayTempoFromParams(int32_t magnitude, int8_t whichValue);
	void displayTempoBPM(float tempoBPM);
	void getAnalogOutTicksToInternalTicksRatio(uint32_t* internalTicksPer, uint32_t* analogOutTicksPer);
	void getMIDIClockOutTicksToInternalTicksRatio(uint32_t* internalTicksPer, uint32_t* midiClockOutTicksPer);
	void getInternalTicksToInputTicksRatio(uint32_t* inputTicksPer, uint32_t* internalTicksPer);
	void sendOutPositionViaMIDI(int32_t pos, bool outputClocksWereSwitchedOff = false);
	// void scheduleNextTimerTick();
	bool startIgnoringMidiClockInputIfNecessary();
	void decideOnCurrentPlaybackMode();
	float getCurrentInternalTickFloatFollowingExternalClock();
	void scheduleTriggerClockOutTickParamsKnown(uint32_t analogOutTicksPer, uint64_t fractionLastTimerTick,
	                                            uint64_t fractionNextAnalogOutTick);
	void scheduleTriggerClockOutTickFromExternalClock();
	void scheduleMIDIClockOutTickParamsKnown(uint32_t midiClockOutTicksPer, uint64_t fractionLastTimerTick,
	                                         uint64_t fractionNextMIDIClockOutTick);
	void scheduleMIDIClockOutTickFromExternalClock();
	/// The root the UI last sent (`set_play_target`).
	deluge::project::PlayTarget play_target_{};
};

extern PlaybackHandler playbackHandler;
