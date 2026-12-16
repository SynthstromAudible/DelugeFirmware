/*
 * Copyright (c) 2024 Sean Ditny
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

#include "processing/stem_export/stem_export.h"
#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "deluge_storage_resource.h"
#include "extern.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "io/file.hpp"
#include "libdeluge/channel.h"
#include "libdeluge/file_bytes.h"
#include "libdeluge/file_io.h"
#include "libdeluge/file_stream.h"
#include "libdeluge/streaming_loader.h" // deluge_streaming_request_drain
#include "libdeluge/types.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_target.h"
#include "model/sample/recorder_write_policy.h"
#include "model/sample/sample_recorder.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "music/scales.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/recording/foreground_recording.h"
#include "processing/stem_export/stem_search_policy.h"
#include "runtime/app_loop.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/byte_channel.h"
#include "storage/existence_policy.h"
#include "storage/storage_manager.h"
#include "util/boot.h"
#include "util/etl_string.h"
#include "util/functions.h"
#include "util/misc.h"
#include "util/notify.h"
#include "util/string.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <etl/string.h>
#include <iterator>
#include <libdeluge/scheduler.h>
#include <new>
#include <string.h>

using namespace deluge;
using namespace gui;

StemExport stemExport{};

/// How many audio blocks one offline pass renders before returning to the run loop.
///
/// Offline export has no audio tier driving the audio routine, so the pass drives it directly - routing
/// each block back through the audio tier instead would cap a headless render at about realtime.
/// Batching keeps that direct-drive throughput while still letting go often enough for the fill task,
/// the UI, and a cancellation to get a look in. A pass also stops early the moment the loader queue has
/// work, so this bound only matters while nothing needs filling.
constexpr int32_t kOfflineBlocksPerPass = 2048;

StemExport::StemExport() {
	currentStemExportType = StemExportType::CLIP;
	processStarted = false;
	stopRecording = false;

	highestUsedStemFolderNumber = -1;
	wavFileNameForStemExportSet = false;

	numStemsExported = 0;
	totalNumStemsToExport = 0;

	loopLengthToStopStemExport = 0;
	loopEndPointInSamplesForAudioFile = 0;
	drumExportTotalNumClips = 0;
	exportAwaitingDrain = false;

	allowNormalization = false;
	allowNormalizationForDrums = true;
	exportToSilence = true;
	includeSongFX = false;
	includeKitFX = false;
	renderOffline = true;
	exportMixdown = false;

	timePlaybackStopped = 0xFFFFFFFF;
	timeThereWasLastSomeActivity = 0xFFFFFFFF;

	lastFolderNameForStemExport.clear();
	lastExportFolderPath.clear();
}

/// Starts the stem export process: sets up UI mode and timer, prepares instruments/clips/kit rows for
/// exporting, and returns immediately. Everything after this runs a step at a time from
/// exportRoutine(), so the launching menu handler is free the moment this returns - and, more to the
/// point, the UI keeps running for the whole export, which is what lets the user cancel it.
void StemExport::startStemExportProcess(StemExportType stemExportType) {
	// in case playback is active when you start stem export, stop it.
	stopPlayback();

	currentStemExportType = stemExportType;
	processStarted = true;

	// exit save UI mode and turn off save button LED
	exitUIMode(UI_MODE_HOLDING_SAVE_BUTTON);
	indicator_leds::setLedState(IndicatorLED::SAVE, false);

	// sets up the recording mode
	playbackHandler.recordButtonPressed();

	// enter stem export UI mode to prevent other actions from taking place while exporting stems
	// restart file numbering for stem export
	audioFileManager.highestUsedAudioRecordingNumber[util::to_underlying(AudioRecordingFolder::STEMS)] = -1;
	enterUIMode(UI_MODE_STEM_EXPORT);
	indicator_leds::blinkLed(IndicatorLED::BACK);

	exportTotal = prepareElements();

	// MIXDOWN records every unmuted output together, so it walks a single element however many outputs
	// prepareElements() counted - but that count is still what the teardown restores.
	int32_t elementCount = (currentStemExportType == StemExportType::MIXDOWN) ? 1 : exportTotal;
	exportIndex = (exportTotal != 0 && totalNumStemsToExport != 0) ? elementCount - 1 : -1;

	exportPhase = ExportPhase::NEXT_ELEMENT;
	deluge::runtime::appLoop.request(jobId);
}

void StemExport::exportRoutine() {
	// A new run: the in-run guard counts only this run's pumps. Across runs the time bound decides.
	stemSearchPumps_ = 0;
	switch (exportPhase) {
	case ExportPhase::NONE:
		return;

	case ExportPhase::NEXT_ELEMENT:
		startNextElement();
		break;

	case ExportPhase::AWAIT_ELEMENT:
		driveElement();
		break;

	case ExportPhase::FINISH:
		finishExport();
		break;
	}
	armNextRun();
}

void StemExport::armNextRun() {
	using deluge::runtime::appLoop;
	if (exportPhase == ExportPhase::NONE) {
		return;
	}
	if (exportPhase != ExportPhase::AWAIT_ELEMENT) {
		appLoop.request(jobId);
		return;
	}
	const uint64_t now = deluge::runtime::nowUs();
	if (!renderOffline) {
		appLoop.requestAt(jobId, now + kLiveRecheckUs);
		return;
	}
	const CardHold hold = cardHold();
	if (!exportAwaitingDrain && hold != CardHold::WaitsOnCard) {
		// NotHeld: the batch is spent, render on. MovesOn: the recorder's next card tick moves on by itself, and no
		// answer will wake the job for it.
		appLoop.request(jobId);
		return;
	}
	// Each wait below is answered by a DELUGE_WAKE_STORAGE. The time is the run that looks again without one.
	uint64_t next = deluge::runtime::kNever;
	if (stemSearchActive_) {
		// The stem-folder search, on the byte channel. A refused request is asked again after kRefusedRecheckUs, since
		// an answer that ages out of the channel raises no wake; past the search's own bound the run gives it up.
		next = std::min(stemSearchStall_.deadlineUs(), now + deluge::storage::bytes::kRefusedRecheckUs);
	}
	else if (hold == CardHold::WaitsOnCard) {
		// The recorder's card work. Every answer wakes the job, but the "audio slow" job drives the same card routine
		// on its own gap, and a take it fails at the recorder's stall bound settles without a wake: look again then.
		next = now + deluge::storage::kMaxUnproductiveUs;
	}
	if (exportAwaitingDrain) {
		// Parked at the drain point. The loader wakes the app only on a whole drain: ask for the drain again soon.
		next = std::min(next, now + kDrainRecheckUs);
	}
	appLoop.requestAt(jobId, next);
}

void StemExport::startNextElement() {
	// Cancelled, or nothing left to walk.
	if (exportIndex < 0 || !isUIModeActive(UI_MODE_STEM_EXPORT)) {
		exportPhase = ExportPhase::FINISH;
		return;
	}

	if (fetchElement(exportIndex, exportElement) && startElement(exportIndex, exportElement)) {
		exportAwaitingDrain = false;
		exportPhase = ExportPhase::AWAIT_ELEMENT;
		return;
	}

	// Empty slot, or a stem that is skipped (or the export was aborted while starting it - the phase
	// above catches that on the next pass, from the UI mode).
	exportIndex--;
	exportPhase = ExportPhase::NEXT_ELEMENT;
}

/// One pass of the wait an element's recording needs.
///
/// Live, there is nothing to do but look: the audio tier is already running the audio routine, and the
/// app loop's own jobs already run playback and the recorder. Offline there is nothing driving them, so
/// this drives them itself - but in a BOUNDED batch, returning to the run loop either when the batch is
/// spent or as soon as the loader queue has work, since the fill task that serves it only runs once we
/// let go.
void StemExport::driveElement() {
	// elementFinished() is NOT a pure predicate - it drives stopOutputRecording(), which is what
	// eventually ends the recording. It must be evaluated exactly once per render iteration: asking a
	// second time to decide whether the element is done cost the render one 32-frame block, which is
	// 192 bytes of a fixture's WAV and a failed golden.
	bool finished = false;

	if (renderOffline) {
		for (int32_t i = 0; i < kOfflineBlocksPerPass; i++) {
			if (!exportAwaitingDrain) {
				finished = elementFinished();
				if (finished) {
					break;
				}
				AudioEngine::routine();
				exportAwaitingDrain = true;
			}

			// The drain point: ask whether the loader queue has emptied and, if not, return, resuming at
			// this same point next pass. Keeping it between the audio routine and the slow routines is
			// not cosmetic - it is what makes the render come out bit-identical.
			if (!deluge_streaming_queue_drained()) {
				deluge_streaming_request_drain();
				break;
			}
			exportAwaitingDrain = false;

			AudioEngine::slowRoutine();
			deluge::recording::slowRoutine();
			// Rendering on while the export waits on the card only buffers more audio in RAM: end the batch here,
			// between two whole render iterations, and resume once the channel has answered.
			if (cardHold() != CardHold::NotHeld) {
				break;
			}
		}
	}
	else {
		// Live: the audio tier is already running the audio routine, and the app loop's own jobs
		// already run playback and the recorder, so all this pass does is take that one look.
		finished = elementFinished();
	}

	if (finished) {
		finishElement(exportElement);
		exportIndex--;
		exportPhase = ExportPhase::NEXT_ELEMENT;
		return;
	}

	// Cancelled mid-element: stop walking and tear down.
	if (!isUIModeActive(UI_MODE_STEM_EXPORT)) {
		exportPhase = ExportPhase::FINISH;
		return;
	}

	exportPhase = ExportPhase::AWAIT_ELEMENT;
}

StemExport::CardHold StemExport::cardHold() const {
	if (stemSearchActive_) {
		return CardHold::WaitsOnCard;
	}
	const SampleRecorder* recorder = AudioEngine::foregroundRecorder();
	if (recorder == nullptr || recorder->hadCardError || recorder->settled()) {
		return CardHold::NotHeld;
	}
	const bool captureOver =
	    recorder->status.load(std::memory_order_acquire) >= RecorderStatus::FINISHED_CAPTURING_BUT_STILL_WRITING;
	const int32_t owed =
	    recorder->currentRecordClusterIndex.load(std::memory_order_acquire) - recorder->firstUnwrittenClusterIndex;
	if (!captureOver && owed <= kMaxOwedClusters) {
		return CardHold::NotHeld;
	}
	return recorder->waitsOnChannel() ? CardHold::WaitsOnCard : CardHold::MovesOn;
}

void StemExport::finishExport() {
	restoreElements(exportTotal);

	// if process wasn't cancelled, then we got here because we finished
	// exporting all the stems, so let's finish up
	if (isUIModeActive(UI_MODE_STEM_EXPORT)) {
		finishStemExportProcess(currentStemExportType, exportTotal);
	}
	else {
		processStarted = false;
		updateScrollPosition(currentStemExportType, exportTotal);
	}

	// turn off recording if it's still on
	if (playbackHandler.recording != RecordingMode::OFF) {
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.setLedStates();
	}

	// re-render UI because view scroll positions and mute statuses will have been updated
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);

	exportPhase = ExportPhase::NONE;
}

/// Stop stem export process
void StemExport::stopStemExportProcess() {
	abortStemExportProcess(deluge::l10n::String::STRING_FOR_STOP_EXPORT_STEMS);
}

/// Stop stem export process, telling the user why it couldn't continue
void StemExport::abortStemExportProcess(deluge::l10n::String reason) {
	exitUIMode(UI_MODE_STEM_EXPORT);
	stopPlayback();
	highestUsedStemFolderNumber++;
	// `reason` is already an l10n id, so raise it as one: the notice carries the id and the drain
	// looks the text up, instead of copying a resolved string into the notice's fixed text buffer.
	deluge::base::notify::notice(reason);
	indicator_leds::setLedState(IndicatorLED::BACK, false);
	// The export sees the cancel on its next run, wherever it is parked.
	deluge::runtime::appLoop.request(jobId);
}

/// Simulate pressing record and play in order to trigger resampling of out output that ends when loop ends
void StemExport::startOutputRecordingUntilLoopEndAndSilence() {
	timePlaybackStopped = 0xFFFFFFFF;
	timeThereWasLastSomeActivity = 0xFFFFFFFF;
	playbackHandler.playButtonPressed(kInternalButtonPressLatency);
	if (playbackHandler.isEitherClockActive()) {
		// default - record the MIX (before SongFX)
		AudioInputChannel channel = AudioInputChannel::MIX;
		// if we want to record stems with SongFX
		if (includeSongFX) {
			// special input channel for offline rendering
			if (renderOffline) {
				channel = AudioInputChannel::OFFLINE_OUTPUT;
			}
			// record output for live rendering
			else {
				channel = AudioInputChannel::OUTPUT;
			}
		}
		bool normalization =
		    currentStemExportType == StemExportType::DRUM ? allowNormalizationForDrums : allowNormalization;
		deluge::recording::beginOutputRecording(AudioRecordingFolder::STEMS, channel, writeLoopEndPos(), normalization);
		if (AudioEngine::foregroundRecordingSource() > AudioInputChannel::NONE) {
			stopRecording = true;
		}
	}
}

/// simulate pressing play
void StemExport::stopPlayback() {
	if (playbackHandler.isEitherClockActive()) {
		playbackHandler.playButtonPressed(kInternalButtonPressLatency);
	}
}

/// simulate pressing record
void StemExport::stopOutputRecording() {
	// if playback has stopped and recording mode is off, it means we either cancelled the export or reached loop end
	// which means we can check whether to end the recording and export the audio
	// note: recording mode is set to off by PlaybackHandler::endPlayback()
	if (!playbackHandler.isEitherClockActive() && playbackHandler.recording == RecordingMode::OFF) {
		// if silence is found and you are currently resampling, stop recording soon
		// if not exporting to silence, stop recording soon
		// if you cancelled stem export and exited out of UI mode, stop recording soon
		if (!isUIModeActive(UI_MODE_STEM_EXPORT) || !exportToSilence || (exportToSilence && checkForSilence())) {
			deluge::recording::endRecordingSoon();
			stopRecording = false;
		}
	}
}

/// if we're exporting clip stems in song or inside a clip (e.g. not arrangement tracks)
/// we want to export up to length of the longest sequence in the clip (clip or note row loop length)
/// when we reach longest loop length, we stop playback and allow recording to continue until silence
bool StemExport::checkForLoopEnd() {
	if (processStarted && currentStemExportType != StemExportType::TRACK) {
		int32_t currentPos =
		    playbackHandler.lastSwungTickActioned + playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();

		/* For debugging in case this stops working
		    etl::string<40> popupMsg;
		    popupMsg.append("Current Pos: ");
		    deluge::string::appendInt(popupMsg, currentPos);
		    popupMsg.append("/n");
		    popupMsg.append("Length: ");
		    deluge::string::appendInt(popupMsg, loopLength);
		    (void)deluge::base::notify::notice_popup(popupMsg.c_str(), 0, false);
		*/

		if (currentPos == loopLengthToStopStemExport) {
			// this will stop playback and set playbackHandler.recording to RecordingMode::OFF
			// enabling StemExport::stopOutputRecording() to check if it should end the recording
			playbackHandler.endPlayback();
			return true;
		}
	}
	return false;
}

/// we want to check for 12 seconds of silence so we can stop recording
/// if we don't find silence after 60 seconds, stop recording
bool StemExport::checkForSilence() {
	// if this is the first time we are checking for silence, it means we just stopped playback
	// so save this time so we can keep track of how long we've been checking for silence
	if (timePlaybackStopped == 0xFFFFFFFF) {
		timePlaybackStopped = AudioEngine::audioSampleTimer;
		timeThereWasLastSomeActivity = AudioEngine::audioSampleTimer;
	}

	// have we been checking for silence for 60 seconds or longer? then stop recording
	if ((uint32_t)(AudioEngine::audioSampleTimer - timePlaybackStopped) >= (kSampleRate * 60)) {
		return true;
	}

	// get current level to check for silence
	float approxRMSLevel = std::max(AudioEngine::approxRMSLevel.l, AudioEngine::approxRMSLevel.r);
	if (approxRMSLevel < 9) {
		// has 12 seconds of silence elapsed since we first detected silence? then stop recording
		if ((uint32_t)(AudioEngine::audioSampleTimer - timeThereWasLastSomeActivity) >= (kSampleRate * 12)) {
			return true;
		}
	}
	else {
		// if we're here, then the track is not silent yet
		// save last time we detected activity
		timeThereWasLastSomeActivity = AudioEngine::audioSampleTimer;
	}
	return false;
}

/// disarms and prepares all the instruments so that they can be exported
int32_t StemExport::disarmAllInstrumentsForStemExport(StemExportType stemExportType) {
	// when we begin stem export, we haven't exported any instruments yet, so initialize these variables
	numStemsExported = 0;
	totalNumStemsToExport = 0;
	// when we trigger stem export, we don't know how many instruments there are yet
	// so get the number and store it so we only need to ping getNumElements once
	int32_t totalNumOutputs = currentSong->getNumOutputs();

	if (totalNumOutputs != 0) {
		// iterate through all the instruments to disable all the recording relevant flags
		for (int32_t idxOutput = 0; idxOutput < totalNumOutputs; ++idxOutput) {
			Output* output = currentSong->getOutputFromIndex(idxOutput);
			if (output != nullptr) {
				/* export output stem if all these conditions are met:
				    1) the output is not muted in arranger
				    2) the output is not empty (it has clips with notes in them)
				    3) the output type is not MIDI or CV
				*/
				OutputType outputType = output->type;
				if (!output->mutedInArrangementMode && !output->isEmpty(false) && outputType != OutputType::MIDI_OUT
				    && outputType != OutputType::CV) {
					output->exportStem = true;
					totalNumStemsToExport++;
				}
				else {
					output->exportStem = false;
				}
				// if we're not exporting the mixdown,
				// then we want to mute all the tracks as we'll be exporting them individually
				// except for the MIDI transpose track, which must remain enabled for proper transposition
				if (stemExportType != StemExportType::MIXDOWN) {
					output->mutedInArrangementModeBeforeStemExport = output->mutedInArrangementMode;
					output->setMutedInArrangement(output->type != OutputType::MIDI_OUT
					                              || ((NonAudioInstrument*)output)->getChannel()
					                                     != MIDI_CHANNEL_TRANSPOSE);
				}
				output->recordingInArrangement = false;
				output->setArmedForRecording(false);
				output->setSoloingInArrangement(false);
			}
		}
	}

	// if exporting mixdown, just exporting one stem
	if ((stemExportType == StemExportType::MIXDOWN) && totalNumStemsToExport) {
		totalNumStemsToExport = 1;
	}
	return totalNumOutputs;
}

/// set instrument mutes back to their previous state (before exporting stems)
void StemExport::restoreAllInstrumentMutes(int32_t totalNumOutputs) {
	if (totalNumOutputs != 0) {
		// iterate through all the instruments to restore previous mute states
		for (int32_t idxOutput = 0; idxOutput < totalNumOutputs; ++idxOutput) {
			Output* output = currentSong->getOutputFromIndex(idxOutput);
			if (output != nullptr) {
				output->setMutedInArrangement(output->mutedInArrangementModeBeforeStemExport);
			}
		}
	}
}

/// disarms and prepares all the clips so that they can be exported
int32_t StemExport::disarmAllClipsForStemExport() {
	// when we begin stem export, we haven't exported any clips yet, so initialize these variables
	numStemsExported = 0;
	totalNumStemsToExport = 0;
	currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;

	// when we trigger stem export, we don't know how many clips there are yet
	// so get the number and store it so we only need to ping getNumElements once
	int32_t totalNumClips = std::ssize(currentSong->live.clips.session_clips);

	if (totalNumClips != 0) {
		// iterate through all clips to disable all the recording relevant flags
		for (int32_t idxClip = 0; idxClip < totalNumClips; ++idxClip) {
			Clip* clip = currentSong->live.clips.session_clips[idxClip];
			if (clip != nullptr) {
				/* export clip stem if all these conditions are met:
				    1) the clip is not empty (it has notes in it)
				    2) the output type is not MIDI or CV
				*/
				OutputType outputType = clip->output->type;
				if (!clip->isEmpty(false) && outputType != OutputType::MIDI_OUT && outputType != OutputType::CV) {
					clip->exportStem = true;
					totalNumStemsToExport++;
				}
				else {
					clip->exportStem = false;
				}
				clip->activeIfNoSoloBeforeStemExport = clip->activeIfNoSolo;
				clip->activeIfNoSolo = false;
				clip->setArmState(ArmState::OFF);
				clip->armedForRecording = false;
				clip->soloingInSessionMode = false;
			}
		}
	}
	return totalNumClips;
}

/// set clip mutes back to their previous state (before exporting stems)
void StemExport::restoreAllClipMutes(int32_t totalNumClips) {
	if (totalNumClips != 0) {
		// iterate through all clips to restore previous mute states
		for (int32_t idxClip = 0; idxClip < totalNumClips; ++idxClip) {
			Clip* clip = currentSong->live.clips.session_clips[idxClip];
			if (clip != nullptr) {
				clip->activeIfNoSolo = clip->activeIfNoSoloBeforeStemExport;
			}
		}
	}
}

/// for clip export, gets length of longest note row that isn't empty
/// we will use this length to record that clip until longest note row is fully recorded
void StemExport::getLoopLengthOfLongestNotEmptyNoteRow(Clip* clip) {
	loopLengthToStopStemExport = clip->loopLength();

	if (clip->type == ClipType::INSTRUMENT) {
		InstrumentClip* instrumentClip = (InstrumentClip*)clip;
		int32_t totalNumNoteRows = std::ssize(instrumentClip->noteRows);
		if (totalNumNoteRows != 0) {
			// iterate through all the note rows to find the longest one
			for (int32_t idxNoteRow = 0; idxNoteRow < totalNumNoteRows; ++idxNoteRow) {
				NoteRow* thisNoteRow = instrumentClip->noteRows.tryGet(idxNoteRow);
				if ((thisNoteRow != nullptr) && (thisNoteRow->loopLengthIfIndependent() > loopLengthToStopStemExport)
				    && !thisNoteRow->hasNoNotes()) {
					loopLengthToStopStemExport = thisNoteRow->loopLengthIfIndependent();
				}
			}
		}
	}
}

/// converts clip / drum loop length into samples so that clip / drum end position can be written to clip / drum stem
void StemExport::getLoopEndPointInSamplesForAudioFile(int32_t loopLength) {
	loopEndPointInSamplesForAudioFile = loopLength * playbackHandler.getTimePerInternalTick();
}

/// determines whether or not you should write loop end position in samples to the stem file
/// we're only writing loop end marker to clip and drum stems
bool StemExport::writeLoopEndPos() {
	if (processStarted
	    && (currentStemExportType == StemExportType::CLIP || currentStemExportType == StemExportType::DRUM)) {
		return true;
	}
	return false;
}

/// disarms and prepares all the drums so that they can be exported
int32_t StemExport::disarmAllDrumsForStemExport() {
	// when we begin stem export, we haven't exported any drums yet, so initialize these variables
	numStemsExported = 0;
	totalNumStemsToExport = 0;
	currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;

	InstrumentClip* clip = getCurrentInstrumentClip();
	OutputType outputType = clip->output->type;

	// when we trigger stem export, we don't know how many drums there are yet
	// so get the number and store it so we only need to ping getNumElements once
	int32_t totalNumNoteRows = std::ssize(clip->noteRows);

	if (totalNumNoteRows != 0) {
		// iterate through all the drums to disable all the recording relevant flags
		for (int32_t idxNoteRow = 0; idxNoteRow < totalNumNoteRows; ++idxNoteRow) {
			NoteRow* thisNoteRow = clip->noteRows.tryGet(idxNoteRow);
			if (thisNoteRow != nullptr) {
				/* export drum stem if all these conditions are met:
				    1) the note row is not muted
				    2) the note row is not empty (it has notes)
				    3) it has a drum assigned to it
				    4) the drum assigned to it is a sound drum
				*/
				if (thisNoteRow->drum != nullptr && thisNoteRow->drum->type == DrumType::SOUND && !thisNoteRow->muted()
				    && !thisNoteRow->hasNoNotes()) {
					thisNoteRow->exportStem = true;
					totalNumStemsToExport++;
				}
				else {
					thisNoteRow->exportStem = false;
				}
				thisNoteRow->mutedBeforeStemExport = thisNoteRow->muted();
				thisNoteRow->setMuted(true);
			}
		}
	}

	return totalNumNoteRows;
}

/// set drum mutes back to their previous state (before exporting stems)
void StemExport::restoreAllDrumMutes(int32_t totalNumNoteRows) {
	// iterate through all the drums to restore previous mute states
	InstrumentClip* clip = getCurrentInstrumentClip();
	for (int32_t idxNoteRow = 0; idxNoteRow < totalNumNoteRows; ++idxNoteRow) {
		NoteRow* thisNoteRow = clip->noteRows.tryGet(idxNoteRow);
		if (thisNoteRow != nullptr) {
			thisNoteRow->setMuted(thisNoteRow->mutedBeforeStemExport);
		}
	}
}

// stopRecording is set once the recording has something to stop for; the element is done when nothing
// is recording, no source is armed, and playback has stopped.
bool StemExport::elementFinished() {
	if (stemExport.stopRecording) {
		stemExport.stopOutputRecording();
	}
	return !(playbackHandler.recording != RecordingMode::OFF
	         || AudioEngine::foregroundRecordingSource() > AudioInputChannel::NONE
	         || playbackHandler.isEitherClockActive());
}

int32_t StemExport::prepareElements() {
	switch (currentStemExportType) {
	case StemExportType::CLIP:
		return disarmAllClipsForStemExport();

	case StemExportType::DRUM:
		// A drum export records one kit clip's rows, so every OTHER clip has to be disarmed first. Its
		// count is kept for restoreElements(), which has two sets of mutes to undo rather than one.
		drumExportTotalNumClips = disarmAllClipsForStemExport();
		return disarmAllDrumsForStemExport();

	case StemExportType::TRACK:
	case StemExportType::MIXDOWN:
	default:
		return disarmAllInstrumentsForStemExport(currentStemExportType);
	}
}

void StemExport::restoreElements(int32_t total) {
	switch (currentStemExportType) {
	case StemExportType::CLIP:
		restoreAllClipMutes(total);
		return;

	case StemExportType::DRUM:
		restoreAllDrumMutes(total);
		restoreAllClipMutes(drumExportTotalNumClips);
		return;

	case StemExportType::TRACK:
		restoreAllInstrumentMutes(total);
		return;

	case StemExportType::MIXDOWN:
	default:
		// Nothing to restore: a MIXDOWN records every unmuted output together, so its own disarm
		// deliberately leaves mutedInArrangementMode alone (see disarmAllInstrumentsForStemExport).
		return;
	}
}

bool StemExport::fetchElement(int32_t index, StemElement& element) {
	switch (currentStemExportType) {
	case StemExportType::CLIP: {
		Clip* clip = currentSong->live.clips.session_clips[index];
		if (clip == nullptr) {
			return false;
		}
		getLoopLengthOfLongestNotEmptyNoteRow(clip);
		getLoopEndPointInSamplesForAudioFile(clip->loopLength());
		element = {clip->output, &clip->activeIfNoSolo, clip->exportStem, nullptr};
		return true;
	}

	case StemExportType::DRUM: {
		InstrumentClip* clip = getCurrentInstrumentClip();
		NoteRow* noteRow = clip->noteRows.tryGet(index);
		if (noteRow == nullptr) {
			return false;
		}
		clip->activeIfNoSolo = true; // unmute clip

		// set the loop length that the drum stem export should be stopped at
		loopLengthToStopStemExport = deluge::bridge::loop_length_of(*clip, *noteRow);
		getLoopEndPointInSamplesForAudioFile(loopLengthToStopStemExport);

		element = {clip->output, nullptr, noteRow->exportStem, (SoundDrum*)noteRow->drum, noteRow};
		return true;
	}

	case StemExportType::MIXDOWN:
		// The single element stands for every unmuted output at once, so it names no output and owns
		// no mute of its own.
		element = {nullptr, nullptr, true, nullptr};
		return true;

	case StemExportType::TRACK:
	default: {
		Output* output = currentSong->getOutputFromIndex(index);
		if (output == nullptr) {
			return false;
		}
		element = {output, &output->mutedInArrangementMode, output->exportStem, nullptr};
		return true;
	}
	}
}

bool StemExport::startElement(int32_t index, const StemElement& element) {
	if (currentStemExportType == StemExportType::MIXDOWN) {
		// No per-element scroll or mute to update, and one file rather than one per element.
		if (!setWavFileNameForStemExport(currentStemExportType, nullptr, 0)) {
			abortStemExportProcess(deluge::l10n::String::STRING_FOR_STEM_NAME_TOO_LONG);
			return false;
		}
		// start resampling which ends when end of arrangement is reached and audio is silent
		startOutputRecordingUntilLoopEndAndSilence();
		displayStemExportProgress(currentStemExportType);
		return true;
	}
	if (element.noteRow != nullptr) {
		bool muted = element.noteRow->muted();
		bool started = startCurrentStemExport(currentStemExportType, element.output, &muted, index, element.exportStem,
		                                      element.drum);
		element.noteRow->setMuted(muted);
		return started;
	}
	return startCurrentStemExport(currentStemExportType, element.output, element.muteState, index, element.exportStem,
	                              element.drum);
}

void StemExport::finishElement(const StemElement& element) {
	if (element.noteRow != nullptr) {
		bool muted = element.noteRow->muted();
		finishCurrentStemExport(currentStemExportType, &muted);
		element.noteRow->setMuted(muted);
		return;
	}
	finishCurrentStemExport(currentStemExportType, element.muteState);
}

bool StemExport::startCurrentStemExport(StemExportType stemExportType, Output* output, bool* muteState,
                                        int32_t indexNumber, bool exportStem, SoundDrum* drum) {
	updateScrollPosition(stemExportType, indexNumber + 1);

	// exclude empty clips / outputs, muted outputs (arranger), MIDI and CV outputs
	if (!exportStem) {
		return false;
	}

	if (stemExportType == StemExportType::CLIP) {
		// unmute clip for recording
		*muteState = true; // clip->activeIfNoSolo
	}
	else if (stemExportType == StemExportType::TRACK || stemExportType == StemExportType::DRUM) {
		// unmute output / drum for recording
		*muteState = false; // output->mutedInArrangementMode or noteRow->muted
	}

	// re-render song view since we scrolled and updated mutes
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
	deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);

	// set wav file name for stem to be exported
	if (!setWavFileNameForStemExport(stemExportType, output, indexNumber, drum)) {
		abortStemExportProcess(deluge::l10n::String::STRING_FOR_STEM_NAME_TOO_LONG);
		return false;
	}

	// start resampling which ends when end of track / clip is reached and audio is silent
	startOutputRecordingUntilLoopEndAndSilence();

	// we haven't exported all the track / clips yet
	// so display the number of tracks / clips we've exported so far
	displayStemExportProgress(stemExportType);

	return true;
}

/// mute clip or output after recording it so that it's not recorded next time
/// update recording mode if it needs to be updated
/// increment number of stems exported so progress can be displayed
void StemExport::finishCurrentStemExport(StemExportType stemExportType, bool* muteState) {
	if (stemExportType == StemExportType::CLIP) {
		// mute clip for recording
		*muteState = false; // clip->activeIfNoSolo
	}
	else if (stemExportType == StemExportType::TRACK || stemExportType == StemExportType::DRUM) {
		// mute output / drum for recording
		*muteState = true; // output->mutedInArrangementMode or noteRow->muted
	}

	// update number of stems exported
	numStemsExported++;
}

// if we know how many stems to export, we can check if we've already exported all the
// stems and are therefore done and should exit out of the stem export UI mode
void StemExport::finishStemExportProcess(StemExportType stemExportType, int32_t elementsProcessed) {
	// The DONE window opens from the UI's drain, replacing the cancel window if it is up.
	deluge::base::notify::raise(deluge::base::notify::Dirty::StemExportFinished);

	// exit out of the stem export UI mode
	exitUIMode(UI_MODE_STEM_EXPORT);

	// update folder number in case this same song is exported again
	highestUsedStemFolderNumber++;

	// reset scroll position
	updateScrollPosition(stemExportType, elementsProcessed);

	processStarted = false;

	indicator_leds::setLedState(IndicatorLED::BACK, false);

	return;
}

/// resets scroll position so that you can see the current clip or first clip
/// in the top row of the grid
void StemExport::updateScrollPosition(StemExportType stemExportType, int32_t indexNumber) {
	if (stemExportType == StemExportType::CLIP) {
		// if we're in song row view, we'll reset the y scroll so we're back at the top
		if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeRows) {
			currentSong->persistentView.songViewYScroll = indexNumber - kDisplayHeight;
		}
	}
	else if (stemExportType == StemExportType::TRACK || stemExportType == StemExportType::MIXDOWN) {
		// reset arranger view scrolling so we're back at the top left of the arrangement
		arrangerScrollToTopLeft(indexNumber - kDisplayHeight);
	}
	else if (stemExportType == StemExportType::DRUM) {
		// reset clip view scrolling so we're back at the top left of the kit
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		getCurrentInstrumentClip()->yScroll = indexNumber - kDisplayHeight;
	}
}

/// display how many stems we've exported so far

void StemExport::displayStemExportProgress(StemExportType stemExportType) {
	// A window is up over the export (its cancel window): the progress popup would draw over it.
	if (progressPopupHeld_ != nullptr && progressPopupHeld_()) {
		return;
	}
	hid::display::OLED::clearMainImage();
	etl::string<50> exportStatus;
	exportStatus.append("Exported ");
	deluge::string::appendInt(exportStatus, numStemsExported);
	exportStatus.append(" of ");
	deluge::string::appendInt(exportStatus, totalNumStemsToExport);
	if (stemExportType == StemExportType::CLIP) {
		exportStatus.append(" clips");
	}
	else if (stemExportType == StemExportType::TRACK) {
		exportStatus.append(" instruments");
	}
	else if (stemExportType == StemExportType::DRUM) {
		exportStatus.append(" drums");
	}
	deluge::hid::display::OLED::drawPermanentPopupLookingText(exportStatus.c_str());
	deluge::hid::display::OLED::markChanged();
}

// creates the full file path for stem exporting including the stem folder structure and wav file name
Error StemExport::getUnusedStemRecordingFilePath(std::string* filePath, AudioRecordingFolder folder) {
	const auto folderID = util::to_underlying(folder);

	Error error = StorageManager::initSD();
	if (error != Error::NONE) {
		return error;
	}

	error = getUnusedStemRecordingFolderPath(filePath, folder);
	if (error != Error::NONE) {
		return error;
	}

	// wavFileName is uniquely set for each stem export
	// when this flag is true, there is a valid wavFileName that has been set for stem exporting
	if (wavFileNameForStemExportSet) {
		// reset flag to false to ensure that next stem exported is valid
		wavFileNameForStemExportSet = false;

		(*filePath).append(wavFileNameForStemExport);
	}
	// otherwise we default to regular /REC#####.WAV naming convention
	else {
		(*filePath).append("/REC");
		audioFileManager.highestUsedAudioRecordingNumber[folderID]++;
		(*filePath).append(deluge::string::fromInt(audioFileManager.highestUsedAudioRecordingNumber[folderID], 5));
		(*filePath).append(".WAV");
	}

	return Error::NONE;
}

bool StemExport::stemSearchStalled() {
	const bool timedOut = stemSearchStall_.tick();
	return timedOut || ++stemSearchPumps_ >= kMaxInRunPumps;
}

/// gets folder path in SAMPLES/EXPORTS to write stems to
/// within the STEMS folder, it will try to create a folder with the name of the SONG
/// if it cannot create a folder with the SONG name because it already exists, it will continue creating folder path
/// if it cannot create a folder and the folder does not already exist, then function will return an error
/// after SAMPLES/EXPORTS/*SONG NAME*/ is created, it will try to create a folder for the type of export.
/// if it cannot create a folder because it already exists, it will append an incremental number to the end of the
/// folder name and try to create a folder with that new name. thus we will end up with a folder path of
/// SAMPLES/EXPORTS/*SONG NAME*/TRACKS##/ or SAMPLES/EXPORTS/*SONG NAME*/CLIPS##/ or SAMPLES/EXPORTS/*SONG
/// NAME*/DRUMS##/ this function gets called every time a stem recording is being written to a file to avoid unecessary
/// file system calls, it will save the last song and sub-folder name saved to a std::string including the last
/// incremental folder number and use that to obtain the filePath for the next stem export job (e.g. if you are
/// exporting the same song more and stem export type than once)
Error StemExport::getUnusedStemRecordingFolderPath(std::string* filePath, AudioRecordingFolder folder) {

	const auto folderID = util::to_underlying(folder);

	Error error = StorageManager::initSD();
	if (error != Error::NONE) {
		return error;
	}

	std::string tempPath;

	// set tempPath = SAMPLES/EXPORTS
	tempPath = audioRecordingFolderNames[folderID];

	// try to create the STEMS folder if it doesn't exist
	// if we couldn't create folder and it doesn't exist, return error
	if (auto made = deluge::io::mkdir(tempPath.c_str());
	    !made.has_value() && made.error() != deluge::io::Status::EXISTS) {
		return delugeStatusToError(deluge::io::to_deluge_status(made.error()));
	}

	// tempPath = SAMPLES/EXPORTS/
	tempPath.append("/");

	// tempPath = SAMPLES/EXPORTS/*INSERT SONG NAME*
	if (currentSong->project.metadata.name.empty()) { // if you have not saved song yet
		tempPath.append("UNSAVED");
		error = Error::NONE;
	}
	else {
		tempPath.append(currentSong->project.metadata.name);
		error = Error::NONE;
	}
	if (error != Error::NONE) {
		return error;
	}

	// try to create folder
	// if we couldn't create folder and it doesn't exist, return error
	if (auto made = deluge::io::mkdir(tempPath.c_str());
	    !made.has_value() && made.error() != deluge::io::Status::EXISTS) {
		return delugeStatusToError(deluge::io::to_deluge_status(made.error()));
	}

	switch (currentStemExportType) {
	case StemExportType::CLIP:
		// tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/CLIPS
		tempPath.append("/CLIPS");
		error = Error::NONE;
		break;
	case StemExportType::DRUM:
		// tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/DRUMS
		tempPath.append("/DRUMS");
		error = Error::NONE;
		break;
	case StemExportType::MIXDOWN:
		[[fallthrough]];
	case StemExportType::TRACK:
		// tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/CLIPS
		tempPath.append("/TRACKS");
		error = Error::NONE;
		break;
	default:
		break;
	}

	std::string folderNameToCompare;
	folderNameToCompare = tempPath.c_str();

	// did we just export this same folder?
	// if yes, no need to find folder number to append (we have it)
	if (strcmp(folderNameToCompare.c_str(), lastFolderNameForStemExport.c_str())) {
		// if we're here we didn't just export this song
		std::string tempPathForSearch;

		// tempPathForSearch =  SAMPLES/EXPORTS/*INSERT SONG NAME*/TRACKS
		// or tempPathForSearch =  SAMPLES/EXPORTS/*INSERT SONG NAME*/CLIPS
		// or tempPathForSearch =  SAMPLES/EXPORTS/*INSERT SONG NAME*/DRUMS
		tempPathForSearch = tempPath.c_str();

		// we don't have a folder number yet, set it to -1 so when we increment below first potential
		// folder number appended is 00 (-1 + 1)
		highestUsedStemFolderNumber = -1;

		// here we loop until we are able to successfully create a folder, or give up because
		// existence could not be determined for some candidate (searchAborted)
		// The candidate search, as phases. Each tick issues at most one operation and returns, so a
		// search over many candidates never holds the card for more than one tick at a time.
		//
		// PROBE-THEN-CREATE is deliberate: efatfs mkdir is idempotent and succeeds on a directory that
		// already exists, so creating first and reading the result would quietly adopt somebody's
		// finished export. Only a candidate proven Absent is taken.
		bool searchAborted = false;
		if (!stemSearchActive_) {
			stemSearchActive_ = true;
			stemSearchPhase_ = deluge::storage::StemSearchPhase::ProbeCandidate;
			stemSearchIssued_ = false;
			stemSearchCandidatesTried_ = 0;
			stemSearchStall_.reset();
			stemSearchPumps_ = 0;
			stemSearchCandidatePath_ = tempPathForSearch;
		}

		const bool mayUseChannel = deluge::boot::finished();

		while (stemSearchPhase_ != deluge::storage::StemSearchPhase::Done
		       && stemSearchPhase_ != deluge::storage::StemSearchPhase::Failed) {
			uint8_t collected = DELUGE_CHANNEL_READY;
			deluge::storage::Presence candidate = deluge::storage::Presence::Absent;

			switch (stemSearchPhase_) {
			case deluge::storage::StemSearchPhase::ProbeCandidate: {
				if (mayUseChannel) {
					DelugeStatus outStatus = DELUGE_OK;
					bool present = false;
					const deluge::storage::bytes::ByteIo io =
					    deluge::storage::bytes::collectExists(stemSearchCandidatePath_.c_str(), &present, &outStatus);
					if (io == deluge::storage::bytes::ByteIo::Unknown
					    || io == deluge::storage::bytes::ByteIo::Pending) {
						if (!stemSearchStalled()) {
							if (io == deluge::storage::bytes::ByteIo::Unknown) {
								(void)deluge::storage::bytes::requestExists(stemSearchCandidatePath_.c_str());
							}
							return Error::LISTING_DEFERRED;
						}
						// Stalled: could not tell, which the policy refuses rather than reuse a folder.
						candidate = deluge::storage::Presence::Undeterminable;
						break;
					}
					candidate = (io == deluge::storage::bytes::ByteIo::Ready)
					                ? (present ? deluge::storage::Presence::Present : deluge::storage::Presence::Absent)
					                : deluge::storage::Presence::Undeterminable;
				}
				else {
					candidate = deluge::storage::presence_of(
					    deluge::io::presence_from_open(deluge::io::Directory::open(stemSearchCandidatePath_.c_str())));
				}
				break;
			}

			case deluge::storage::StemSearchPhase::MkdirCandidate: {
				if (mayUseChannel) {
					DelugeStatus outStatus = DELUGE_OK;
					const deluge::storage::bytes::ByteIo io =
					    deluge::storage::bytes::collectMkdirAll(stemSearchCandidatePath_.c_str(), &outStatus);
					if (io == deluge::storage::bytes::ByteIo::Unknown
					    || io == deluge::storage::bytes::ByteIo::Pending) {
						if (!stemSearchStalled()) {
							if (io == deluge::storage::bytes::ByteIo::Unknown) {
								(void)deluge::storage::bytes::requestMkdirAll(stemSearchCandidatePath_.c_str());
							}
							return Error::LISTING_DEFERRED;
						}
						// Stalled: a folder that could not be made, which ends the search.
						collected = DELUGE_CHANNEL_FAILED;
						break;
					}
					collected =
					    (io == deluge::storage::bytes::ByteIo::Ready) ? DELUGE_CHANNEL_READY : DELUGE_CHANNEL_FAILED;
				}
				else {
					collected = deluge::io::mkdir(stemSearchCandidatePath_.c_str()).has_value() ? DELUGE_CHANNEL_READY
					                                                                            : DELUGE_CHANNEL_FAILED;
				}
				break;
			}

			default:
				break;
			}

			const deluge::storage::StemSearchPhase next =
			    deluge::storage::nextStemSearchPhase(deluge::storage::StemSearchInputs{
			        stemSearchPhase_,
			        collected,
			        candidate,
			        stemSearchCandidatesTried_,
			    });

			// Occupied: advance to the next candidate name. Every naming decision stays here.
			if (next == deluge::storage::StemSearchPhase::ProbeCandidate
			    && stemSearchPhase_ == deluge::storage::StemSearchPhase::ProbeCandidate) {
				stemSearchCandidatesTried_++;
				highestUsedStemFolderNumber++;
				stemSearchCandidatePath_ = tempPath.c_str();
				stemSearchCandidatePath_.append("-");
				stemSearchCandidatePath_.append(deluge::string::fromInt(highestUsedStemFolderNumber, 2));
			}
			stemSearchStall_.reset();
			stemSearchPumps_ = 0;
			stemSearchPhase_ = next;
		}

		tempPathForSearch = stemSearchCandidatePath_;
		searchAborted = (stemSearchPhase_ == deluge::storage::StemSearchPhase::Failed);
		stemSearchActive_ = false;
		stemSearchPhase_ = deluge::storage::StemSearchPhase::MkdirBase;

		if (searchAborted) {
			// Existence couldn't be determined for some candidate folder -- refuse rather than
			// risk reusing an occupied one.
			return Error::SD_CARD;
		}

		// copy folder path created above into the filePath so it can be used by the caller
		(*filePath) = tempPathForSearch.c_str();
		lastExportFolderPath = *filePath;
	}
	else {
		// if folder number is -1, it means this is the first time we're running the stem export
		// process for this song and the folder didn't previously exist so no number is being appended to it

		// if folder number is not -1, it means this is the second we're running the stem export process
		// for this song, so we need to append a folder number to the SONG name
		if (highestUsedStemFolderNumber != -1) {
			// tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/TRACKS-
			// or tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/CLIPS-
			// or tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/DRUMS-
			tempPath.append("-");

			// tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/TRACKS-##
			// or tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/CLIPS-##
			// or tempPath =  SAMPLES/EXPORTS/*INSERT SONG NAME*/DRUMS-##
			tempPath.append(deluge::string::fromInt(highestUsedStemFolderNumber, 2));
		}

		// copy folder path created above into the filePath so it can be used by the caller
		(*filePath) = tempPath.c_str();
		lastExportFolderPath = *filePath;
	}

	// save current folder name as last folder name exported
	lastFolderNameForStemExport = folderNameToCompare.c_str();

	return Error::NONE;
}

/// The SD card filesystem rejects any path component longer than 255 characters (the FAT/VFAT
/// long-filename limit), so a stem file name can never be longer than that no matter how big a
/// buffer we format it into.
constexpr int32_t kMaxStemFileNameChars = 255;

/// based on Stem Export Type, will set a WAV file name in the format of:
/// /OutputType_StemExportType_OutputName_IndexNumber.WAV
/// example: /SYNTH_CLIP_BASS SYNTH_TEMPO_ROOT NOTE-SCALE_00000.WAV
/// example: /SYNTH_TRACK_BASS SYNTH_TEMPO_ROOT NOTE-SCALE_00000.WAV
/// example: /MIXDOWN_TEMPO_ROOT NOTE-SCALE.WAV
/// example: /KIT_DRUM_808 KIT_SNARE_ROOT NOTE_SCALE_00000.WAV
/// this wavFileName is then concatenate to the filePath name to export the WAV file
bool StemExport::setWavFileNameForStemExport(StemExportType stemExportType, Output* output, int32_t fileNumber,
                                             SoundDrum* drum) {
	// wavFileNameForStemExport = "/"
	wavFileNameForStemExport = "/";

	const char* outputType;
	const char* exportType;

	if (stemExportType == StemExportType::MIXDOWN) {
		// wavFileNameForStemExport = "/MIXDOWN
		exportType = "MIXDOWN";
	}
	else {
		// wavFileNameForStemExport = "/OutputType
		switch (output->type) {
		case OutputType::AUDIO:
			outputType = "AUDIO";
			break;
		case OutputType::SYNTH:
			outputType = "SYNTH";
			break;
		case OutputType::KIT:
			outputType = "KIT";
			break;
		default:
			break;
		}
	}

	const char* outputName;

	if (stemExportType != StemExportType::MIXDOWN) {
		// wavFileNameForStemExport = "/OutputType_StemExportType_
		if (stemExportType == StemExportType::CLIP) {
			exportType = "CLIP";
		}
		else if (stemExportType == StemExportType::TRACK) {
			exportType = "TRACK";
		}
		else if (stemExportType == StemExportType::DRUM) {
			exportType = "DRUM";
		}

		// wavFileNameForStemExport = /OutputType_StemExportType_OutputName
		outputName = output->name.c_str();
	}

	// get song tempo
	int32_t tempo = std::round(playbackHandler.calculateBPMForDisplay());

	// The song's root note, as a file name can hold it (a flat as 'b', not the display's glyph)
	const std::string rootNote =
	    deluge::string::noteNameForFileName(currentSong->project.scale.key.root, songSpelling(), true);
	const char* noteName = rootNote.c_str();

	// get song scale
	const char* scaleName =
	    deluge::music::choice_name(deluge::music::built_in_scales(), currentSong->project.scale.key.scale_choice())
	        .data();

	char fileName[kMaxStemFileNameChars + 1];
	int32_t length;

	// wavFileNameForStemExport = /StemExportType_tempo_noteName-scaleName.WAV
	if (stemExportType == StemExportType::MIXDOWN) {
		length = snprintf(fileName, sizeof(fileName), "%s_%dBPM_%s-%s.WAV", exportType, tempo, noteName, scaleName);
	}
	// wavFileNameForStemExport = /OutputType_StemExportType_OutputName_DrumName_tempo_noteName-scaleName_###.WAV
	else if (stemExportType == StemExportType::DRUM) {
		length = snprintf(fileName, sizeof(fileName), "%s_%s_%s_%s_%dBPM_%s-%s_%03d.WAV", outputType, exportType,
		                  outputName, drum->name().c_str(), tempo, noteName, scaleName, fileNumber);
	}
	// wavFileNameForStemExport = /OutputType_StemExportType_OutputName_tempo_noteName-scaleName_###.WAV
	else {
		length = snprintf(fileName, sizeof(fileName), "%s_%s_%s_%dBPM_%s-%s_%03d.WAV", outputType, exportType,
		                  outputName, tempo, noteName, scaleName, fileNumber);
	}

	// snprintf returns the length it would have written, so this catches a name we had to truncate.
	// Refuse it rather than silently exporting the stem under a different name.
	if (length < 0 || length > kMaxStemFileNameChars) {
		return false;
	}

	wavFileNameForStemExport += fileName;

	// set this flag to true so that the wavFileName set above is used when exporting
	wavFileNameForStemExportSet = true;

	return true;
}
