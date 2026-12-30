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

#include "model/instrument/melodic_instrument.h"
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_follow.h"
#include "io/midi/ui_receivers.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/bend_range_for.h"
#include "model/edits/edit.h"
#include "model/edits/note_address_for.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/instrument/live_note.h"
#include "model/instrument/midi_instrument.h"
#include "model/lane_owner.h"
#include "model/note/held_region.h"
#include "model/note/mpe_capture.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "processing/players/clip_player.h"
#include "project/doc_output.h"
#include "project/keyboard_state.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/record_store.h"
#include "project/while_recording.h"
#include "util/misc.h"
import std.compat;

namespace {

/// @brief The input a song save writes for @p instrument: the one @p song's table holds for it, or its own when
/// @p song does not hold it (an instrument loaded outside it has no table).
/// @param instrument The instrument being saved.
/// @param song       The song being saved.
/// @return The input command; empty when the table holds none for it.
deluge::project::MidiCommand savedInput(MelodicInstrument& instrument, Song& song) {
	if (!deluge::bridge::holdsOutput(song, instrument)) {
		return deluge::bridge::command_of(instrument.midiInput);
	}
	const deluge::project::Mapping* input =
	    song.project.mappings.find(deluge::project::TrackInputTarget{*instrument.id()});
	return input != nullptr ? input->source : deluge::project::MidiCommand{};
}

} // namespace

bool MelodicInstrument::writeMelodicInstrumentAttributesToFile(Serializer& writer, Clip* clipForSavingOutputOnly,
                                                               Song* song) {
	Instrument::writeDataToFile(writer, clipForSavingOutputOnly, song);
	if (!clipForSavingOutputOnly) {

		// Annoyingly, I used one-off tag names here, rather than it conforming to what the LearnedMIDI class now uses.
		// Channel gets written here as an attribute. Device, gets written below, as a tag.
		const deluge::project::MidiCommand input = savedInput(*this, *song);
		if (input.contains_something()) {
			if (input.channel_or_zone >= 16) { // an MPE zone
				char const* zoneText = (input.channel_or_zone == MIDI_CHANNEL_MPE_LOWER_ZONE) ? "lower" : "upper";
				writer.writeAttribute("inputMPEZone", zoneText);
			}
			else {
				writer.writeAttribute("inputMidiChannel", input.channel_or_zone);
			}
		}
		// A clipless track's ranges, only where one was set (P5-4a2c3b3): a file with none is as before
		if (doc() != nullptr) {
			if (doc()->bend_range) {
				writer.writeAttribute("bendRange", *doc()->bend_range);
			}
			if (doc()->bend_range_mpe) {
				writer.writeAttribute("bendRangeMPE", *doc()->bend_range_mpe);
			}
		}
	}

	return false;
}

void MelodicInstrument::writeMelodicInstrumentTagsToFile(Serializer& writer, Clip* clipForSavingOutputOnly,
                                                         Song* song) {

	if (!clipForSavingOutputOnly) {
		// Annoyingly, I used one-off tag names here, rather than it conforming to what the LearnedMIDI class now uses.
		// Device gets written here as a tag. Channel got written above, as an attribute.
		const deluge::project::MidiCommand input = savedInput(*this, *song);
		if (input.contains_something() && input.device) {
			deluge::bridge::write_reference(writer, "inputMidiDevice", *input.device);
		}
	}
}

void MelodicInstrument::seedDocOutputIdentity() {
	Instrument::seedDocOutputIdentity();
	if (doc() == nullptr) {
		return;
	}
	// Taken once: the record is the ranges' home from here, which a later reseed (a preset swap) must not undo
	if (readBendRanges_[BEND_RANGE_MAIN]) {
		writeDoc()->bend_range = readBendRanges_[BEND_RANGE_MAIN];
	}
	if (readBendRanges_[BEND_RANGE_FINGER_LEVEL]) {
		writeDoc()->bend_range_mpe = readBendRanges_[BEND_RANGE_FINGER_LEVEL];
	}
	readBendRanges_ = {};
}

bool MelodicInstrument::readTagFromFile(Deserializer& reader, char const* tagName) {

	// Annoyingly, I used one-off tag names here, rather than it conforming to what the LearnedMIDI class now uses.
	if (!strcmp(tagName, "inputMidiChannel")) {
		midiInput.channelOrZone = reader.readTagOrAttributeValueInt();
		reader.exitTag();
	}
	else if (!strcmp(tagName, "inputMPEZone")) {
		midiInput.readMPEZone(reader);
		reader.exitTag();
	}
	else if (!strcmp(tagName, "bendRange") || !strcmp(tagName, "bendRangeMPE")) {
		readBendRanges_[strcmp(tagName, "bendRange") == 0 ? BEND_RANGE_MAIN : BEND_RANGE_FINGER_LEVEL] =
		    reader.readTagOrAttributeValueInt();
		reader.exitTag();
	}
	else if (!strcmp(tagName, "inputMidiDevice")) {
		const MIDIDeviceManager::DeviceRef read = MIDIDeviceManager::readDeviceReferenceFromFile(reader);
		midiInput.cable = read.device;
		midiInput.any_port = read.any_port;
		reader.exitTag();
	}
	else if (Instrument::readTagFromFile(reader, tagName)) {}
	else {
		return false;
	}

	return true;
}

void MelodicInstrument::receivedNote(ModelStackWithTimelineCounter* modelStack, deluge::midi::GroupRef from, bool on,
                                     int32_t midiChannel, MIDIMatchType match, int32_t note, int32_t velocity,
                                     bool shouldRecordNotes, bool* doingMidiThru) {
	int16_t const* mpeValues = zeroMPEValues;
	int16_t const* mpeValuesOrNull = nullptr;
	int32_t highlightNoteValue = -1;
	switch (match) {
	case MIDIMatchType::NO_MATCH:
		return;
	case MIDIMatchType::MPE_MASTER:
	case MIDIMatchType::MPE_MEMBER:
		mpeValues = mpeValuesOrNull = from.group().expression_values(static_cast<uint8_t>(midiChannel)).data();
		// no break
	case MIDIMatchType::CHANNEL: {
		auto* instrumentClip = (InstrumentClip*)activeClip;
		ModelStackWithNoteRow* modelStackWithNoteRow =
		    instrumentClip ? instrumentClip->getNoteRowForYNote(note, modelStack) : modelStack->addNoteRow(0, nullptr);
		const bool showsHighlights = runtimeFeatureSettings.get(RuntimeFeatureSettingType::HighlightIncomingNotes)
		                                 == RuntimeFeatureStateToggle::On
		                             && instrumentClip == getCurrentInstrumentClip();

		if (on) {
			if (showsHighlights) {
				highlightNoteValue = velocity;
			}
			// Notes held for editing on the row take the expression values sent before this note-on (zero for
			// input that is not MPE)
			if (const std::optional<deluge::project::NoteRowAddress> row =
			        deluge::edits::noteRowAddressFor(*modelStackWithNoteRow)) {
				deluge::model::mpe_note_on(*row, std::span<const int16_t, kNumExpressionDimensions>{
				                                     mpeValues, static_cast<size_t>(kNumExpressionDimensions)});
			}

			deluge::model::live_note::NoteOn noteOn{.velocity = velocity,
			                                        .record_mpe = mpeValuesOrNull != nullptr,
			                                        .midi_channel = midiChannel,
			                                        .in_count_in = playbackHandler.count_in_active()};
			std::copy_n(mpeValues, kNumExpressionDimensions, noteOn.mpe.begin());
			(void)deluge::model::live_note::melodic_on(*modelStack, *this, note, noteOn, shouldRecordNotes);
		}
		else {
			if (showsHighlights) {
				highlightNoteValue = 0;
			}
			if (notesAuditioned.contains(note)) {
				if (const std::optional<deluge::project::NoteRowAddress> row =
				        deluge::edits::noteRowAddressFor(*modelStackWithNoteRow)) {
					deluge::model::mpe_note_off(*row);
				}
			}
			deluge::model::live_note::melodic_off(*modelStack, *this, note, velocity, shouldRecordNotes);
		}
		break;
	}
	} // end match switch

	if (deluge::host::midi::control::UiReceivers* const ui = deluge::host::midi::control::ui_receivers();
	    highlightNoteValue != -1 && ui != nullptr) {
		ui->incoming_note(note, static_cast<uint8_t>(highlightNoteValue));
	}
}

void MelodicInstrument::offerReceivedNote(ModelStackWithTimelineCounter* modelStack, deluge::midi::GroupRef from,
                                          bool on, int32_t midiChannel, int32_t note, int32_t velocity,
                                          bool shouldRecordNotes, bool* doingMidiThru) {
	MIDIMatchType match = midiInput.checkMatch(from, midiChannel);
	auto* instrumentClip = static_cast<InstrumentClip*>(activeClip);

	if (match != MIDIMatchType::NO_MATCH) {
		receivedNote(modelStack, from, on, midiChannel, match, note, velocity, shouldRecordNotes, doingMidiThru);
	}
	// In case Norns layout is active show
	// this ignores input differentiation, but since midi learn doesn't work for norns grid
	// you can't set a device
	// norns midigrid mod sends deluge midi note_on messages on channel 16 to update pad brightness
	// (an instrument with no clip, such as a track just added in the arranger, has no layout to check)
	else if (instrumentClip != nullptr && instrumentClip->keyboardState.layout == deluge::project::KeyboardLayout::Norns
	         && instrumentClip->onKeyboardScreen && instrumentClip->output
	         && instrumentClip->output->type == OutputType::MIDI_OUT
	         && ((MIDIInstrument*)instrumentClip->output)->getChannel() == midiChannel) {
		if (deluge::host::midi::control::UiReceivers* const ui = deluge::host::midi::control::ui_receivers();
		    ui != nullptr) {
			ui->norns_note(note, on ? static_cast<uint8_t>(velocity) : 0);
		}
	}
}

void MelodicInstrument::offerReceivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                               deluge::midi::GroupRef from, uint8_t channel, uint8_t data1,
                                               uint8_t data2, bool* doingMidiThru) {
	MIDIMatchType match = midiInput.checkMatch(from, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedPitchBend(modelStackWithTimelineCounter, from, match, channel, data1, data2, doingMidiThru);
	}
}

void MelodicInstrument::receivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                          deluge::midi::GroupRef from, MIDIMatchType match, uint8_t channel,
                                          uint8_t data1, uint8_t data2, bool* doingMidiThru) {
	int32_t newValue;
	switch (match) {

	case MIDIMatchType::NO_MATCH:
		return;
	case MIDIMatchType::MPE_MEMBER:
		// each of these are 7 bit values but we need them to represent the range +-2^31
		newValue = (int32_t)(((uint32_t)data1 | ((uint32_t)data2 << 7)) - 8192) << 18;
		// Unlike for whole-Instrument pitch bend, this per-note kind is a modulation *source*, not the "preset" value
		// for the parameter!
		polyphonicExpressionEventPossiblyToRecord(modelStackWithTimelineCounter, newValue, X_PITCH_BEND, channel,
		                                          MIDICharacteristic::Channel);
		break;
	case MIDIMatchType::MPE_MASTER:
	case MIDIMatchType::CHANNEL:
		// If it's a MIDIInstrtument...
		if (type == OutputType::MIDI_OUT) {
			// .. and it's outputting on the same channel as this MIDI message came in, don't do MIDI thru!
			if (doingMidiThru && ((MIDIInstrument*)this)->getChannel() == channel) {
				*doingMidiThru = false;
			}
		}

		// Still send the pitch-bend even if the Output is muted. MidiInstruments will check for and block this
		// themselves

		newValue = (int32_t)(((uint32_t)data1 | ((uint32_t)data2 << 7)) - 8192) << 18;
		processParamFromInputMIDIChannel(CC_NUMBER_PITCH_BEND, newValue, modelStackWithTimelineCounter,
		                                 deluge::host::midi::control::midi_while_recording());
		break;
	}
}
void MelodicInstrument::offerReceivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                        deluge::midi::GroupRef from, uint8_t channel, uint8_t ccNumber, uint8_t value,
                                        bool* doingMidiThru) {
	MIDIMatchType match = midiInput.checkMatch(from, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedCC(modelStackWithTimelineCounter, from, match, channel, ccNumber, value, doingMidiThru);
	}
}
// match external mod wheel to mono expression y, mpe cc74 to poly expression y
void MelodicInstrument::receivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                   deluge::midi::GroupRef from, MIDIMatchType match, uint8_t channel, uint8_t ccNumber,
                                   uint8_t value, bool* doingMidiThru) {
	int32_t value32 = 0;
	switch (match) {

	case MIDIMatchType::NO_MATCH:
		return;
	case MIDIMatchType::MPE_MEMBER:
		if (ccNumber
		    == CC_EXTERNAL_MPE_Y) { // All other CCs are not supposed to be used for Member Channels, for anything.
			value32 = (value - 64) << 25;
			polyphonicExpressionEventPossiblyToRecord(modelStackWithTimelineCounter, value32, Y_SLIDE_TIMBRE, channel,
			                                          MIDICharacteristic::Channel);

			possiblyRefreshAutomationEditorGrid(ccNumber);

			return;
		}
	case MIDIMatchType::MPE_MASTER:
		[[fallthrough]];
	case MIDIMatchType::CHANNEL:
		// If it's a MIDI Clip...
		if (type == OutputType::MIDI_OUT) {
			// .. and it's outputting on the same channel as this MIDI message came in, don't do MIDI thru!
			if (doingMidiThru && ((MIDIInstrument*)this)->getChannel() == channel) {
				*doingMidiThru = false;
			}
		}
		if (ccNumber == CC_EXTERNAL_MOD_WHEEL) {
			// this is the same range as mpe Y axis but unipolar
			value32 = (value) << 24;
			processParamFromInputMIDIChannel(CC_NUMBER_Y_AXIS, value32, modelStackWithTimelineCounter,
			                                 deluge::host::midi::control::midi_while_recording());
			// Don't also pass to ccReveived since it will now be handled by output mono expression in midi
			// clips instead
			return;
		}

		// Still send the cc even if the Output is muted. MidiInstruments will check for and block this
		// themselves
		ccReceivedFromInputMIDIChannel(ccNumber, value, modelStackWithTimelineCounter);

		possiblyRefreshAutomationEditorGrid(ccNumber);
	}
}

void MelodicInstrument::possiblyRefreshAutomationEditorGrid(int32_t ccNumber) {
	// if you're in automation midi clip view and editing the same CC that was just updated
	// by a learned midi knob, then re-render the pads on the automation editor grid
	if (type == OutputType::MIDI_OUT) {
		if (activeClip->selectedParam && static_cast<int32_t>(activeClip->selectedParam->target.id.value) == ccNumber) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		}
	}
}

void MelodicInstrument::offerReceivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                                deluge::midi::GroupRef from, int32_t channel, int32_t value,
                                                int32_t noteCode, bool* doingMidiThru) {
	MIDIMatchType match = midiInput.checkMatch(from, channel);
	if (match != MIDIMatchType::NO_MATCH) {
		receivedAftertouch(modelStackWithTimelineCounter, from, match, channel, value, noteCode, doingMidiThru);
	}
}

// noteCode -1 means channel-wide, including for MPE input (which then means it could still then just apply to
// one note).
void MelodicInstrument::receivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                           deluge::midi::GroupRef from, MIDIMatchType match, int32_t channel,
                                           int32_t value, int32_t noteCode, bool* doingMidiThru) {
	int32_t valueBig = (int32_t)value << 24;
	switch (match) {

	case MIDIMatchType::NO_MATCH:
		return;
	case MIDIMatchType::MPE_MEMBER:
		polyphonicExpressionEventPossiblyToRecord(modelStackWithTimelineCounter, valueBig, Z_PRESSURE, channel,
		                                          MIDICharacteristic::Channel);
		break;
	case MIDIMatchType::MPE_MASTER:
	case MIDIMatchType::CHANNEL:
		// If it's a MIDI Clip...
		if (type == OutputType::MIDI_OUT) {
			// .. and it's outputting on the same channel as this MIDI message came in, don't do MIDI thru!
			if (doingMidiThru && ((MIDIInstrument*)this)->getChannel() == channel) {
				*doingMidiThru = false;
			}
		}

		// Still send the aftertouch even if the Output is muted. MidiInstruments will check for and block this
		// themselves MPE should never send poly aftertouch but we might as well handle it anyway Polyphonic
		// aftertouch gets processed along with MPE
		if (noteCode != -1) {
			polyphonicExpressionEventPossiblyToRecord(modelStackWithTimelineCounter, valueBig, Z_PRESSURE, noteCode,
			                                          MIDICharacteristic::Note);
			// We wouldn't be here if this was MPE input, so we know this incoming polyphonic aftertouch message
			// is allowed
		}

		// Or, channel pressure
		else {
			processParamFromInputMIDIChannel(CC_NUMBER_AFTERTOUCH, valueBig, modelStackWithTimelineCounter,
			                                 deluge::host::midi::control::midi_while_recording());
		}
	}
}

void MelodicInstrument::offerBendRangeUpdate(ModelStack* modelStack, deluge::midi::GroupRef from, int32_t channelOrZone,
                                             int32_t whichBendRange, int32_t bendSemitones) {

	if (midiInput.equalsChannelOrZone(&from.device(), channelOrZone)) {

		ParamManager* paramManager = getParamManager(modelStack->song);
		if (paramManager) { // It could be NULL! - for a CVInstrument.
			ExpressionParamSet* expressionParams = paramManager->getOrCreateExpressionParamSet();
			if (expressionParams) {
				// If existing automation, don't do it.
				if (activeClip) {
					if (whichBendRange == BEND_RANGE_MAIN) {
						if (deluge::bridge::bend_automated_in(*modelStack->song, *activeClip,
						                                      deluge::model::owner_of(*this))) {
							return;
						}
					}
					else { // BEND_RANGE_FINGER_LEVEL
						if (((InstrumentClip*)activeClip)->hasAnyPitchExpressionAutomationOnNoteRows()) {
							return;
						}
					}
				}
				// The active clip's own range, or the clipless track's
				deluge::edits::bendRangeFor(*this, static_cast<InstrumentClip*>(activeClip), nullptr, whichBendRange,
				                            bendSemitones);
			}
		}
	}
}

bool MelodicInstrument::setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) {

	earlyNotes.clear();

	return Instrument::setActiveClip(modelStack, maySendMIDIPGMs);
}

bool MelodicInstrument::isNoteRowStillAuditioningAsLinearRecordingEnded(NoteRow* noteRow) {
	return notesAuditioned.contains(noteRow->heard_y()) && !earlyNotes.contains(noteRow->heard_y());
}

void MelodicInstrument::stopAnyAuditioning(ModelStack* modelStack) {

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addTimelineCounter(activeClip)
	        ->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*this), getParamManager(modelStack->song));

	for (int16_t note : notesAuditioned | std::views::keys) {
		sendNote(modelStackWithThreeMainThings, false, note, nullptr);
	}

	notesAuditioned.clear();
	earlyNotes.clear(); // This is fine, though in a perfect world we'd prefer to just mark the notes as no
	                    // longer active
	if (activeClip) {
		activeClip->expectEvent(); // Because the absence of auditioning here means sequenced notes may play
	}
}

bool MelodicInstrument::isNoteAuditioning(int32_t noteCode) {
	return notesAuditioned.contains(noteCode);
}

void MelodicInstrument::beginAuditioningForNote(ModelStack* modelStack, int32_t note, int32_t velocity,
                                                int16_t const* mpeValues, int32_t fromMIDIChannel,
                                                uint32_t sampleSyncLength) {
	if (!activeClip) {
		return;
	}
	if (isNoteAuditioning(note)) {
		//@todo this could definitely be handled better. Ideally we track both notes.
		// if we don't do this then duplicate mpe notes get stuck
		endAuditioningForNote(modelStack, note, 64);
	}
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(activeClip);
	ModelStackWithNoteRow* modelStackWithNoteRow =
	    ((InstrumentClip*)activeClip)->getNoteRowForYNote(note, modelStackWithTimelineCounter);

	// don't audition this note row if there is a drone note that is currently sounding
	NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
	if (noteRow && noteRow->isDroning(modelStackWithNoteRow->getLoopLength())
	    && deluge::players::row_sounding(*static_cast<InstrumentClip*>(activeClip), *noteRow)) {
		return;
	}

	if (!activeClip || ((InstrumentClip*)activeClip)->allowNoteTails(modelStackWithNoteRow)) {
		notesAuditioned[note] = {
		    .velocity = static_cast<uint8_t>(velocity),
		};
	}

	ParamManager* paramManager = getParamManager(modelStackWithNoteRow->song);
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStackWithNoteRow->addOtherTwoThings(deluge::model::owner_of(*this), paramManager);

	sendNote(modelStackWithThreeMainThings, true, note, mpeValues, fromMIDIChannel, velocity, sampleSyncLength);
}

void MelodicInstrument::endAuditioningForNote(ModelStack* modelStack, int32_t note, int32_t velocity) {

	notesAuditioned.erase(note);
	// if this note was recorded as an early note, then set no longer active
	if (earlyNotes.contains(note)) {
		earlyNotes[note].still_active = false;
	}

	if (!activeClip) {
		return;
	}
	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(activeClip);
	ModelStackWithNoteRow* modelStackWithNoteRow =
	    ((InstrumentClip*)activeClip)->getNoteRowForYNote(note, modelStackWithTimelineCounter);
	NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

	// here we check if this note row has a drone note that is currently sounding
	// in which case we don't want to stop it from sounding
	if (noteRow && noteRow->isDroning(modelStackWithNoteRow->getLoopLength())
	    && deluge::players::row_sounding(*static_cast<InstrumentClip*>(activeClip), *noteRow)) {
		return;
	}

	if (activeClip) {
		activeClip->expectEvent(); // Because the absence of auditioning here means sequenced notes may play
	}

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addTimelineCounter(activeClip)
	        ->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*this), getParamManager(modelStack->song));

	sendNote(modelStackWithThreeMainThings, false, note, nullptr, MIDI_CHANNEL_NONE, velocity);
}

bool MelodicInstrument::isAnyAuditioningHappening() {
	return !notesAuditioned.empty();
}

namespace {
/// The expression dimension input CC @p cc turns: bend, the Y axis, aftertouch; none for any other.
std::optional<uint32_t> expressionDimensionOf(int32_t cc) {
	switch (cc) {
	case CC_NUMBER_PITCH_BEND:
		return 0;
	case CC_NUMBER_Y_AXIS:
		return 1;
	case CC_NUMBER_AFTERTOUCH:
		return 2;
	default:
		return std::nullopt;
	}
}
} // namespace

std::optional<deluge::bridge::LaneTarget>
MelodicInstrument::learnedLaneFor(::Song& song, const deluge::project::OwnerKey& key, int32_t cc, bool create) {
	const std::optional<uint32_t> dimension = expressionDimensionOf(cc);
	if (!dimension) {
		return std::nullopt;
	}
	const deluge::project::ParamAddress address = deluge::project::ParamAddress::of(
	    key.owner, {deluge::project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{*dimension}}, key.clip_id);
	return create ? deluge::bridge::lane_exact(song, address) : deluge::bridge::lane_exact_found(song, address);
}

// Big part of this function is that it can decide to call possiblyCloneForArrangementRecording().
void MelodicInstrument::processParamFromInputMIDIChannel(int32_t cc, int32_t newValue,
                                                         ModelStackWithTimelineCounter* modelStack,
                                                         deluge::project::WhileRecording whileRecording) {

	int32_t modPos = 0;
	int32_t modLength = 0;

	if (modelStack->timelineCounterIsSet()) {
		modelStack->getTimelineCounter()->possiblyCloneForArrangementRecording(modelStack);

		// Only if this exact TimelineCounter is having automation step-edited, we can set the value for just a
		// region.
		if (const std::optional<deluge::model::HeldRegion> held =
		        deluge::model::held_region_for(*modelStack->getTimelineCounter())) {
			modPos = static_cast<int32_t>(held->pos);
			modLength = static_cast<int32_t>(held->length);
		}
	}

	// The owner the input's lanes are in: the clip (its take, once cloned), or with none the backed-up params.
	const std::optional<deluge::project::ParamAddress> owner = deluge::edits::ownerAddressAt(
	    modelStack->song, modelStack->timelineCounterIsSet() ? modelStack->getTimelineCounter() : nullptr,
	    deluge::model::owner_of(*this));
	const std::optional<deluge::bridge::LaneTarget> lane =
	    owner ? learnedLaneFor(*modelStack->song, deluge::project::OwnerKey::of(*owner), cc, true) : std::nullopt;

	if (lane && lane->auto_param != nullptr) {
		// mayDelete=false: this value may need to be re-output as MIDI, so don't prune nodes in a linear run.
		deluge::edits::Context editCtx{*currentSong, currentSong->project};
		if (const std::optional<deluge::project::ParamAddress> editAddress = deluge::edits::addressFor(*lane)) {
			deluge::edits::SetParamValue edit{*editAddress,       newValue,
			                                  whileRecording,     modPos,
			                                  modLength,          deluge::edits::SetParamValue::Resolve::EXACT,
			                                  /*mayDelete=*/false};
			deluge::edits::apply(editCtx, edit);
		}
	}
}

ArpeggiatorSettings* MelodicInstrument::getArpSettings(InstrumentClip* clip) {
	if (clip) {
		return &clip->arpSettings;
	}
	else if (activeClip) {
		return &((InstrumentClip*)activeClip)->arpSettings;
	}
	else {
		return nullptr;
	}
}

bool expressionValueChangesMustBeDoneSmoothly = false; // Wee bit of a workaround

// Ok this is similar to processParamFromInputMIDIChannel(), above, but for MPE. It's different because one
// input message might have multiple AutoParams it applies to (i.e. because the member channel might have
// multiple notes / NoteRows). And also because the AutoParam is allowed to not exist at all - e.g. if there's
// no NoteRow for the note
// - but we still want to cause a sound change in response to the message.
void MelodicInstrument::polyphonicExpressionEventPossiblyToRecord(ModelStackWithTimelineCounter* modelStack,
                                                                  int32_t newValue, int32_t expressionDimension,
                                                                  int32_t channelOrNoteNumber,
                                                                  MIDICharacteristic whichCharacteristic) {
	expressionValueChangesMustBeDoneSmoothly = true;

	// If recording, we send the new value to the AutoParam, which will also sound that change right now.
	if (modelStack->timelineCounterIsSet() && playbackHandler.isEitherClockActive()
	    && playbackHandler.recording != RecordingMode::OFF) {
		modelStack->getTimelineCounter()->possiblyCloneForArrangementRecording(modelStack);

		for (int32_t n = 0; n < static_cast<int32_t>(arpeggiator.notes.size()); n++) {
			ArpNote* arpNote = &arpeggiator.notes[n];
			if (arpNote->inputCharacteristics[util::to_underlying(whichCharacteristic)]
			    == channelOrNoteNumber) { // If we're actually identifying by MIDICharacteristic::Note, we could
			                              // do a much faster search,
				// but let's not bother - that's only done when we're receiving MIDI polyphonic aftertouch
				// messages, and there's hardly much to search through.
				ModelStackWithNoteRow* modelStackWithNoteRow =
				    ((InstrumentClip*)modelStack->getTimelineCounter())
				        ->getNoteRowForYNote(
				            arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::Note)],
				            modelStack); // No need to create - it should already exist if they're recording a
							             // note here.
				NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
				if (noteRow) {
					bool success = noteRow->recordPolyphonicExpressionEvent(
					    modelStackWithNoteRow, newValue, expressionDimension, false,
					    deluge::host::midi::control::midi_while_recording());
					if (success) {
						continue;
					}
				}

				// If still here, that didn't work, so just send it without recording.
				polyphonicExpressionEventOnChannelOrNote(
				    newValue, expressionDimension,
				    arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::Note)],
				    MIDICharacteristic::Note);
			}
		}
	}

	// Or if not recording, just sound the change ourselves here (as opposed to the AutoParam doing it).
	else {
		polyphonicExpressionEventOnChannelOrNote(newValue, expressionDimension, channelOrNoteNumber,
		                                         whichCharacteristic);
	}

	expressionValueChangesMustBeDoneSmoothly = false;
}
