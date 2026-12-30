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

#include "model/drum/drum.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include "io/midi/learned_midi.h"
#include "io/midi/ui_receivers.h"
#include "libdeluge/system.h"
#include "model/drum/expression_combine.h"
#include "model/edits/write_recorder.h"
#include "model/song/song.h"

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/topology/track_plays.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_set.h"
#include "project/capture_stores.h"
#include "project/doc_drum.h" // complete DocDrum type — the authoritative store for the drum name
#include "project/mapping_table.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
import std.compat;
#include <string.h>
import deluge.dsp.core;

Drum::Drum(DrumType newType) : type(newType), arpeggiator(), arpSettings() {

	earlyNoteVelocity = 0;
	earlyNoteStillActive = false;

	auditioned = false;
	lastMIDIChannelAuditioned = MIDI_CHANNEL_NONE;

	kit = nullptr;

	memset(lastExpressionInputsReceived, 0, sizeof(lastExpressionInputsReceived));
}

// The single write funnel for the drum name: the authoritative `DrumIdentity::name`, or, for a drum not yet bound (a
// synth preset read into a kit row before the song adopts it), the name it holds until Song::adoptDrum binds it.
void Drum::setName(const char* newName) {
	(doc() != nullptr ? writeDoc()->identity.write().name : unbound_name_) = newName;
}
void Drum::setName(std::string_view newName) {
	(doc() != nullptr ? writeDoc()->identity.write().name : unbound_name_).assign(newName);
}
void Drum::setName(std::string&& newName) {
	(doc() != nullptr ? writeDoc()->identity.write().name : unbound_name_) = std::move(newName);
}

const deluge::project::DocDrum* Drum::doc() const {
	return model_ != nullptr && id_ ? model_->drum_structure.find(*id_) : nullptr;
}

deluge::project::RecordWriter<deluge::project::DocDrum> Drum::writeDoc() {
	return model_->drum_structure.write(*id_, deluge::edits::sink<deluge::project::DrumRecords>(*model_));
}

const std::string& Drum::name() const {
	return doc() != nullptr ? doc()->identity->name : unbound_name_;
}

void Drum::take_unbound_name() {
	if (doc() != nullptr && doc()->identity->name.empty() && !unbound_name_.empty()) {
		writeDoc()->identity.write().name = std::move(unbound_name_);
	}
	unbound_name_.clear();
}

void Drum::writeDrumTagsToFile(Serializer& writer, bool savingSong) {
	// Called by subclasses to handle all the shared tags (except for MIDI commands).
	writer.writeAttribute("name", name().c_str());
	// Stable per-song serial identity, written only as part of a song (an intra-song reference; meaningless in a
	// standalone kit/preset file). Lazily assigned in Kit::writeDrumToFile before this call, so a value present here
	// under savingSong is always song-scoped.
	if (savingSong && id().has_value()) {
		writer.writeAttribute("id", *id());
	}
}

void Drum::writeMIDICommandsToFile(Serializer& writer, Song* song) {
	if (song == nullptr || !deluge::bridge::holdsDrum(*song, *this)) {
		midiInput.writeNoteToFile(writer, "midiInput");
		muteMIDICommand.writeNoteToFile(writer, "midiMuteCommand");
		return;
	}
	auto write = [&](const deluge::project::MappingTarget& target, char const* tagName) {
		if (const deluge::project::Mapping* entry = song->project.mappings.find(target)) {
			deluge::bridge::write_command(writer, tagName, entry->source, MIDI_MESSAGE_NOTE);
		}
	};
	write(deluge::project::LaneInputTarget{*id()}, "midiInput");
	write(deluge::project::DrumMuteTarget{*id()}, "midiMuteCommand");
}

bool Drum::readDrumTagFromFile(Deserializer& reader, char const* tagName) {
	if (!strcmp(tagName, "name")) {
		std::string name;
		reader.readTagOrAttributeValueString(name);
		setName(std::move(name)); // the bound DocDrum's, or held until the drum is adopted
		reader.exitTag("name");
	}
	else if (!strcmp(tagName, "midiMuteCommand")) {
		muteMIDICommand.readNoteFromTree(*deluge::storage::treeReaderOf(reader).currentValue(), reader);
		reader.exitTag();
	}
	else if (!strcmp(tagName, "midiInput")) {
		midiInput.readNoteFromTree(*deluge::storage::treeReaderOf(reader).currentValue(), reader);
		reader.exitTag();
	}
	else if (!strcmp(tagName, "id")) {
		// Stable per-song serial identity (see Drum::id). Song::syncSerialIdCountersFromLoaded advances the
		// drum id counter past all loaded ids after the load completes. A drum already bound took its id when it was
		// adopted (from this tag, or a fresh one where this tag's id was another drum's), so the tag leaves it.
		const int32_t id = reader.readTagOrAttributeValueInt();
		if (doc() == nullptr) {
			setId(id);
		}
		reader.exitTag("id");
	}
	else {
		return false;
	}

	return true;
}

void Drum::recordNoteOnEarly(int32_t velocity, bool noteTailsAllowed) {
	earlyNoteVelocity = velocity;
	earlyNoteStillActive = noteTailsAllowed;
}

void Drum::drumWontBeRenderedForAWhile() { // This is virtual, and gets extended in SoundDrum
	killAllVoices();
}

extern bool expressionValueChangesMustBeDoneSmoothly;

void Drum::getCombinedExpressionInputs(int16_t* combined) {
	for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
		combined[i] = combined_expression(lastExpressionInputsReceived[0][i], lastExpressionInputsReceived[1][i]);
	}
}

void Drum::expressionEventPossiblyToRecord(ModelStackWithTimelineCounter* modelStack, int16_t newValue,
                                           int32_t expressionDimension, int32_t level) {

	// Ok we have to first combine the expression inputs that the user might have sent at both MPE/polyphonic/finger
	// level, *and* at channel/instrument level. Yes, we combine these here at the input before the data gets recorded
	// or sounded, because unlike for Instruments, we're a Drum, and all we have is the NoteRow level to store this
	// stuff.
	lastExpressionInputsReceived[level][expressionDimension] = newValue >> 8; // Store value
	int32_t combinedValue =
	    (int32_t)newValue + ((int32_t)lastExpressionInputsReceived[!level][expressionDimension] << 8);
	// The Q15 sum lifted to Q31, held to 16 bits first
	combinedValue = as_wrap<deluge::dsp::Q<31>>(clamp_bits<16>(deluge::dsp::Q<15>::from_raw(combinedValue))).raw();

	expressionValueChangesMustBeDoneSmoothly = true;

	// If recording, we send the new value to the AutoParam, which will also sound that change right now.
	if (modelStack
	        ->timelineCounterIsSet()) { // && playbackHandler.isEitherClockActive() && playbackHandler.recording) {
		modelStack->getTimelineCounter()->possiblyCloneForArrangementRecording(modelStack);

		ModelStackWithNoteRow* modelStackWithNoteRow =
		    kit != nullptr && lane()
		        ? deluge::bridge::drum_stack_on(*modelStack, *kit,
		                                        static_cast<InstrumentClip*>(modelStack->getTimelineCounter()), *lane())
		        : nullptr;
		NoteRow* noteRow = modelStackWithNoteRow != nullptr ? modelStackWithNoteRow->getNoteRowAllowNull() : nullptr;
		if (!noteRow) {
			goto justSend;
		}

		bool success =
		    noteRow->recordPolyphonicExpressionEvent(modelStackWithNoteRow, combinedValue, expressionDimension, true,
			                                         deluge::host::midi::control::midi_while_recording());
		if (!success) {
			goto justSend;
		}
	}

	// Or if not recording, just sound the change ourselves here (as opposed to the AutoParam doing it).
	else {
justSend:
		expressionEvent(combinedValue, expressionDimension); // Virtual function
	}

	expressionValueChangesMustBeDoneSmoothly = false;
}

void Drum::setId(uint32_t id) {
	AudioExcludedSection section; // the render's lists count only the members with an id
	if (!id_) {
		deluge::bridge::mark_topology_dirty();
	}
	id_ = id;
}

PLACE_SDRAM_TEXT ArpGeneratedState Drum::arpGeneratedAsPlayed() const {
	const AudioExcludedSection section; // the render's arp generates as it plays
	return static_cast<const ArpGeneratedState&>(arpSettings);
}

PLACE_SDRAM_TEXT ArpeggiatorSettings Drum::recordedArp() const {
	if (doc() == nullptr) {
		return arpSettings; // the holder of a drum not yet bound, which the render does not reach
	}
	return deluge::model::recorded_arp(*this);
}

PLACE_SDRAM_TEXT ArpeggiatorSettings Drum::arpAsSaved() const {
	ArpeggiatorSettings arp = recordedArp();
	if (doc() != nullptr) {
		static_cast<ArpGeneratedState&>(arp) = arpGeneratedAsPlayed();
	}
	return arp;
}
