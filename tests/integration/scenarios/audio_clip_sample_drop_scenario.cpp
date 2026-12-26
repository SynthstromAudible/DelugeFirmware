/*
 * Copyright © 2026 Synthstrom Audible Limited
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

/// @file
/// @brief An audio clip letting go of its voice sample and its sample file (`AudioClip::unassignVoiceSampleAndFile`,
///        and the render's backstop in `AudioClip::render`), run as `GOLDEN_SCENARIO=audio_clip_sample_drop` on the
///        booted app.
///
/// `begin` runs every check and prints one line per check:
///     ACS-PAIR     unassignVoiceSampleAndFile() leaves the clip with neither a voice sample nor a file, and ticks
///                  are no longer held after it
///     ACS-ORPHAN   a render of a clip whose voice sample outlived its file gives the voice sample up and renders
///                  nothing, instead of reading the null file
///     ACS-TRIM     trimming the clip's start (SetAudioClipLength with its START marker) claims the file's clusters
///                  from the new start, and the trim's undo claims them from the old one again (main #5392)
/// then `ACS-RESULT failures=N`.
///
/// Gate audio-clip-sample-drop:
///     an audio clip lets go of its voice sample and its sample file together (ACS-PAIR), and the render gives up a
///     voice sample whose clip's file is gone rather than render it through the null file (ACS-ORPHAN): the state a
///     render block landing between the two would leave a playing audio clip in as it is cleared

#include "model/edits/edit.h"
#include "project/clip_address.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "session_clips.h"

#include "definitions_cxx.hpp"
#include "gui/views/session_root.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/clip_length.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/shift_clip.h"
#include "model/model_stack.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "project/lane_write_scope.h"
#include "storage/audio/audio_file_manager.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <new>
#include <optional>
#include <span>

// The engine headers reach `third_party/printf/printf.h`, which soft-aliases printf to an implementation this harness
// has no `putchar_` for.
#ifdef printf
#undef printf
#endif
import deluge.dsp.core;

DELUGE_SCENARIO_DECLARE(audio_clip_sample_drop);

namespace {

deluge::scenarios::ScenarioReport g_report{"ACS"};

void report(const char* tag, bool ok, const char* detail) {
	std::printf("%s ok=%d %s\n", tag, ok ? 1 : 0, detail);
	if (!ok) {
		g_report.count();
	}
}

/// A new audio track's clip holding a listed Sample with no clusters, and a voice sample from the pool: the state a
/// playing audio clip is in once the render has started its sample. Nothing is read from the card.
AudioClip* makePlayingAudioClip(const char* path) {
	Clip* clip = scenario_session::new_audio_clip(0);
	if (clip == nullptr || clip->type != ClipType::AUDIO) {
		g_report.fail("SETUP no audio clip");
		return nullptr;
	}
	void* memory = deluge::memory::alloc_external(sizeof(Sample), 16);
	if (memory == nullptr) {
		g_report.fail("SETUP no memory for a Sample");
		return nullptr;
	}
	auto* sample = new (memory) Sample;
	audioFileManager.adoptAudioFileObject(sample);
	sample->addReason();
	if (sample->initialize() != Error::NONE || !audioFileManager.audioFiles.insertElement(sample)) {
		g_report.fail("SETUP the Sample could not be set up");
		return nullptr;
	}
	sample->byteDepth = 3;
	sample->numChannels = 1;
	sample->lengthInSamples = 44100;
	sample->audioDataLengthBytes = 44100 * 3;
	sample->audioDataStartPosBytes = 44;
	sample->filePath = path;
	auto* audioClip = static_cast<AudioClip*>(clip);
	audioClip->sampleHolder.filePath = sample->filePath;
	audioClip->sampleHolder.setAudioFile(sample);
	sample->removeReason("ACS1"); // the clip's holder keeps it
	audioClip->voiceSample = AudioEngine::solicitVoiceSample();
	if (audioClip->voiceSample == nullptr) {
		g_report.fail("SETUP no voice sample");
		return nullptr;
	}
	return audioClip;
}

void checkPair() {
	AudioClip* clip = makePlayingAudioClip("SAMPLES/CLIPS/ACSPAIR.WAV");
	if (clip == nullptr) {
		return;
	}
	clip->unassignVoiceSampleAndFile(false);
	report("ACS-PAIR",
	       clip->voiceSample == nullptr && clip->sampleHolder.audioFile == nullptr && !AudioEngine::audioTicksHeld(),
	       "no voice sample and no file after, and the tick hold released");
}

void checkOrphan() {
	AudioClip* clip = makePlayingAudioClip("SAMPLES/CLIPS/ACSORPH.WAV");
	if (clip == nullptr) {
		return;
	}
	// The end state of the race: the file let go while the voice sample lived on.
	clip->sampleHolder.setAudioFile(nullptr);

	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	std::array<deluge::dsp::Q<31>, 32> buffer{};
	clip->render(modelStack, std::span{buffer}, 1 << 27, 0, deluge::dsp::Q<24>{});

	bool silent = true;
	for (const deluge::dsp::Q<31>& s : buffer) {
		silent = silent && s == deluge::dsp::Q<31>{};
	}
	report("ACS-ORPHAN", clip->voiceSample == nullptr && silent,
	       "the render gave the voice sample up and rendered nothing");
}

/// The byte claimClusterReasons claims playback from for a forward start at @p startFrame: the frames before it it
/// claims too, from the file's audio data on (`SampleHolder::claimClusterReasons`).
uint32_t claimByteFor(const Sample& sample, int64_t startFrame) {
	constexpr int64_t kFramesBeforeClaimed = 150;
	const int64_t frame = std::max<int64_t>(0, startFrame - kFramesBeforeClaimed);
	return sample.audioDataStartPosBytes + static_cast<uint32_t>(frame) * sample.numChannels * sample.byteDepth;
}

/// Seeds @p clip's file and markers through its record, which an undo puts them back from, as a load leaves them.
void seedRecord(AudioClip& clip, uint64_t end) {
	const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load};
	clip.setSampleFilePath(clip.sampleHolder.filePath.c_str());
	clip.setSampleStartPos(0);
	clip.setSampleEndPos(end);
}

/// The clip's step-opened edit of @p edit: undone and redone through the history, as a person's BACK does.
Error applyInStep(deluge::edits::ReversibleEdit& edit, ActionType type) {
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	return deluge::edits::apply(ctx, edit,
	                            deluge::edits::StepOpening{.type = type, .addition = ActionAddition::NOT_ALLOWED});
}

void checkTrim() {
	AudioClip* clip = makePlayingAudioClip("SAMPLES/CLIPS/ACSTRIM.WAV");
	if (clip == nullptr) {
		return;
	}
	const auto& sample = *static_cast<Sample*>(clip->sampleHolder.audioFile);
	seedRecord(*clip, sample.lengthInSamples);
	clip->sampleHolder.claimClusterReasons(false, CLUSTER_ENQUEUE);
	const std::optional<deluge::project::ClipAddress> address = deluge::edits::clipAddressFor(*clip);
	if (!address) {
		g_report.fail("SETUP the audio clip has no address");
		return;
	}
	constexpr uint64_t kTrimmedStart = 20000;
	actionLogger.deleteAllLogs();
	deluge::edits::SetAudioClipLength trim{
	    *address, static_cast<uint32_t>(clip->loopLength()),
	    deluge::edits::AudioMarker{.which = deluge::edits::AudioMarker::Which::START, .pos = kTrimmedStart}};
	if (applyInStep(trim, ActionType::CLIP_LENGTH_DECREASE) != Error::NONE) {
		g_report.fail("ACS-TRIM the trim was refused");
		return;
	}
	const uint32_t trimmed = clip->sampleHolder.claimedStartByte();
	std::printf("ACS-TRIM start=%llu claimed=%u want=%u\n",
	            static_cast<unsigned long long>(clip->sampleHolder.startPos), trimmed,
	            claimByteFor(sample, kTrimmedStart));
	report("ACS-TRIM", clip->sampleHolder.startPos == kTrimmedStart && trimmed == claimByteFor(sample, kTrimmedStart),
	       "the trim claimed the clusters from the new start");
	const bool undone = actionLogger.revert(BEFORE, false, false);
	const uint32_t back = clip->sampleHolder.claimedStartByte();
	std::printf("ACS-TRIM-UNDO start=%llu claimed=%u want=%u\n",
	            static_cast<unsigned long long>(clip->sampleHolder.startPos), back, claimByteFor(sample, 0));
	report("ACS-TRIM-UNDO",
	       undone && clip->sampleHolder.startPos == 0 && back == claimByteFor(sample, 0)
	           && clip->sampleHolder.audioFile == &sample,
	       "the trim's undo claimed the clusters from the old start, the sample kept");
	actionLogger.deleteAllLogs();
}

void checkShiftPlaying() {
	AudioClip* clip = makePlayingAudioClip("SAMPLES/CLIPS/ACSSHIFT.WAV");
	if (clip == nullptr) {
		return;
	}
	const auto& sample = *static_cast<Sample*>(clip->sampleHolder.audioFile);
	seedRecord(*clip, sample.lengthInSamples / 2);
	clip->sampleHolder.claimClusterReasons(false, CLUSTER_ENQUEUE);
	const std::optional<deluge::project::ClipAddress> address = deluge::edits::clipAddressFor(*clip);
	if (!address) {
		g_report.fail("SETUP the audio clip has no address");
		return;
	}
	clip->activeIfNoSolo = true;
	currentSong->setCurrentClip(clip); // a shift is the open clip's
	playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
	if (!playbackHandler.isEitherClockActive() || !currentSong->isClipActive(clip)) {
		g_report.fail("SETUP the audio clip is not playing");
		playbackHandler.endPlayback();
		return;
	}
	if (clip->voiceSample == nullptr) {
		// The render's voice: starting playback let it go, and the render takes one up again on its next tick
		clip->voiceSample = AudioEngine::solicitVoiceSample();
	}
	actionLogger.deleteAllLogs();
	deluge::edits::ShiftClip shift{*address, -static_cast<int32_t>(clip->loopLength() / 4), true, true};
	(void)applyInStep(shift, ActionType::CLIP_HORIZONTAL_SHIFT);
	const uint64_t shifted = clip->sampleHolder.startPos;
	const bool shifted_plays = clip->voiceSample != nullptr;
	std::printf("ACS-SHIFT start=%llu voice=%d\n", static_cast<unsigned long long>(shifted), shifted_plays ? 1 : 0);
	const bool undone = actionLogger.revert(BEFORE, false, false);
	std::printf("ACS-SHIFT-UNDO shifted=%llu start=%llu claimed=%u want=%u voice=%d\n",
	            static_cast<unsigned long long>(shifted), static_cast<unsigned long long>(clip->sampleHolder.startPos),
	            clip->sampleHolder.claimedStartByte(), claimByteFor(sample, 0), clip->voiceSample != nullptr ? 1 : 0);
	report("ACS-SHIFT", shift.shifted() && shifted_plays, "the shift moved the markers and played on");
	report("ACS-SHIFT-UNDO",
	       shift.shifted() && shifted != 0 && undone && clip->sampleHolder.startPos == 0
	           && clip->sampleHolder.claimedStartByte() == claimByteFor(sample, 0) && clip->voiceSample != nullptr
	           && clip->sampleHolder.audioFile == &sample,
	       "the shift's undo put the markers back, claimed from the old start, and played on");
	const bool redone = actionLogger.revert(AFTER, false, false);
	const auto shifted_back = static_cast<int64_t>(shifted);
	std::printf("ACS-SHIFT-REDO start=%llu claimed=%u want=%u voice=%d\n",
	            static_cast<unsigned long long>(clip->sampleHolder.startPos), clip->sampleHolder.claimedStartByte(),
	            claimByteFor(sample, shifted_back), clip->voiceSample != nullptr ? 1 : 0);
	report("ACS-SHIFT-REDO",
	       redone && clip->sampleHolder.startPos == shifted
	           && clip->sampleHolder.claimedStartByte() == claimByteFor(sample, shifted_back)
	           && clip->voiceSample != nullptr,
	       "the shift's redo moved the markers again, claimed from the new start, and played on");
	playbackHandler.endPlayback();
	currentSong->setCurrentClip(nullptr);
	actionLogger.deleteAllLogs();
}

} // namespace

void deluge_scenario_audio_clip_sample_drop_begin(void) {
	g_report.reset();
	checkPair();
	checkOrphan();
	checkTrim();
	checkShiftPlaying();
	g_report.printResult();
	std::fflush(stdout);
}

bool deluge_scenario_audio_clip_sample_drop_complete(void) {
	return true;
}

void deluge_scenario_audio_clip_sample_drop_dispatch_step(void) {
}

bool deluge_scenario_audio_clip_sample_drop_step_done(void) {
	return true;
}

int32_t deluge_scenario_audio_clip_sample_drop_failures(void) {
	return g_report.failures();
}
