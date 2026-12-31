/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/instrument/slice_core.h"
#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
import deluge.instruments.classic.audio.sources;
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/param_address_for.h"
#include "model/edits/preview_scope.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/instrument/sound_target.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_held.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "model/voice/voice_part.h"
#include "model/voice/voice_sample.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "plugin/types/param_mapping.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "storage/audio/async_sample_load.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/latest_sample_load.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/flash_storage.h"
#include "storage/multi_range/multisample_range.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include "util/outcome.h"
import std.compat;
import deluge.base.text.number_format;
import deluge.base.contract;
import deluge.instruments.classic.state;
import deluge.serialization.value;

using namespace deluge::site::literals;

namespace params = deluge::modulation::params;

namespace {
/// Set patched param @p param of @p owner (the sound the sound editor edits) to @p value, as a default set up for the
/// user: no undo step, no automation.
void setUpSoundParam(ModelStackWithThreeMainThings& owner, int32_t param, int32_t value) {
	const std::optional<deluge::project::ParamAddress> sound = deluge::edits::ownerAddressFor(owner);
	if (!sound) {
		return;
	}
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::SetParamValue edit{
	    deluge::project::ParamAddress::of(sound->owner, deluge::project::engine_target(param), sound->clip_id),
	    value,
	    deluge::project::WhileRecording::Record, // a setup write records nothing
	    0,
	    0,
	    deluge::edits::SetParamValue::Resolve::EXACT,
	    true,
	    deluge::edits::SetParamValue::Write::SETUP};
	deluge::edits::apply(ctx, edit);
}

/// Set up @p lane at @p value, as a default for the user: no undo step, no automation.
void setUpLane(const deluge::bridge::LaneTarget& lane, int32_t value) {
	if (const std::optional<deluge::project::ParamAddress> address = lane.address) {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetParamValue edit{*address,
		                                  value,
		                                  deluge::project::WhileRecording::Record, // a setup write records nothing
		                                  0,
		                                  0,
		                                  deluge::edits::SetParamValue::Resolve::EXACT,
		                                  true,
		                                  deluge::edits::SetParamValue::Write::SETUP};
		deluge::edits::apply(ctx, edit);
	}
}
} // namespace

namespace deluge::model {

void SliceCore::audition(const Sample& sample, const AuditionTarget& target) {

	if (!target.on) {
		// A release sends its note-off at once and drops any load a press is waiting on: a note-on whose load has not
		// landed must never sound after the finger has lifted. `aReleaseBeforeTheLoadLandsNeverSoundsItsNoteOn` pins
		// it.
		audition_load_.cancel();
		// A press may have pointed the row at the slicer's file for a load this release drops: its record and slot say
		// what it holds.
		deluge::edits::recordRanges(*static_cast<SoundDrum*>(getCurrentKit()->drum_at(0)), 0);
		sound_audition(target);
		return;
	}

	Kit* kit = getCurrentKit();
	SoundDrum* drum = (SoundDrum*)kit->drum_at(0);
	MultisampleRange* range = (MultisampleRange*)drum->getOrCreateFirstRange(0);
	deluge::edits::laneSettingFor(*drum, "name", deluge::serialization::Value::make_text("1"));
	deluge::edits::settingFor(*drum, "osc1/loopMode",
	                          deluge::serialization::Value::make_integer(std::to_underlying(SampleRepeatMode::Once)));

	// The path is what says "a different sample is being sliced now"; the null audioFile is what says "its load hasn't
	// landed yet". Both have to ask: a held load leaves the holder naming a file it does not hold yet.
	if (!(sample.filePath == range->sampleHolder.filePath)) {
		unbind_first_drum();
		range->sampleHolder.filePath = sample.filePath.c_str();
	}
	if (range->sampleHolder.audioFile == nullptr) {
		// The load, the params and the note stay one group: the params and the note wait for tickAudition() to see
		// the load land. A newer press replaces this one.
		audition_load_.request(
		    deluge::storage::SampleDemand{
		        .holder = &range->sampleHolder,
		        .manuallySelected = true,
		        .clusterLoadInstruction = CLUSTER_ENQUEUE,
		    },
		    /*context=*/nullptr, target);
		return;
	}
	audition_load_.cancel();
	sound_audition(target);
}

void SliceCore::sound_audition(const AuditionTarget& target) {
	if (target.on) {
		SoundDrum* drum = (SoundDrum*)getCurrentKit()->drum_at(0);
		(void)drum->getOrCreateFirstRange(0);
		(void)deluge::edits::editRange(*drum, 0, 0, [&](instruments::classic::state::SourceRange& range) {
			range.zone.start = target.startPoint;
			if (target.endPoint != -1) {
				range.zone.end = target.endPoint;
			}
			range.tuning.transpose = static_cast<int16_t>(target.transpose);
		});

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* modelStack = modelStackFor(target_, modelStackMemory);
		setUpSoundParam(*modelStack, params::LOCAL_ENV_0_RELEASE, deluge::plugin::preset_word(1));
		setUpSoundParam(*modelStack, params::LOCAL_ENV_0_ATTACK, deluge::plugin::preset_word(1));
	}
	if (target.on != 0) {
		voices_.sound(current_clip_(), 0, 64, 0);
	}
	else {
		voices_.silence(current_clip_(), 0);
	}
}

void SliceCore::tick_audition() {
	using Result = deluge::storage::LatestSampleLoad<AuditionTarget>::Result;
	using Reason = deluge::storage::AsyncSampleLoad::Reason;

	const auto outcome = audition_load_.tick();
	if (!outcome.has_value()) {
		return; // nothing held, or still loading
	}
	if (outcome->result == Result::Failed) {
		// Nothing more can arrive for this load: it stopped moving, or the card cannot be read. The card error and no
		// note; the next press asks again.
		if (outcome->reason == Reason::Stalled) {
			give_ups_++;
		}
		if (outcome->reason == Reason::Stalled || outcome->reason == Reason::CardUnusable) {
			outcome::failed(Error::SD_CARD, base::notify::Where::SliceAudition);
		}
		// The press pointed the first drum at the file: its record says so, landed or not.
		deluge::edits::recordRanges(*static_cast<SoundDrum*>(getCurrentKit()->drum_at(0)), 0);
		return;
	}
	// Bound, or Empty: a holder the lookup left empty sounds nothing, as it always has, with no error. The press
	// pointed the first drum at the file and the load gave it the file's length: its record says so before the
	// audition's zone is set on it.
	deluge::edits::recordRanges(*static_cast<SoundDrum*>(getCurrentKit()->drum_at(0)), 0);
	sound_audition(outcome->payload);
}

void SliceCore::unbind_first_drum() {
	Kit* kit = getCurrentKit();
	SoundDrum* drum = (SoundDrum*)kit->drum_at(0);
	drum->killAllVoices();
	if (std::ssize(drum->sourceResources[0].ranges)) {
		MultisampleRange* range = (MultisampleRange*)drum->sourceResources[0].ranges.getElement(0);
		range->sampleHolder.setAudioFile(nullptr);
		// Reflect the cleared audio file into the record.
		deluge::edits::recordRanges(*drum, 0);
	}
}

void SliceCore::kill_voices() {
	getCurrentKit()->drum_at(0)->killAllVoices();
}

bool SliceCore::restore_full_range() {
	kill_voices();
	SoundDrum* soundDrum = static_cast<SoundDrum*>(getCurrentKit()->drum_at(0));
	MultisampleRange* range = static_cast<MultisampleRange*>(soundDrum->getOrCreateFirstRange(0));
	const Sample* sample = static_cast<const Sample*>(range->sampleHolder.audioFile);
	// A first drum that never held a file (manual mode left with nothing auditioned on a fresh kit) has no whole
	// file to give back.
	if (sample == nullptr) {
		return false;
	}
	(void)deluge::edits::editRange(*soundDrum, 0, 0, [&](instruments::classic::state::SourceRange& range) {
		range.zone.start = 0;
		range.zone.end = sample->lengthInSamples;
		range.tuning.transpose = 0;
	});
	return true;
}

std::optional<int32_t> SliceCore::play_position() {
	VoiceSample* voiceSample = nullptr;
	SamplePlaybackGuide* guide = nullptr;

	MultisampleRange* range;
	Kit* kit = getCurrentKit();
	if (kit == nullptr) {
		return std::nullopt; // a slicer opens on a kit's drum: with no kit current, nothing of it plays
	}
	SoundDrum* drum = (SoundDrum*)kit->drum_at(0);

	if (getCurrentClip()->type == ClipType::INSTRUMENT && drum->hasActiveVoices()) {
		range = (MultisampleRange*)drum->getOrCreateFirstRange(0);

		// The newest voice playing the range, read with the render excluded.
		drum->voicePool().read([&](const SoundVoiceHost::List& voices) {
			auto valid_voices_view = voices | std::views::filter([&](const SoundVoice* voice) {
				                         // Ensure correct MultisampleRange.
				                         return voice->part.guides[0].audioFileHolder == range->getAudioFileHolder();
			                         });
			if (valid_voices_view.empty()) {
				return;
			}
			SoundVoice* voice = *std::ranges::max_element(valid_voices_view, {}, &SoundVoice::order);

			const int32_t u = drum->config().voicing.unison.count >> 1;
			deluge::instruments::classic::audio::sources::SourceSlot* part = &voice->kernel.unison_parts[u].slots[0];
			if (part != nullptr && part->active) {
				voiceSample = voice->part.ports(u, 0).sample.voiceSample();
				guide = &voice->part.guides[target_.sourceIndex];
			}
		});
	}

	if (voiceSample == nullptr) {
		return std::nullopt;
	}
	return voiceSample->getPlaySample((Sample*)range->sampleHolder.audioFile, guide);
}

void SliceCore::begin_slice(const Target& target, std::string_view path, Preview preview) {
	pending_ = target;
	if (pending_.isManual) {
		kill_voices(); // stop
	}
	if (preview == Preview::Release) {
		AudioEngine::stopAnyPreviewing();
	}
	else {
		AudioEngine::sampleForPreview->killAllVoices();
	}

	// The first drum names the file, set once here, and the load binds it.
	deluge::model::cutSound(target_);
	// A sample oscillator before the claim: a retype rebuilds the ranges, which would leave out a file claimed before
	// it (main #5452). The retype points the target at the rebuilt range.
	if (target_.sound->oscType(target_.sourceIndex) != OscType::Sample) {
		target_.sound->killAllVoices();
		deluge::model::setOscTypeFor(target_, OscType::Sample);
	}
	AudioFileHolder* holder = deluge::model::audioFileHolderFor(target_);
	holder->setAudioFile(nullptr);
	holder->filePath = std::string{path};
	// The record names the file too: a setting written before the slice (the drum's name, its loop mode) rebuilds
	// ranges that differ from the record, and a rebuilt range has lost the file the load binds.
	deluge::edits::recordRanges(*target_.sound, target_.sourceIndex);
	holder = deluge::model::audioFileHolderFor(target_);
	slice_load_.request(
	    deluge::storage::SampleDemand{
	        .holder = holder,
	        .reversed = target_.sound->playsReversed(target_.sourceIndex),
	        .manuallySelected = true,
	        .clusterLoadInstruction = CLUSTER_ENQUEUE,
	    },
	    /*context=*/nullptr, 0);
	slicing_ = true;
}

std::optional<SliceCore::SliceEnd> SliceCore::tick_slice() {
	using Result = deluge::storage::LatestSampleLoad<uint32_t>::Result;

	if (!slicing_) {
		return std::nullopt;
	}
	const auto outcome = slice_load_.tick();
	if (!outcome.has_value()) {
		return std::nullopt; // still loading
	}
	slicing_ = false;

	if (outcome->result == Result::Bound) {
		const Error error = do_slice(pending_.sliceCount);
		if (error != Error::NONE) {
			return SliceEnd{.landed = false, .error = error};
		}
		if (pending_.isManual) {
			// The drums do_slice() made, in order: the loop indexes them, so it runs only once they all exist.
			Kit* kit = getCurrentKit();
			const auto* first =
			    static_cast<MultisampleRange*>(static_cast<SoundDrum*>(kit->drum_at(0))->getOrCreateFirstRange(0));
			const uint32_t length = static_cast<const Sample*>(first->sampleHolder.audioFile)->lengthInSamples;
			for (int32_t i = 0; i < pending_.sliceCount; i++) {
				SoundDrum* soundDrum = static_cast<SoundDrum*>(kit->drum_at(i));
				(void)soundDrum->getOrCreateFirstRange(0);
				(void)deluge::edits::editRange(*soundDrum, 0, 0, [&](instruments::classic::state::SourceRange& range) {
					range.zone.start = pending_.manualPoints[i].startPos;
					range.zone.end = (i == pending_.sliceCount - 1) ? length : pending_.manualPoints[i + 1].startPos;
					range.tuning.transpose = static_cast<int16_t>(pending_.manualPoints[i].transpose);
				});
			}
		}
		return SliceEnd{.landed = true, .error = Error::NONE};
	}
	// No drums were made, so nothing is painted: the paint loop indexes the slices' drums, which do not exist. The
	// first drum names the file, landed or not, and its record says so.
	deluge::edits::recordRanges(*target_.sound, target_.sourceIndex);
	return SliceEnd{.landed = false, .error = (outcome->result == Result::Empty) ? outcome->error : Error::SD_CARD};
}

Error SliceCore::do_slice(int32_t sliceCount) {
	Kit* kit = getCurrentKit();

	// Do the first Drum

	// The oscillator is a sample one since begin_slice made it so, before the file was claimed.

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	{
		ModelStackWithThreeMainThings* modelStack = modelStackFor(target_, modelStackMemory);
		// Reset osc volume, if it's not automated
		if (const std::optional<deluge::bridge::LaneTarget> lane =
		        deluge::model::patchedLaneFor(target_, params::LOCAL_OSC_A_VOLUME + target_.sourceIndex);
		    lane && lane->auto_param != nullptr && deluge::bridge::doc_of(*lane)->nodes().empty()) {
			setUpLane(*lane, 2147483647);
		}

		SoundDrum* firstDrum = (SoundDrum*)target_.sound;

		if (firstDrum->nameIsDiscardable) {
			deluge::edits::laneSettingFor(*firstDrum, "name", deluge::serialization::Value::make_text("1"));
		}

		MultisampleRange* firstRange = (MultisampleRange*)firstDrum->getOrCreateFirstRange(0);

		Sample* sample = (Sample*)firstRange->sampleHolder.audioFile;

		uint32_t lengthInSamples = sample->lengthInSamples;

		uint32_t lengthSamplesPerSlice = lengthInSamples / sliceCount;
		uint32_t lengthMSPerSlice = lengthSamplesPerSlice * 1000 / sample->sampleRate;

		bool doEnvelopes =
		    (lengthMSPerSlice >= 90); // Only do fades in and out if we've got at least 100ms to play with

		uint32_t nextDrumStart = lengthInSamples / sliceCount;

		const SampleRepeatMode sliceMode =
		    (lengthMSPerSlice < 2002) ? SampleRepeatMode::Once : FlashStorage::defaultSliceMode;
		deluge::edits::settingFor(*firstDrum, "osc1/loopMode",
		                          deluge::serialization::Value::make_integer(std::to_underlying(sliceMode)));

		deluge::edits::settingFor(*firstDrum, "osc1/reversed", deluge::serialization::Value::make_integer(0));
		firstDrum->sourceResources[0].invertReversed = false;

		deluge::contract::check(firstRange->sampleHolder.audioFile, "i032"_f);

		// The Edit claims the clusters of a zone it moves; a zone already in place is claimed here. Slice 1 plays its
		// own region, so the file's loop points the first range holds go (main #5401).
		const bool zoneMoves =
		    firstRange->sampleHolder.startPos != 0 || firstRange->sampleHolder.endPos != nextDrumStart
		    || firstRange->sampleHolder.loopStartPos != 0 || firstRange->sampleHolder.loopEndPos != 0;
		(void)deluge::edits::editRange(*firstDrum, 0, 0, [&](instruments::classic::state::SourceRange& range) {
			range.zone.start = 0;
			range.zone.end = nextDrumStart;
			range.zone.loop_start = 0;
			range.zone.loop_end = 0;
		});
		if (!zoneMoves) {
			firstRange->sampleHolder.claimClusterReasons(firstDrum->playsReversed(0), CLUSTER_ENQUEUE);
		}
		if (doEnvelopes) {
			setUpSoundParam(*modelStack, params::LOCAL_ENV_0_RELEASE, deluge::plugin::preset_word(1));
		}

		// The further drums and their rows are the sample browser's visit's edits, in its step (with none open, as
		// from a scenario's slicer opened on a file, a step of their own)
		const deluge::edits::StepOpening step = deluge::edits::PreviewScope::open_step().value_or(
		    deluge::edits::StepOpening{.type = ActionType::KIT_ROW_EDIT, .addition = ActionAddition::ALLOWED});
		std::vector<deluge::project::KitRowId> added;
		// A failure stops the slicing there: the drums adopted before it still get their rows, then it is returned
		Error failed = Error::NONE;

		// Do the rest of the Drums
		for (int32_t i = 1; i < sliceCount; i++) {

			// Make the Drum and its ParamManager
			ParamManagerForTimeline paramManager;
			if (const Error error = paramManager.setupWithPatching(); error != Error::NONE) {
				failed = error;
				break;
			}

			void* drumMemory = deluge::memory::alloc_fast(sizeof(SoundDrum));
			if (!drumMemory) {
				failed = Error::INSUFFICIENT_RAM;
				break;
			}

			SoundDrum* newDrum = new (drumMemory) SoundDrum();

			MultisampleRange* range = (MultisampleRange*)newDrum->getOrCreateFirstRange(0);
			if (!range) {
				AudioEngine::retire(newDrum);
				failed = Error::INSUFFICIENT_RAM;
				break;
			}

			Sound::initParams(&paramManager);

			// The drum is a sample drum before the kit adopts it, so its record starts as one.
			newDrum->setupAsSample(&paramManager);
			if (doEnvelopes) {
				paramManager.getPatchedParamSet()->setBaseOf(params::LOCAL_ENV_0_ATTACK,
				                                             deluge::plugin::preset_word(1));
				if (i != sliceCount - 1) {
					paramManager.getPatchedParamSet()->setBaseOf(params::LOCAL_ENV_0_RELEASE,
					                                             deluge::plugin::preset_word(1));
				}
			}
			deluge::bridge::park_params(*currentSong, newDrum, *getCurrentClip(), paramManager, false); // for its row
			std::optional<deluge::project::KitRowId> id;
			if (kit->id()) {
				deluge::edits::Context ctx{*currentSong, currentSong->project};
				deluge::edits::AdoptKitRowDrum adopt{deluge::project::TrackId{*kit->id()}, *newDrum,
				                                     std::string{deluge::base::text::int_text(i + 1)}};
				(void)deluge::edits::apply(ctx, adopt, step);
				id = adopt.id();
			}
			if (!id) {
				deluge::bridge::drop_held_params(newDrum); // it never reached the kit
				AudioEngine::retire(newDrum);
				failed = Error::INSUFFICIENT_RAM;
				break;
			}
			try {
				added.push_back(*id);
			} catch (deluge::exception&) {
				failed = Error::INSUFFICIENT_RAM; // the drum stays the kit's, with no row of its own
				break;
			}

			range->sampleHolder.startPos = nextDrumStart;
			nextDrumStart = (uint64_t)lengthInSamples * (i + 1) / sliceCount;
			range->sampleHolder.endPos = nextDrumStart;

			deluge::edits::settingFor(*newDrum, "osc1/loopMode",
			                          deluge::serialization::Value::make_integer(std::to_underlying(sliceMode)));

			range->sampleHolder.filePath = sample->filePath;
			// The first drum's load bound this sample already: every other slice binds the same one, from memory.
			range->sampleHolder.setAudioFile(sample, false, false, CLUSTER_ENQUEUE);
			// This new drum's slice range was just populated (zone + file): reflect it into the record.
			deluge::edits::recordRanges(*newDrum, 0);
		}

		// A row on top of the clip's rows for each new drum, in the kit's order
		InstrumentClip* clip = getCurrentInstrumentClip();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		for (const deluge::project::KitRowId id : added) {
			deluge::edits::AddNoteRow row{deluge::project::ClipId{clip->id()}, std::numeric_limits<int32_t>::max(), id};
			if (const Error error = deluge::edits::apply(ctx, row, step);
			    error != Error::NONE && failed == Error::NONE) {
				failed = error; // the rows after it are still added
			}
		}
		if (failed != Error::NONE) {
			return failed;
		}
	}

	getCurrentInstrument()->beenEdited();

	// New NoteRows have probably been created, whose colours haven't been grabbed yet.
	deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);

	return Error::NONE;
}

} // namespace deluge::model
