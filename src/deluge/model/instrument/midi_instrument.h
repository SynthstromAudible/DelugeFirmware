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

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/instrument/instrument.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_manager.h"
#include "project/doc_output.h"
#include "project/owner_key.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
#include "util/containers.h"
import std.compat;
import deluge.midi.device;
import deluge.midi.protocol;

class ModelStack;
class ModelStackWithThreeMainThings;
class ModelStackWithSoundFlags;

struct MPEOutputMemberChannel {
	int16_t lastXValueSent{0};        // The actual 14-bit number. But signed (goes positive and negative).
	int8_t lastYAndZValuesSent[2]{0}; // The actual 7-bit numbers. Y goes both positive and negative.
};

class MIDIInstrument final : public NonAudioInstrument {
public:
	MIDIInstrument();

	void ccReceivedFromInputMIDIChannel(int32_t cc, int32_t value, ModelStackWithTimelineCounter* modelStack) override;

	void allNotesOff();

	bool setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) override;
	bool writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) override;
	bool readTagFromFile(Deserializer& reader, char const* tagName) override;

	/// @brief Reseeds the record's identity fields from the current native values.
	///
	/// Reseeds channelSuffix, deviceDefinitionFileName, the labels and the knobs.
	void seedDocOutputIdentity() override;
	/// @copydoc Output::recordUnboundSettings
	void recordUnboundSettings() override;
	/// @copydoc Output::projectRecord
	/// A knob past the record's mod_knob_ccs sends nothing (an unedited track's record holds none), as it saves.
	void projectRecord(Song& song) override;

	/// @name "Record-authoritative fields"
	/// channelSuffix and deviceDefinitionFileName are record-authoritative at save: their setters update the native
	/// cache and the record together. collapseAftertouch, collapseMPE and outputMPEY live in the record alone once
	/// the track has one: their setters write it, or what the track holds unbound.
	/// @{

	/// @brief Sets the channel suffix.
	/// @param v The new channel suffix.
	void setChannelSuffix(int32_t v);
	/// @brief Sets the device definition file name.
	/// @param v The new file name.
	void setDeviceDefinitionFileName(std::string_view v);
	/// @brief Sets whether aftertouch is collapsed.
	/// @param v True to collapse aftertouch.
	void setCollapseAftertouch(bool v);
	/// @brief Sets whether MPE is collapsed.
	/// @param v True to collapse MPE.
	void setCollapseMPE(bool v);
	/// @brief Sets the CC number used for MPE Y output.
	/// @param v The new CC number.
	void setOutputMPEY(CCNumber v);
	/// @}
	Error readModKnobAssignmentsFromFile(Deserializer& reader, int32_t readAutomationUpToPos,
	                                     ParamManagerForTimeline* paramManager = nullptr);

	// midi device definition file
	/// reading
	Error readDeviceDefinitionFile(Deserializer& reader);
	void readDeviceDefinitionFileNameFromPresetOrSong(Deserializer& reader);
	Error readCCLabelsFromFile(Deserializer& reader);
	Error readHideUnlabeledCCFromFile(Deserializer& reader);
	/// writing
	void writeDeviceDefinitionFile(Serializer& writer, bool writeFileNameToPresetOrSong);
	void writeDeviceDefinitionFileNameToPresetOrSong(Serializer& writer);
	void writeCCLabelsToFile(Serializer& writer);
	/// getting / updating cc labels
	std::string_view getNameFromCC(int32_t cc);
	void setNameForCC(int32_t cc, std::string_view name);
	/// definition file
	std::string deviceDefinitionFileName{};
	bool hideUnlabeledCC = false;

	void sendMIDIPGM() override;

	void sendNoteToInternal(bool on, int32_t note, uint8_t velocity, uint8_t channel);

	int32_t getNextSelectableCC(int32_t cc, int32_t offset, bool includeNoCC = false);
	/// @brief Move knob @p whichModEncoder of mod button @p modKnobMode to the next selectable CC @p offset away,
	///        through SetModKnobCC.
	/// @return The knob's CC now.
	int32_t changeControlNumberForModKnob(int32_t offset, int32_t whichModEncoder, int32_t modKnobMode);
	/// @brief Count the track as edited, so it saves its device settings and its knobs: its record then holds every
	///        knob, as the save writes them.
	void markEdited();
	/// @brief Take @p other's mod-knob CCs, and whether it saves them, on an instrument no song has adopted yet:
	///        adoption records them.
	/// @param other The instrument whose knobs this one copies.
	void copyModKnobCCsFrom(const MIDIInstrument& other);
	/// @brief What engine CC word @p cc names.
	static int8_t engineCcOf(const deluge::project::ModKnobCc& cc);
	/// @brief The record's spelling of engine CC word @p cc.
	static deluge::project::ModKnobCc modKnobCcOf(int8_t cc);
	/// @brief Move the automation of CC @p oldCC to @p newCC in the clip @p key names.
	Error moveAutomationToDifferentCC(::Song& song, const deluge::project::OwnerKey& key, int32_t oldCC, int32_t newCC);
	/// @brief Move knob @p knob (0 then 1 of each mod button in turn) to the next CC @p offset away that no clip of the
	///        track automates, carrying the old CC's automation in every clip of the track. The engine half of
	///        MoveModKnobCC, which records the new CC.
	/// @param move False to find the new CC only, moving nothing (so a caller opens its undo step only for a move).
	/// @return The new CC, or -1 for a knob that sends no CC or no free CC.
	int32_t moveKnobCCAutomation(int32_t knob, int32_t offset, Song& song, bool move = true);
	void offerReceivedNote(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, deluge::midi::GroupRef from,
	                       bool on, int32_t channel, int32_t note, int32_t velocity, bool shouldRecordNotes,
	                       bool* doingMidiThru) override;

	/// @brief learnedLaneFor() for a MIDI output: any CC below kNumCCExpression, its own CC lane or (bend, the Y axis,
	///        aftertouch) an expression lane.
	std::optional<deluge::bridge::LaneTarget> learnedLaneFor(::Song& song, const deluge::project::OwnerKey& key,
	                                                         int32_t cc, bool create) override;
	/// @brief Whether CC @p cc is automated in the owner @p key names; a lane it does not hold is not.
	bool doesAutomationExistOnMIDIParam(::Song& song, const deluge::project::OwnerKey& key, int32_t cc);
	int32_t getOutputMasterChannel();
	/// @return The channel MPE master messages go on for a track on @p channel (getChannel()'s).
	static constexpr int32_t outputMasterChannelFor(int32_t channel) {
		return channel == MIDI_CHANNEL_MPE_LOWER_ZONE ? 0 : channel == MIDI_CHANNEL_MPE_UPPER_ZONE ? 15 : channel;
	}

	inline bool sendsToMPE() { return sendsToMPE(getChannel()); }
	inline bool sendsToInternal() { return sendsToInternal(getChannel()); }
	/// @brief Whether a track on @p channel (getChannel()'s) sends to an MPE zone: a caller that read it once.
	static constexpr bool sendsToMPE(int32_t channel) {
		return channel == MIDI_CHANNEL_MPE_LOWER_ZONE || channel == MIDI_CHANNEL_MPE_UPPER_ZONE;
	}
	/// @brief Whether a track on @p channel (getChannel()'s) sends to an internal destination.
	static constexpr bool sendsToInternal(int32_t channel) { return channel >= IS_A_DEST; }
	bool matchesPreset(OutputType otherType, int32_t otherChannel, int32_t otherSuffix, char const* otherName,
	                   char const* otherPath) override {
		bool match{false};
		if (type == otherType) {
			match = (getChannel() == otherChannel && (channelSuffix == otherSuffix));
		}
		return match;
	}
	int32_t channelSuffix{-1};
	int32_t lastNoteCode{32767};
	/// @return [audio] [interaction] Whether the track folds aftertouch to channel pressure: on the render as the take
	///         published it, else its record's (what it holds while it has none).
	[[nodiscard]] bool collapsesAftertouch() const;
	/// @brief What a note reads of the track's settings: its channel, collapse settings and MPE Y CC.
	struct NoteSettings {
		int32_t channel;
		bool collapse_aftertouch;
		bool collapse_mpe;
		CCNumber mpe_y;
	};
	/// @return [audio] [interaction] The settings a note reads, as getChannel(), collapsesAftertouch(), collapsesMpe()
	///         and mpeYCc() read them, with one tier check: a post-arp note reads them once.
	[[nodiscard]] NoteSettings noteSettings() const;
	/// @return [audio] [interaction] Whether the track folds MPE to one channel, as collapsesAftertouch() reads.
	[[nodiscard]] bool collapsesMpe() const;
	/// @return [audio] [interaction] The CC the track sends MPE Y on, as collapsesAftertouch() reads.
	[[nodiscard]] CCNumber mpeYCc() const;
	float ratio{}; // for combining per finger and global bend

private:
	bool collapseAftertouchUnbound_{false};         ///< while the track has no record
	bool collapseMpeUnbound_{true};                 ///< while the track has no record
	CCNumber outputMpeYUnbound_{CC_EXTERNAL_MPE_Y}; ///< while the track has no record

public:
	std::array<int8_t, kNumModButtons * kNumPhysicalModKnobs> modKnobCCAssignments{};

	// Numbers 0 to 15 can all be an MPE member depending on configuration
	MPEOutputMemberChannel mpeOutputMemberChannels[16];
	/// Which member channel a new MPE note goes out on, and each channel's last note and note-off order.
	deluge::midi::MemberChannelAllocator memberChannelAllocator;

	char const* getXMLTag() override { return "midi"; }
	char const* getSlotXMLTag() override {
		return sendsToMPE() ? "zone" : sendsToInternal() ? "internalDest" : "channel";
	}
	char const* getSubSlotXMLTag() override { return "suffix"; }

	/// @brief A CC lane of this instrument's clip moved from @p oldValue to @p newValue: sends CC @p cc on the
	///        instrument's channel when its 7-bit value changed.
	void ccValueChanged(int32_t cc, int32_t oldValue, int32_t newValue);
	/// @brief Send CC @p cc at @p value on the instrument's channel, changed or not (the first playback after a load
	///        sends each automated CC: what an external synth last received is unknown).
	void sendCcValue(int32_t cc, int32_t value);
	/// @brief Give the CC lanes of @p ccs, a clip's this instrument now plays, the CC values its preset file named
	///        (#5425's `presetMidiValues`): each CC the clip holds no lane of starts at the preset's value; one it
	///        holds keeps its own. Made in the model's list the collection reads (none where it reads none).
	/// @return Each CC given a lane, with its value (for MIDIParamCollection::withdrawPresetValues()).
	[[nodiscard]] std::vector<std::pair<uint8_t, int32_t>> givePresetCcValues(MIDIParamCollection& ccs) const;

	/// @brief An expression change matters when the MIDI it sends moves: pitch bend's 14 bits, or the 7 bits of
	///        aftertouch and the mod wheel.
	[[nodiscard]] bool expressionChangeMatters(int32_t oldValue, int32_t newValue,
	                                           int32_t expressionDimension) const override {
		if (expressionDimension == X_PITCH_BEND) {
			// pitch is in 14 bit instead of 7
			return oldValue >> 18 != newValue >> 18;
		}
		// aftertouch and mod wheel are positive only and recorded into a smaller range than CCs
		return oldValue >> 24 != newValue >> 24;
	}

protected:
	void polyphonicExpressionEventPostArpeggiator(int32_t newValue, int32_t noteCodeAfterArpeggiation,
	                                              int32_t expressionDimension, ArpNote* arpNote,
	                                              int32_t noteIndex) override;
	void noteOnPostArp(int32_t noteCodePostArp, ArpNote* arpNote, int32_t noteIndex) override;
	void noteOffPostArp(int32_t noteCodePostArp, int32_t oldMIDIChannel, int32_t velocity, int32_t noteIndex) override;
	void monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) override;

private:
	void sendMonophonicExpressionEvent(int32_t expressionDimension) {
		sendMonophonicExpressionEvent(expressionDimension, getChannel());
	}
	/// @brief Sends the combined expression of @p expressionDimension for a track on @p channel (read by the caller).
	void sendMonophonicExpressionEvent(int32_t expressionDimension, int32_t channel);
	void combineMPEtoMono(int32_t value32, int32_t expressionDimension) {
		combineMPEtoMono(value32, expressionDimension, getChannel());
	}
	/// @brief combineMPEtoMono for a track on @p channel (read by the caller).
	void combineMPEtoMono(int32_t value32, int32_t expressionDimension, int32_t channel);
	/// @brief Sends all three MPE values on @p outputMemberChannel for a track whose settings the caller read.
	void outputAllMPEValuesOnMemberChannel(int16_t const* mpeValuesToUse, int32_t outputMemberChannel,
	                                       const NoteSettings& settings);
	Error readMIDIParamFromFile(Deserializer& reader, int32_t readAutomationUpToPos,
	                            MIDIParamCollection* midiParamCollection, int8_t* getCC = nullptr);

	/// @brief Read a preset file's `presetMidiValues` (`p` and a CC number, each a value) into presetCcValues_.
	void readPresetCcValues(Deserializer& reader);
	/// @brief Write a preset's `presetMidiValues`: each CC @p clip holds at its value, each it lacks at the track's
	/// baseline, those nonzero (#5425's); a preset save records each it writes.
	void writePresetCcValues(Serializer& writer, Clip& clip, const Song& song) const;

	deluge::fast_map<uint8_t, std::string> labels{};
	/// The CC values a #5425 preset file named, by CC (given to a clip by givePresetCcValues()).
	std::vector<std::pair<uint8_t, int32_t>> presetCcValues_;
};
