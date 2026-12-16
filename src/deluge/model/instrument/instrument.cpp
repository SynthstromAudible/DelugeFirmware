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

#include "model/instrument/instrument.h"
#include "definitions_cxx.hpp"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/clip_player.h"
#include "processing/players/player_block.h"
#include "project/doc_output.h" // complete DocOutput type for seedDocOutputIdentity + setters
#include "project/lane_write_scope.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/deserializer.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include "util/string.h"
#include <cstdint>
#include <cstring>
#include <new>
#include <string_view>

/*
Instrument::~Instrument() {
    // Arrangement-only Clips won't get deallocated here - that'll happen from the Song.
    // instances will all get deallocated by the vector destructor
}
*/

deluge::players::OwnerPlayers Instrument::playersFor(Clip& clip) {
	return {.clip = static_cast<Clip*>(clipPlayer_.clip()) == &clip ? &clipPlayer_ : nullptr};
}

deluge::players::OwnerPlayers Instrument::playersFor(InstrumentClip& clip, NoteRow& row) {
	return {.clip = clipPlayer_.clip() == &clip ? &clipPlayer_ : nullptr, .row = &row};
}

// Called (via virtual dispatch, since Output::seedDocOutputIdentity() is virtual) from adoptOutput's load-bridge seed
// and the clone/replace blocks in song.cpp that bulk-copy fields between Outputs without going through a setter.
bool Instrument::setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) {
	const bool clipChanged = Output::setActiveClip(modelStack, maySendMIDIPGMs);
	if (clipChanged) {
		auto* clip = static_cast<InstrumentClip*>(activeClip);
		// Room for the clip's rows where the render is not running this (a launch on the render binds into the room
		// the interaction tier made for the instrument's clips: players::reserveExpressionRoom)
		if (clip != nullptr && !deluge::memory::onRenderTier()) {
			clipPlayer_.reserve_rows(
			    deluge::players::rowRoomFor(type, static_cast<int32_t>(std::ssize(clip->noteRows))));
		}
		clipPlayer_.bind(clip);
	}
	return clipChanged;
}

void Instrument::seedDocOutputIdentity() {
	Output::seedDocOutputIdentity();
	if (doc() != nullptr) {
		writeDoc()->identity.write().dir_path = dirPath;
		writeDoc()->identity.write().default_velocity = defaultVelocity;
	}
}

void Instrument::projectRecord(Song& song) {
	Output::projectRecord(song);
	if (doc() != nullptr) {
		dirPath = doc()->identity->dir_path;
		defaultVelocity = doc()->identity->default_velocity;
	}
}

void Instrument::setDirPath(std::string_view newPath) {
	dirPath = newPath;
	if (doc() != nullptr) {
		writeDoc()->identity.write().dir_path = dirPath;
	}
}
void Instrument::setDefaultVelocity(uint8_t v) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Runtime}; // the velocity the instrument remembers as it is played
	defaultVelocity = v;
	if (doc() != nullptr) {
		writeDoc()->identity.write().default_velocity = v;
	}
}

// Returns whether subslot changed
void Instrument::beenEdited(bool shouldMoveToEmptySlot) {
	editedByUser = true;
}

bool Instrument::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {
	// midi channels are always saved, either to the midi preset or the song
	if (type == OutputType::MIDI_OUT) {
		char const* slotXMLTag = getSlotXMLTag();
		// Read the identity record's channel when bound (rebuild-at-save); fall back to the native field when
		// unbound. Feed the record's channel into the same zone/internalDest/numeric branching (native and
		// record are always in sync when bound, since every write funnels through setChannel()).
		int32_t channelToSave = doc() != nullptr ? doc()->device->channel : ((NonAudioInstrument*)this)->getChannel();
		if (((MIDIInstrument*)this)->sendsToMPE()) {
			writer.writeAttribute(slotXMLTag, (channelToSave == MIDI_CHANNEL_MPE_LOWER_ZONE) ? "lower" : "upper");
		}
		else if (((MIDIInstrument*)this)->sendsToInternal()) {
			switch (channelToSave) {
			case MIDI_CHANNEL_TRANSPOSE:
				writer.writeAttribute(slotXMLTag, "transpose");
				break;
			default:
				writer.writeAttribute(slotXMLTag, channelToSave);
			}
		}
		else {
			writer.writeAttribute(slotXMLTag, channelToSave);
		}
		char const* subSlotTag = getSubSlotXMLTag();
		if (subSlotTag) {
			// Read the identity record's channel_suffix when bound; fall back to the native field.
			writer.writeAttribute(subSlotTag, doc() != nullptr ? doc()->device->channel_suffix
			                                                   : ((MIDIInstrument*)this)->channelSuffix);
		}
	}
	// saving song
	if (!clipForSavingOutputOnly) {
		// Read the identity record's name when bound (rebuild-at-save); fall back to the native field when unbound.
		bool hasPresetName = doc() != nullptr ? !doc()->identity->name.empty() : !name.empty();
		if (hasPresetName) {
			writer.writeAttribute("presetName", doc() != nullptr ? doc()->identity->name.c_str() : name.c_str());
		}
		if (type == OutputType::CV) {
			char const* slotXMLTag = getSlotXMLTag();
			// Read the identity record's channel when bound; fall back to the native field.
			writer.writeAttribute(slotXMLTag, doc() != nullptr ? doc()->device->channel
			                                                   : ((NonAudioInstrument*)this)->getChannel());
		}
		// Read the identity record's dir_path/default_velocity when bound (rebuild-at-save); fall back to the native
		// field when unbound.
		bool hasDirPath = doc() != nullptr ? !doc()->identity->dir_path.empty() : !dirPath.empty();
		if (hasDirPath && (type == OutputType::SYNTH || type == OutputType::KIT)) {
			writer.writeAttribute("presetFolder",
			                      doc() != nullptr ? doc()->identity->dir_path.c_str() : dirPath.c_str());
		}
		writer.writeAttribute("defaultVelocity",
		                      doc() != nullptr ? doc()->identity->default_velocity : defaultVelocity);
	}

	return Output::writeDataToFile(writer, clipForSavingOutputOnly, song);
}

bool Instrument::readTagFromFile(Deserializer& reader, char const* tagName) {

	char const* slotXMLTag = getSlotXMLTag();
	char const* subSlotXMLTag = getSubSlotXMLTag();

	if (!strcmp(tagName, slotXMLTag)) {
		int32_t slotHere = reader.readTagOrAttributeValueInt();
		std::string slotChars;
		slotChars = deluge::string::fromInt(slotHere, 3);
		slotChars.append(name);
		name = slotChars;
	}

	// getSubSlotXMLTag() returns null for instruments without a sub-slot concept (e.g. CV) - don't strcmp against null.
	else if (subSlotXMLTag && !strcmp(tagName, subSlotXMLTag)) {
		int32_t subSlotHere = reader.readTagOrAttributeValueInt();
		if (subSlotHere >= 0 && subSlotHere < 26) {
			char buffer[2];
			buffer[0] = 'A' + subSlotHere;
			buffer[1] = 0;
			name.append(buffer);
		}
	}

	else if (!strcmp(tagName, "defaultVelocity")) {
		defaultVelocity = reader.readTagOrAttributeValueInt();
		if (defaultVelocity == 0 || defaultVelocity >= 128) {
			defaultVelocity = FlashStorage::defaultVelocity;
		}
	}

	else if (!strcmp(tagName, "presetFolder")) {
		reader.readTagOrAttributeValueString(dirPath);
	}

	else {
		return Output::readTagFromFile(reader, tagName);
	}

	reader.exitTag();
	return true;
}

Clip* Instrument::createNewClipForArrangementRecording(ModelStack* modelStack) {

	// Allocate memory for Clip
	void* clipMemory = deluge::memory::alloc_fast(sizeof(InstrumentClip));
	if (!clipMemory) {
		return nullptr;
	}

	ParamManager newParamManager;

	// For synths and kits, there'll be an existing ParamManager, and we can clone it. But for MIDI and CV, there might
	// not be, and we don't want to clone it. Instead, the call to setInstrument will create one.

	if (type == OutputType::SYNTH || type == OutputType::KIT) {

		Error error = newParamManager.cloneParamCollectionsFrom(getParamManager(modelStack->song), false, true);

		if (error != Error::NONE) {
			delugeDealloc(clipMemory);
			return nullptr;
		}
	}
	else if (type == OutputType::CV) {
		if (getActiveClip()) {
			newParamManager.cloneParamCollectionsFrom(&getActiveClip()->paramManager, false,
			                                          true); // Because we want the bend ranges
		}
	}

	InstrumentClip* newInstrumentClip = new (clipMemory) InstrumentClip(*modelStack->song);

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(newInstrumentClip);

	newInstrumentClip->setInstrument(this, modelStackWithTimelineCounter->song, &newParamManager);
	newInstrumentClip->setupAsNewKitClipIfNecessary(
	    modelStackWithTimelineCounter); // Fix added Sept 2020 to stop Kits from screwing up when recording in Arranger.
	                                    // Michael B discovered. Also could cause E314

	return newInstrumentClip;
}
