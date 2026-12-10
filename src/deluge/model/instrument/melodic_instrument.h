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

#include "io/midi/learned_midi.h"
#include "model/instrument/instrument.h"
#include "modulation/arpeggiator.h"
#include "util/containers.h"

#include <array>
#include <optional>

class PostArpTriggerable;
class NoteRow;
class ModelStackWithAutoParam;
class ModelStackWithThreeMainThings;
class Song;
namespace deluge::bridge {
struct LaneTarget;
}
namespace deluge::project {
struct OwnerKey;
}

class MelodicInstrument : public Instrument {
public:
	explicit MelodicInstrument(OutputType newType) : Instrument(newType) {}

	// Check activeClip before you call!
	// mpeValues must be provided for a note-on (can be 0s). Otherwise, can be NULL pointer
	virtual void sendNote(ModelStackWithThreeMainThings* modelStack, bool isOn, int32_t noteCode,
	                      int16_t const* mpeValues, int32_t fromMIDIChannel = MIDI_CHANNEL_NONE, uint8_t velocity = 64,
	                      uint32_t sampleSyncLength = 0, int32_t ticksLate = 0, uint32_t samplesLate = 0) = 0;

	virtual void ccReceivedFromInputMIDIChannel(int32_t cc, int32_t value, ModelStackWithTimelineCounter* modelStack) {}

	bool writeMelodicInstrumentAttributesToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song);
	void writeMelodicInstrumentTagsToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song);
	bool readTagFromFile(Deserializer& reader, char const* tagName) override;
	/// @brief The base's, and the clipless bend ranges the track's element held, which the read keeps until here.
	void seedDocOutputIdentity() override;

	void offerReceivedNote(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                       bool on, int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
	                       bool* doingMidiThru) override;
	void receivedNote(ModelStackWithTimelineCounter* modelStack, deluge::midi::GroupRef from, bool on,
	                  int32_t midiChannel, MIDIMatchType match, int32_t note, int32_t velocity, bool shouldRecordNotes,
	                  bool* doingMidiThru);
	void offerReceivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                            deluge::midi::GroupRef from, uint8_t channel, uint8_t data1, uint8_t data2,
	                            bool* doingMidiThru) override;
	void receivedPitchBend(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                       MIDIMatchType match, uint8_t channel, uint8_t data1, uint8_t data2, bool* doingMidiThru);
	void offerReceivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                     uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru) override;
	void receivedCC(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                MIDIMatchType match, uint8_t channel, uint8_t ccNumber, uint8_t value, bool* doingMidiThru);
	void offerReceivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                             deluge::midi::GroupRef from, int32_t channel, int32_t value, int32_t noteCode,
	                             bool* doingMidiThru) override;
	void receivedAftertouch(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                        MIDIMatchType match, int32_t channel, int32_t value, int32_t noteCode, bool* doingMidiThru);
	bool setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) override;
	bool isNoteRowStillAuditioningAsLinearRecordingEnded(NoteRow* noteRow) final;
	void stopAnyAuditioning(ModelStack* modelStack) final;
	bool isNoteAuditioning(int32_t noteCode);
	bool isAnyAuditioningHappening() final;
	void beginAuditioningForNote(ModelStack* modelStack, int32_t note, int32_t velocity, int16_t const* mpeValues,
	                             int32_t fromMIDIChannel = MIDI_CHANNEL_NONE, uint32_t sampleSyncLength = 0);
	void endAuditioningForNote(ModelStack* modelStack, int32_t note, int32_t velocity = kDefaultLiftValue);
	/// @brief The lane input CC @p cc turns on this instrument, in the owner @p key names (a clip's, or with no clip
	/// the
	///        instrument's backed-up params): bend, the Y axis and aftertouch turn its expression lanes.
	/// @param create Make the lane (and its set) where the owner does not hold it yet; else a missing lane is none.
	/// @return The lane, or none where @p cc turns nothing here or the owner does not resolve.
	virtual std::optional<deluge::bridge::LaneTarget> learnedLaneFor(::Song& song, const deluge::project::OwnerKey& key,
	                                                                 int32_t cc, bool create);
	void processParamFromInputMIDIChannel(int32_t cc, int32_t newValue,
	                                      ModelStackWithTimelineCounter* modelStack) override;

	void polyphonicExpressionEventPossiblyToRecord(ModelStackWithTimelineCounter* modelStack, int32_t newValue,
	                                               int32_t expressionDimension, int32_t channelOrNoteNumber,
	                                               MIDICharacteristic whichCharacteristic);
	ArpeggiatorSettings* getArpSettings(InstrumentClip* clip = nullptr);

	virtual void polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
	                                                      int32_t channelOrNoteNumber,
	                                                      MIDICharacteristic whichCharacteristic) = 0;
	/// @brief The clip's channel expression lane @p expressionDimension moved to @p newValue.
	virtual void monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) = 0;
	/// @brief Whether moving an expression lane from @p oldValue to @p newValue changes what this instrument plays or
	///        sends.
	[[nodiscard]] virtual bool expressionChangeMatters(int32_t oldValue, int32_t newValue,
	                                                   int32_t expressionDimension) const {
		return oldValue != newValue;
	}

	void offerBendRangeUpdate(ModelStack* modelStack, deluge::midi::GroupRef from, int32_t channelOrZone,
	                          int32_t whichBendRange, int32_t bendSemitones) override;

	Arpeggiator arpeggiator;

	struct EarlyNoteInfo {
		uint8_t velocity{};
		bool still_active = false;
	};

	deluge::fast_map<int16_t, EarlyNoteInfo> earlyNotes{}; // note value, velocity, still_active
	deluge::fast_map<int16_t, EarlyNoteInfo> notesAuditioned{};

	ModelStackWithAutoParam* getModelStackWithParam(ModelStackWithTimelineCounter* modelStack, Clip* clip,
	                                                deluge::project::ParamTarget target, bool affectEntire,
	                                                bool useMenuStack, bool forEdit) override;

private:
	void possiblyRefreshAutomationEditorGrid(int32_t ccNumber);
	/// The clipless bend ranges the element read gave ("bendRange", "bendRangeMPE"), until the record takes them.
	std::array<std::optional<int32_t>, 2> readBendRanges_{};
};
