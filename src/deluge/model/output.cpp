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

#include "model/output.h"
#include "model/clip/clip_writes.h"
#include "model/edits/edit.h"
#include "model/project_bridge/param_held.h"
#include "model/topology/instance_list.h"
#include "model/topology/topology_generation.h"
#include "model/topology/topology_snapshot.h"
#include "project/lane_write_scope.h"

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/instance_edits.h"
#include "model/model_stack.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "model/topology/track_table.h"
#include "playback/move_section.h"
#include "processing/engines/audio_engine.h"
#include "project/doc_output.h" // complete DocOutput type for seedDocOutputIdentity + setters
#include "storage/audio/audio_load_context.h"
#include "storage/audio/blocking_sample_load.h"
#include "storage/storage_manager.h"
#include "util/audio_format_helpers.h"

import std.compat;
import deluge.base.text.hex;
import deluge.base.text.ascii;
import deluge.base.contract;

using namespace deluge::site::literals;

const deluge::project::DocOutput* Output::doc() const {
	return model_ != nullptr && id_ ? model_->output_structure.find(*id_) : nullptr;
}

deluge::project::RecordWriter<deluge::project::DocOutput> Output::writeDoc() {
	return model_->output_structure.write(*id_);
}

Output::Output(OutputType newType) : type(newType) {
	mutedInArrangementMode = false;
	mutedInArrangementModeBeforeStemExport = mutedInArrangementMode;
	exportStem = false;
	soloingInArrangementMode = false;
	activeClip = nullptr;
	inValidState = false;
	next = nullptr;
	recordingInArrangement = false;
	wasCreatedForAutoOverdub = false;
	armedForRecording = false;

	modKnobMode = 1;
}

Output::~Output() {
	// Drop this output's DOM identity record on genuine destruction. Guarded on currentSong && doc()
	// so whole-song teardown (currentSong nulled first, the project destroyed wholesale) does no per-output removal.
	if (currentSong != nullptr && doc() != nullptr) {
		currentSong->removeDocOutput(this);
		unbindModel();
	}
	removeRecorder();
	// if another output is recording this one, we need to tell the other output to clear the pointer since we don't
	// exist
	if (outputRecordingThisOutput) {
		outputRecordingThisOutput->clearRecordingFrom();
	}
}

// Reseeds the record's 6 base identity fields from the current native values. Load bridge (called from
// Song::adoptOutput at bind time) plus reseed helper for sites that can't call a single setter (the clone/replace
// families in song.cpp).
void Output::seedDocOutputIdentity() {
	if (doc() == nullptr) {
		return;
	}
	auto record = writeDoc();
	record->identity.write().name = name;
	record->identity.write().colour = colour;
	record->mod_knob_mode = modKnobMode;
	record->arrangement.write().muted_in_arrangement = mutedInArrangementMode;
	record->arrangement.write().soloing_in_arrangement = soloingInArrangementMode;
	record->arrangement.write().armed_for_recording = armedForRecording;
}

void Output::projectRecord(Song& /*song*/) {
	if (doc() == nullptr) {
		return;
	}
	name = doc()->identity->name;
	colour = doc()->identity->colour;
	modKnobMode = doc()->mod_knob_mode;
	mutedInArrangementMode = doc()->arrangement->muted_in_arrangement;
	soloingInArrangementMode = doc()->arrangement->soloing_in_arrangement;
	armedForRecording = doc()->arrangement->armed_for_recording;
}

void Output::setName(std::string_view newName) {
	name = newName;
	if (doc() != nullptr) {
		writeDoc()->identity.write().name = name;
	}
}
void Output::setColour(int16_t newColour) {
	colour = newColour;
	if (doc() != nullptr) {
		writeDoc()->identity.write().colour = newColour;
	}
}
void Output::setModKnobMode(uint8_t newMode) {
	modKnobMode = newMode;
	if (doc() != nullptr) {
		writeDoc()->mod_knob_mode = newMode;
	}
}
void Output::setMutedInArrangement(bool v) {
	mutedInArrangementMode = v;
	if (doc() != nullptr) {
		writeDoc()->arrangement.write().muted_in_arrangement = v;
	}
}
void Output::setSoloingInArrangement(bool v) {
	soloingInArrangementMode = v;
	if (doc() != nullptr) {
		writeDoc()->arrangement.write().soloing_in_arrangement = v;
	}
}
void Output::setArmedForRecording(bool v) {
	armedForRecording = v;
	if (doc() != nullptr) {
		writeDoc()->arrangement.write().armed_for_recording = v;
	}
}

Clip* Output::getClipFromName(std::string_view name) {
	const auto named = [&](Clip* clip) {
		return clip->output == this && deluge::base::text::caseless_equal(clip->name.c_str(), name);
	};
	for (Clip* clip : AllClips::everywhere(currentSong)) {
		if (named(clip)) {
			return clip;
		}
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*currentSong)) {
		if (named(clip)) {
			return clip;
		}
	}
	return nullptr;
}

void Output::setupWithoutActiveClip(ModelStack* modelStack) {
	inValidState = true;
}

// Returns whether Clip changed from before
bool Output::setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) {
	if (!modelStack) {
		activeClip = nullptr;
		inValidState = false;
		deluge::model::note_owner_move(); // a MIDI or CV track's own params are its active clip's
		return true;
	}
	Clip* newClip = (Clip*)modelStack->getTimelineCounter();

	bool clipChanged = (activeClip != newClip);
	if (clipChanged) {
		deluge::model::note_owner_move(); // a MIDI or CV track's own params are its active clip's
	}
	activeClip = newClip;
	inValidState = true;
	return clipChanged;
}

void Output::detachActiveClip(Song* song) {
	activeClip = nullptr;
	deluge::model::note_owner_move();
	inValidState = false;

	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

void Output::pickAnActiveClipIfPossible(ModelStack* modelStack, bool searchSessionClipsIfNeeded,
                                        PgmChangeSend maySendMIDIPGMs, bool setupWithoutActiveClipIfNeeded) {

	if (!activeClip) {

		// First, search instances in this Output.
		for (const deluge::model::InstanceView instance : deluge::model::instances_of(*modelStack->song, *this)) {
			if (instance.clip) {
				setActiveClip(modelStack->addTimelineCounter(instance.clip), maySendMIDIPGMs);
				return;
			}
		}

		if (searchSessionClipsIfNeeded) {
			// If still here, might need to search session Clips (we've already effectively searched arrangement-only
			// Clips)
			Clip* newClip = modelStack->song->getSessionClipWithOutput(this);
			if (newClip) {
				setActiveClip(modelStack->addTimelineCounter(newClip), maySendMIDIPGMs);
				return;
			}
		}

		if (setupWithoutActiveClipIfNeeded) {
			setupWithoutActiveClip(modelStack);
		}
	}
}

void Output::pickAnActiveClipForArrangementPos(ModelStack* modelStack, int32_t arrangementPos,
                                               PgmChangeSend maySendMIDIPGMs) {

	const deluge::model::InstanceList instances = deluge::model::instances_of(*modelStack->song, *this);

	// First, see if there's an earlier-starting instance that's still going at this pos
	int32_t i = instances.first_at_or_after(arrangementPos + 1) - 1;
	Clip* clip = i >= 0 ? instances[i].clip : nullptr;
	if (clip && instances[i].pos + instances[i].length > arrangementPos) {
		clip->activeIfNoSolo = true;
yesSetActiveClip:
		setActiveClip(modelStack->addTimelineCounter(clip), maySendMIDIPGMs);
	}

	// If not, see if there's a later one we can just have
	else {
		while (true) {
			i++;
			if (i >= instances.size()) {
				break;
			}
			clip = instances[i].clip;
			if (clip) {
				goto yesSetActiveClip;
			}
		}

		// If still here, we didn't find anything, so try the regular pickAnActiveClipIfPossible(), which will search
		// earlier instances too, then session Clips, and failing that, a backedUpParamManager
		if (arrangementPos != 0) {
			pickAnActiveClipIfPossible(modelStack, true, maySendMIDIPGMs);
		}
	}
}

bool Output::clipHasInstance(const Song& song, Clip* clip) {
	return std::ranges::any_of(deluge::model::instances_of(song, *this),
	                           [&](const deluge::model::InstanceView& instance) { return instance.clip == clip; });
}

void Output::deleteAnyInstancesOfClip(Song& song, Clip* clip) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::writes::erase_instances_of(ctx, *this, *clip);
}

// check all instrument clip instances belonging to an output to see if they have any notes (for instrument clip) or
// audio file (for audio clip) if so, then we need to check if there are other clip's assigned to that output which have
// notes or audio files because we don't want to change the output type for all the clips assigned to that output if
// some have notes / audio files
bool Output::isEmpty() {
	// loop through the output selected to see if any of the clips in arranger are not empty
	for (const deluge::model::InstanceView instance : deluge::model::instances_of(*currentSong, *this)) {
		if (instance.clip && !instance.clip->isEmpty()) {
			return false;
		}
	}

	// loop through the output selected to see if any of the clips in the song are not empty
	for (Clip* clip : AllClips::everywhere(currentSong)) {
		if (clip->output == this) {
			if (!clip->isEmpty()) {
				return false;
			}
		}
	}
	for (Clip* clip : deluge::channel::pending_made_clips(*currentSong)) {
		if (clip->output == this && !clip->isEmpty()) {
			return false; // a take the render made since the last commit
		}
	}
	return true;
}

void Output::clipLengthChanged(Song& song, Clip* clip, int32_t oldLength) {
	deluge::edits::Context ctx{song, song.project};
	// Each instance read again after the write before it: every write republishes the table it is read from
	for (int32_t i = 0; i < deluge::model::instances_of(song, *this).size(); i++) {
		const deluge::model::InstanceList instances = deluge::model::instances_of(song, *this);
		const deluge::model::InstanceView instance = instances[i];
		if (instance.clip == clip && instance.length == oldLength) {
			int32_t newLength = clip->loopLength();
			if (i + 1 < instances.size()) {
				newLength = std::min(newLength, instances[i + 1].pos - instance.pos);
			}
			deluge::edits::writes::set(ctx, *this, instance.id, newLength);
		}
	}
}

ParamManager* Output::getParamManager(Song* song) {

	if (activeClip) {
		return &activeClip->paramManager;
	}
	else {
		ParamManager* paramManager = deluge::bridge::held_params(*this, nullptr);
		deluge::contract::check(paramManager, "E170"_f);
		return paramManager;
	}
}

void Output::writeToFile(Clip* clipForSavingOutputOnly, Song* song) {

	Serializer& writer = GetSerializer();
	char const* tagName = getXMLTag();
	writer.writeOpeningTagBeginning(tagName, true);

	if (clipForSavingOutputOnly) {
		writer.writeFirmwareVersion();
		writer.writeEarliestCompatibleFirmwareVersion("4.1.0-alpha");
	}
	else {
		// Stable per-song serial identity, written only when saving as part of the song (an intra-song
		// reference; meaningless in a standalone preset file). Assigned lazily here on first save.
		if (!id().has_value()) {
			setId(song->generateNewOutputId());
		}
		writer.writeAttribute("id", *id());
	}

	bool endedOpeningTag = writeDataToFile(writer, clipForSavingOutputOnly, song);

	if (endedOpeningTag) {
		writer.writeClosingTag(tagName, true, true);
	}
	else {
		writer.closeTag(true);
	}
}

bool Output::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {

	if (!clipForSavingOutputOnly) {
		// Read the DOM identity record when bound (rebuild-at-save); fall back to the native field when
		// unbound (standalone preset save before adoption, if that's even reachable here).
		if (doc() != nullptr ? doc()->arrangement->muted_in_arrangement : mutedInArrangementMode) {
			writer.writeAttribute("isMutedInArrangement", 1);
		}
		if (doc() != nullptr ? doc()->arrangement->soloing_in_arrangement : soloingInArrangementMode) {
			writer.writeAttribute("isSoloingInArrangement", 1);
		}
		writer.writeAttribute("isArmedForRecording",
		                      doc() != nullptr ? doc()->arrangement->armed_for_recording : armedForRecording);
		writer.writeAttribute("activeModFunction", doc() != nullptr ? doc()->mod_knob_mode : modKnobMode);
		if (doc() != nullptr && doc()->track_link) { // a song's track only: a preset holds no Track Link
			writer.writeAttribute("trackLink", 1);
		}

		const deluge::model::InstanceList instances = deluge::model::instances_of(*song, *this);
		if (!instances.empty()) {
			writer.insertCommaIfNeeded();
			writer.write("\n");
			writer.printIndents();
			writer.writeTagNameAndSeperator("clipInstances");
			writer.write("\"0x");
			for (const deluge::model::InstanceView thisInstance : instances) {

				std::array<char, 9> buffer{};
				writer.write(deluge::base::text::format_hex(buffer, static_cast<uint32_t>(thisInstance.pos)).data());
				writer.write(deluge::base::text::format_hex(buffer, static_cast<uint32_t>(thisInstance.length)).data());

				uint32_t clipCode;

				if (!thisInstance.clip) {
					clipCode = 0xFFFFFFFF;
				}
				else {
					clipCode = thisInstance.clip->indexForSaving;
					if (thisInstance.clip->section() == 255) {
						clipCode |= (1 << 31);
					}
				}

				writer.write(deluge::base::text::format_hex(buffer, clipCode).data());
			}
			writer.write("\"");
		}

		writer.writeAttribute("colour", doc() != nullptr ? doc()->identity->colour : colour);
	}

	return false;
}

// Most classes inheriting from Output actually override this with their own version...
Error Output::readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it
	char const* tagName;

	while (*(tagName = reader.readNextTagOrAttributeName())) {
		bool readAndExited = readTagFromFile(reader, tagName);

		if (!readAndExited) {
			reader.exitTag();
		}
	}

	return Error::NONE;
}

// If this returns false, the caller has to call reader.exitTag();
bool Output::readTagFromFile(Deserializer& reader, char const* tagName) {

	if (!strcmp(tagName, "isMutedInArrangement")) {
		mutedInArrangementMode = reader.readTagOrAttributeValueInt();
	}

	else if (!strcmp(tagName, "isSoloingInArrangement")) {
		soloingInArrangementMode = reader.readTagOrAttributeValueInt();
	}

	else if (!strcmp(tagName, "isArmedForRecording")) {
		armedForRecording = reader.readTagOrAttributeValueInt();
	}

	else if (!strcmp(tagName, "trackLink")) {
		trackLinkPending = reader.readTagOrAttributeValueInt() != 0;
	}

	else if (!strcmp(tagName, "activeModFunction")) {
		modKnobMode = reader.readTagOrAttributeValueInt();
	}

	else if (!strcmp(tagName, "colour")) {
		colour = reader.readTagOrAttributeValueInt();
	}

	else if (!strcmp(tagName, "id")) {
		// Stable per-song serial identity (see Output::id). The song advances its id counter
		// past all loaded ids after the load completes (Song::syncSerialIdCountersFromLoaded).
		setId(reader.readTagOrAttributeValueInt());
	}

	else if (!strcmp(tagName, "trackInstances") || !strcmp(tagName, "clipInstances")) {

		char buffer[9];

		int32_t minPos = 0;

		int32_t numElementsToAllocateFor = 0;

		if (!reader.prepareToReadTagOrAttributeValueOneCharAtATime()) {
			goto getOut;
		}

		{
			char const* firstChars = reader.readNextCharsOfTagOrAttributeValue(2);
			if (!firstChars || !starts_hex(firstChars)) {
				goto getOut;
			}
		}

		while (true) {

			// Every time we've reached the end of a cluster...
			if (numElementsToAllocateFor <= 0) {

				// See how many more chars before the end of the cluster. If there are any...
				uint32_t charsRemaining = reader.getNumCharsRemainingInValueBeforeEndOfCluster();
				if (charsRemaining) {

					// Allocate space for the right number of notes, and remember how long it'll be before we need to do
					// this check again
					numElementsToAllocateFor = (uint32_t)(charsRemaining - 1) / 24 + 1;
					loaded_instances.reserveExtra(numElementsToAllocateFor)
					    .has_value(); // If it returns false... oh well. We'll fail later
				}
			}

			char const* hexChars = reader.readNextCharsOfTagOrAttributeValue(24);
			if (!hexChars) {
				goto getOut;
			}

			// A record that is not hexadecimal ends the read: what follows it cannot be trusted either.
			const std::string_view record{hexChars, 24};
			const auto readPos = deluge::base::text::parse_hex<uint32_t>(record.substr(0, 8));
			const auto readLength = deluge::base::text::parse_hex<uint32_t>(record.substr(8, 8));
			const auto readClipCode = deluge::base::text::parse_hex<uint32_t>(record.substr(16, 8));
			if (!readPos || !readLength || !readClipCode) {
				goto getOut;
			}
			const auto pos = static_cast<int32_t>(*readPos);
			const auto length = static_cast<int32_t>(*readLength);
			const uint32_t clipCode = *readClipCode;

			// See if that's all allowed
			if (pos < minPos || length <= 0 || pos > kMaxSequenceLength - length) {
				continue;
			}

			minPos = pos + length;

			// Ok, keep it for the song's load to resolve
			int32_t i = loaded_instances.insertSorted(pos, true).value_or(-1);
			if (i == -1) {
				return true; // Error::INSUFFICIENT_RAM;
			}
			loaded_instances[i].length = length;
			loaded_instances[i].clip_code = clipCode;

			numElementsToAllocateFor--;
		}
	}

	else if (!strcmp(tagName, getNameXMLTag())) {
		reader.readTagOrAttributeValueString(name);
	}

	else {
		return false;
	}

getOut:
	reader.exitTag();
	return true;
}

Error Output::possiblyBeginArrangementRecording(Song* song, int32_t newPos) {

	if (!deluge::channel::has_made_clip_room()) {
		return Error::INSUFFICIENT_RAM;
	}

	// The take's copy, with room for its instance: each job arms one while recording, the interaction tier on demand;
	// without one no clip is made
	if (!deluge::memory::onRenderTier()) {
		(void)deluge::channel::arm_instance_copy(*this);
	}
	if (!deluge::channel::has_take_room(*this)) {
		return Error::INSUFFICIENT_RAM;
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, song);

	Clip* newClip = createNewClipForArrangementRecording(modelStack);
	if (!newClip) {
		return Error::INSUFFICIENT_RAM;
	}

	newClip->setSection(255);
	newClip->setLoopLength(kMaxSequenceLength);

	// Pending until the next commit hands it to the model, its addition in the RECORD step. Room was checked above; on
	// the interaction tier the render may have taken the last of it since
	if (!deluge::channel::note_made_clip(*newClip, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
	                                     deluge::channel::MadeKind::LINEAR_TAKE)) {
		song->deleteClipObject(newClip, false, InstrumentRemoval::NONE);
		return Error::INSUFFICIENT_RAM;
	}

	// The take's instance, of length just 1, which kinda is how long it logically "is" at this point in time before
	// recording has started. This leaves space directly after it, which the user might choose to suddenly to create
	// another instance in. It goes into the take's working copy (after createNewClipForArrangementRecording(),
	// which reads the store's instances); the commit brings it into the store and records its creation in the RECORD
	// step, after the clip's
	(void)deluge::channel::begin_take_instance(*this, *newClip, newPos, 1, /*undoable=*/true);

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(newClip);

	{
		// The clip instance is in place, so the render's arrangement ticks reach the clip from here on.
		deluge::playback::MoveSection section{"Output::possiblyBeginArrangementRecording"};
		newClip->activeIfNoSolo = true;
		newClip->setPos(modelStackWithTimelineCounter, 0, false);
		setActiveClip(modelStackWithTimelineCounter);
	}

	newClip->beginLinearRecording(modelStackWithTimelineCounter, 0);

	recordingInArrangement = true;
	if (!deluge::memory::onRenderTier()) {
		deluge::channel::hand_in_made_clips(*song, newClip); // begun by a gesture: the model has it at once
	}

	return Error::NONE;
}

void Output::endAnyArrangementRecording(Song* song, int32_t actualEndPosInternalTicks, uint32_t timeRemainder) {

	if (recordingInArrangement) {

		// The take's instance is its working copy's open one
		const std::optional<deluge::channel::OpenTakeInstance> take = deluge::channel::open_take_instance(*this);
		if (!take || take->clip != activeClip) {
			if (!take) {
				deluge::contract::fail("E261"_f);
			}
			else {
				// Michael B got, in 3.2.0-alpha10. Possibly a general memory corruption thing?
				deluge::contract::fail("E262"_f);
			}

			// If resumed, don't touch (or dereference) the instance - that would corrupt the arrangement. Just stop
			// the recording.
			if (activeClip) {
				alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithTimelineCounter* modelStack =
				    setupModelStackWithTimelineCounter(modelStackMemory, song, activeClip);
				activeClip->finishLinearRecording(modelStack);
				activeClip->expectNoFurtherTicks(song);
				activeClip->activeIfNoSolo = false;
			}
			recordingInArrangement = false;
			return;
		}

		const int32_t takePos = take->pos;
		int32_t lengthSoFarInternalTicks = actualEndPosInternalTicks - takePos;

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, song, activeClip);
		activeClip->finishLinearRecording(modelStack);

		activeClip->expectNoFurtherTicks(song);
		activeClip->activeIfNoSolo = false;

		uint32_t xZoom = song->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

		int32_t alternativeLongerLength = 0;

		bool hadToShuffleOver = false;

		// Round to nearest square at current zoom level
		int32_t quantizedEndPos = (actualEndPosInternalTicks + (xZoom >> 1)) / xZoom * xZoom;

		// But if that's taken us back to or before the clipInstance start, go forward a square
		if (quantizedEndPos <= takePos) {
			quantizedEndPos += xZoom;
			hadToShuffleOver = true;
		}

		// But if we're not overlapping the next instance...
		const deluge::model::InstanceList instances = deluge::model::instances_of(*song, *this);
		const int32_t next = instances.first_at_or_after(takePos + 1);
		const std::optional<deluge::model::InstanceView> nextClipInstance =
		    next < instances.size() ? std::optional{instances[next]} : std::nullopt;
		if (nextClipInstance) {
			if (nextClipInstance->pos < quantizedEndPos) {

				hadToShuffleOver = true;

				// If can go back a whole square, do that
				int32_t backOneSquare = quantizedEndPos - xZoom;
				if (backOneSquare > takePos) {
					quantizedEndPos = backOneSquare;
				}

				// Otherwise, go back just to the start of this next instance
				else {
					quantizedEndPos = nextClipInstance->pos;
				}
			}
		}

		// If we didn't have to do any extra adjusting above, and we rounded backwards, possibly give another later
		// option
		if (!hadToShuffleOver && actualEndPosInternalTicks > quantizedEndPos) {
			int32_t alternativeLaterEndPos = quantizedEndPos + xZoom;

			// But, if that'll interfere with the next clip, adjust
			if (nextClipInstance && nextClipInstance->pos < alternativeLaterEndPos) {
				alternativeLaterEndPos = nextClipInstance->pos;

				// And if that's ended up just being the same as our main option, ditch it
				if (alternativeLaterEndPos == quantizedEndPos) {
					goto skipThat;
				}
			}

			alternativeLongerLength = alternativeLaterEndPos - takePos;
		}
skipThat:
		{}
		activeClip->quantizeLengthForArrangementRecording(modelStack, lengthSoFarInternalTicks, timeRemainder,
		                                                  quantizedEndPos - takePos, alternativeLongerLength);

		// The take's instance ends at the Clip's new length; the commit records the change in the RECORD step
		deluge::channel::set_open_take_instance(*this, *activeClip, activeClip->loopLength(), true);

		recordingInArrangement = false;
	}
}

void Output::endArrangementPlayback(Song* song, int32_t actualEndPos, uint32_t timeRemainder) {

	if (!activeClip) {
		return;
	}

	if (!recordingInArrangement) {

		// See if a instance was already playing
		const deluge::model::InstanceList instances = deluge::model::instances_of(*song, *this);
		const int32_t i = instances.first_at_or_after(actualEndPos) - 1;
		if (i >= 0 && instances[i].clip) {
			const int32_t endPos = instances[i].pos + instances[i].length;
			if (endPos > actualEndPos) {
				instances[i].clip->expectNoFurtherTicks(song);
			}
		}
	}

	endAnyArrangementRecording(song, actualEndPos, timeRemainder);
}

Clip* Output::getActiveClip() const {
	return activeClip;
}

void Output::loadAllAudioFiles(bool mayActuallyReadFiles, deluge::storage::AudioLoadContext* context) {
	deluge::storage::BlockingSampleLoad load{mayActuallyReadFiles, context};
	(void)walkSampleDemands(load);
	if (doc() != nullptr && currentSong != nullptr) {
		deluge::bridge::recordLoadedOutput(*this, *currentSong); // what the load made of its sounds
	}
}

void Output::setId(uint32_t id) {
	AudioExcludedSection section; // the render's lists count only the members with an id
	if (!id_) {
		deluge::bridge::mark_topology_dirty();
	}
	id_ = id;
}
