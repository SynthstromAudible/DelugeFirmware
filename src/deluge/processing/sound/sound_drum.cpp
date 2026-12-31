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

#include "processing/sound/sound_drum.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "model/action/action_logger.h"
#include "model/action/rebuilt_sample_loads.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/audition_holds.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/project_bridge/baseline_codec.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "model/voice/voice_part.h"
#include "processing/engines/audio_engine.h"
#include "project/doc_drum.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"
#include "project/main_keys.h"
#include "storage/audio/blocking_sample_load.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "util/misc.h"
#include <cstddef>
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;
#include <cstring>

const std::string& SoundDrum::path() const {
	return doc() != nullptr ? doc()->identity->path : unbound_path_;
}

void SoundDrum::set_path(std::string path) {
	(doc() != nullptr ? writeDoc()->identity.write().path : unbound_path_) = std::move(path);
}

void SoundDrum::take_unbound_path() {
	if (doc() != nullptr && doc()->identity->path.empty() && !unbound_path_.empty()) {
		writeDoc()->identity.write().path = std::move(unbound_path_);
	}
	unbound_path_.clear();
}

bool SoundDrum::readTagFromFile(Deserializer& reader, char const* tagName) {
	if (!strcmp(tagName, "path")) {
		std::string read;
		reader.readTagOrAttributeValueString(read);
		set_path(std::move(read));
		reader.exitTag("path");
	}
	else if (readDrumTagFromFile(reader, tagName)) {
		// Delegation is also considered a success.
	}
	else {
		return false;
	}

	return true;
}

void SoundDrum::resetTimeEnteredState() {
	// the sound drum might have multiple voices sounding, but only one will be sustaining and switched to hold
	editableVoicePool().for_each(
	    [](SoundVoice& voice) { voice.kernel.reset_envelope0_time_entered(AudioEngine::voiceClock()); });
}

void SoundDrum::noteOn(ModelStackWithThreeMainThings* modelStack, uint8_t velocity, int16_t const* mpeValues,
                       int32_t fromMIDIChannel, uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate) {

	// If part of a Kit, and in choke mode, choke other drums
	if (config().voicing.polyphony == PolyphonyMode::Choke && (kit != nullptr)) {
		kit->choke();
	}

	Sound::noteOn(modelStack, &arpeggiator, kNoteForDrum, mpeValues, sampleSyncLength, ticksLate, samplesLate, velocity,
	              fromMIDIChannel);
}

void SoundDrum::noteOff(ModelStackWithThreeMainThings* modelStack, int32_t velocity) {
	Sound::noteOff(modelStack, &arpeggiator, kNoteForDrum);
}

extern bool expressionValueChangesMustBeDoneSmoothly;

void SoundDrum::expressionEvent(int32_t newValue, int32_t expressionDimension) {
	AudioExcludedSection section; // the voices' and the arpeggiator's values change together
	int32_t s = expressionDimension + util::to_underlying(PatchSource::X);

	// sourcesChanged |= 1 << s; // We'd ideally not want to apply this to all voices though...
	editableVoicePool().for_each([&](SoundVoice& voice) {
		if (expressionValueChangesMustBeDoneSmoothly) {
			voice.kernel.expression_event_smooth(newValue, s);
		}
		else {
			voiceExpressionImmediate(voice, newValue, s);
		}
	});

	// Must update MPE values in Arp too - useful either if it's on, or if we're in true monophonic mode - in either
	// case, we could need to suddenly do a note-on for a different note that the Arp knows about, and need these MPE
	// values.
	arpeggiator.active_note.mpeValues[expressionDimension] = newValue >> 16;
}

void SoundDrum::polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
                                                         int32_t channelOrNoteNumber,
                                                         MIDICharacteristic whichCharacteristic) {
	// Because this is a Drum, we disregard the noteCode (which is what channelOrNoteNumber always is in our case - but
	// yeah, that's all irrelevant.
	expressionEvent(newValue, expressionDimension);

	sendPolyphonicExpressionToMidiOut(newValue, expressionDimension, channelOrNoteNumber, whichCharacteristic);
}

void SoundDrum::killAllVoices() {
	Sound::killAllVoices();
	arpeggiator.reset();
}

void SoundDrum::setupPatchingForAllParamManagers(Song* song) {
	song->setupPatchingForAllParamManagersForDrum(this);
}

void SoundDrum::projectRecord() {
	const deluge::project::DocDrum* record = doc();
	if (record == nullptr) {
		return;
	}
	if (followSlot() && kit != nullptr) {
		// The ranges built again load their samples, found as the kit's are (in its folder first). An undo's or redo's
		// bind what is in memory and read the rest in after it: the reversion never waits on the card
		const bool reverting = actionLogger.reverting();
		deluge::storage::BlockingSampleLoad load{!reverting, nullptr};
		(void)kit->walkSampleDemands(load);
		if (reverting) {
			deluge::model::rebuiltSampleLoads.note(*kit);
		}
	}
}

deluge::storage::Walk SoundDrum::walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	return walkSourceDemands(visitor);
}

void SoundDrum::writeToFileAsInstrument(bool savingSong, ParamManager* paramManager) {
	Serializer& writer = GetSerializer();
	writer.writeOpeningTagBeginning("sound", true);
	writer.writeFirmwareVersion();
	writer.writeEarliestCompatibleFirmwareVersion("4.1.0-alpha");
	// A row saved on its own: its knobs are the ones the song it is saved from holds for it.
	ArpeggiatorSettings arp = arpAsSaved();
	Sound::writeToFile(writer, savingSong, paramManager, currentSong, &arp,
	                   doc() != nullptr && doc()->arp ? &*doc()->arp : nullptr, NULL);

	if (savingSong) {}

	writer.writeClosingTag("sound", true, true);
}

void SoundDrum::writeToFile(Serializer& writer, bool savingSong, ParamManager* paramManager, Song* song) {
	writer.writeOpeningTagBeginning("sound", true);
	writeDrumTagsToFile(writer, savingSong);
	// Main's keys of a drum (its choke group) belong to it in a kit, never to the row saved on its own as a synth
	if (doc() != nullptr) {
		auto attributes = deluge::serialization::Value::make_map();
		deluge::project::write_main_keys(*doc()->extras, deluge::project::MainKeyHome::Drum, attributes, attributes);
		writer.writeValue(attributes);
	}

	ArpeggiatorSettings arp = arpAsSaved();
	Sound::writeToFile(writer, savingSong, paramManager, song, &arp,
	                   doc() != nullptr && doc()->arp ? &*doc()->arp : nullptr, path().c_str());

	if (savingSong) {
		Drum::writeMIDICommandsToFile(writer, song);
		deluge::bridge::writeBaselines(writer, *song, deluge::bridge::baselineOwnerOf(*this),
		                               deluge::bridge::BaselineHolder::Sound);
	}

	writer.writeClosingTag("sound", true, true);
}

Error SoundDrum::readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithModControllable* modelStack =
	    setupModelStackWithSong(modelStackMemory, song)->addTimelineCounter(clip)->addModControllableButNoNoteRow(this);

	const deluge::serialization::Value* element = deluge::storage::treeReaderOf(reader).currentElement();
	// A bound drum's arp is the render's: the read starts from the arp as saved (its record, and what it generated:
	// a file may hold some of that alone) and goes to the record, which the take
	// brings to the arp. An unbound drum's arp holds what is read until its adoption records it.
	const bool bound = doc() != nullptr;
	ArpeggiatorSettings read = bound ? arpAsSaved() : ArpeggiatorSettings{ArpeggiatorSettings::UndrawnPattern{}};
	const Error error = Sound::readFromFile(reader, modelStack, readAutomationUpToPos, bound ? &read : &arpSettings);
	if (error == Error::NONE && doc() != nullptr && element != nullptr) {
		deluge::project::keep_main_keys(*element, deluge::project::MainKeyHome::Drum, writeDoc()->extras.write());
	}
	if (error == Error::NONE && doc() != nullptr) {
		// Adopted before it was read, so its record takes what the read settled now.
		deluge::bridge::adoptSoundState(
		    *this, deluge::project::SlotAddress{deluge::project::SlotAddress::Kind::DRUM, *id()}, *song);
		writeDoc()->arp.write() = deluge::bridge::arpRecordOf(read, false);
	}
	return error;
}

// modelStack may be NULL
void SoundDrum::choke(ModelStackWithSoundFlags* modelStack) {
	if (config().voicing.polyphony == PolyphonyMode::Choke) {

		// The clip grid's audition pads keep the drums they hold sounding
		if (deluge::model::live_note::auditioned(*this)) {
			return;
		}

		// Ok, choke it
		fastReleaseAllVoices(modelStack); // Accepts NULL
	}
}

SoundDrum::~SoundDrum() {
#if ALPHA_OR_BETA_VERSION
	// Still in its kit's rendering list: the render would walk into freed memory. Whatever destroys a drum takes it out
	// first (the render's let-go of a retired drum does, by ending its voices).
	deluge::contract::check(!static_cast<RenderingDrumsLink*>(this)->is_linked(), "E461"_f);
#endif
}

void SoundDrum::setSkippingRendering(bool newSkipping) {
	if (kit != nullptr && newSkipping != skippingRendering) {
		if (newSkipping) {
			kit->renderingDrums.remove(this);
		}
		else {
			kit->renderingDrums.add(this);
		}
	}

	Sound::setSkippingRendering(newSkipping);
}

void SoundDrum::drumWontBeRenderedForAWhile() {
	Sound::wontBeRenderedForAWhile();
}

std::string SoundDrum::getDrumName() {
	return name();
}

ParamManagerForTimeline* SoundDrum::playedParams() {
	if (kit != nullptr) {
		return kit->played_params(*this);
	}
	return this == AudioEngine::sampleForPreview ? AudioEngine::paramManagerForSamplePreview : nullptr;
}

ModelStackWithThreeMainThings* SoundDrum::playerOwnerStack(void* memory, ParamManager* manager) {
	// The kit's active clip (the reactions read the params and the sound, not the row)
	Clip* clip = kit != nullptr ? kit->getActiveClip() : nullptr;
	return setupModelStackWithSong(memory, currentSong)
	    ->addTimelineCounter(clip)
	    ->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*static_cast<Drum*>(this)), manager);
}
