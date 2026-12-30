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

#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "model/output.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/player_block.h"
#include "project/while_recording.h"
#include "storage/flash_storage.h"

#include <strings.h>

import std.compat;
import deluge.dsp.core;

using StereoSample = deluge::dsp::StereoSample;
class InstrumentClip;
class ParamManagerForTimeline;
class Song;
class ArpeggiatorSettings;
class Kit;
class Sound;
class TimelineCounter;
class NoteRow;
class ModelStackWithTimelineCounter;
class ModelStackWithThreeMainThings;

/*
 * An Instrument is the “Output” of a Clip - the thing which turns the sequence or notes into sound (or MIDI or CV
 * output). Instruments include Kit, MIDIInstrument, and CVInsttrument. And then there’s SoundInstrument, which is
 * basically a synth.
 */

class Instrument : public Output {
public:
	Instrument(OutputType newType) : Output(newType) {}
	bool setActiveClip(ModelStackWithTimelineCounter* modelStack,
	                   PgmChangeSend maySendMIDIPGMs = PgmChangeSend::ONCE) override;
	/// @brief What this instrument's active clip plays of its expression (its own set, its rows').
	[[nodiscard]] deluge::players::ActiveClipSets& active_sets() { return activeSets_; }
	/// @brief [render] The clip player, where it plays @p clip (its expression, arp and CCs).
	[[nodiscard]] deluge::players::OwnerPlayers playersFor(Clip& clip) override;
	/// @brief [render] The players @p row of @p clip plays from now: the clip player's sets of the row, where it plays
	///        the clip (a kit adds the row's drum's player).
	[[nodiscard]] virtual deluge::players::OwnerPlayers playersFor(InstrumentClip& clip, NoteRow& row);
	// This needs to be initialized / defaulted to "SYNTHS" or "KITS" (for those Instrument types). The constructor does
	// not do this, partly because I don't want it doing memory allocation, and also because in many cases, the function
	// creating the object hard-sets this anyway.
	std::string dirPath{};

	bool editedByUser = false;
	bool mightExistOnCard = false;
	bool shouldHibernate{true};
	bool matchesPreset(OutputType otherType, int32_t channel, int32_t channelSuffix, char const* otherName,
	                   char const* otherPath) override {
		bool match{false};
		if (type == otherType) {

			if (otherType == OutputType::SYNTH || otherType == OutputType::KIT) {
				match = !strcasecmp(otherName, name.c_str()) && !strcasecmp(otherPath, dirPath.c_str());
			}
		}
		return match;
	}
	virtual bool doAnySoundsUseCC(uint8_t channel, uint8_t ccNumber, uint8_t value) { return false; }
	virtual void beenEdited(bool shouldMoveToEmptySlot = true);
	virtual void setupPatching(ModelStackWithTimelineCounter* modelStack) {
	} // You must call this when an Instrument comes into existence or something... for every Clip, not just for the
	  // activeClip

	// virtual void writeInstrumentDataToFile(bool savingSong, char const* slotName = "presetSlot", char const*
	// subSlotName = "presetSubSlot");
	bool writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) override;
	bool readTagFromFile(Deserializer& reader, char const* tagName) override;

	/// @name "Record-authoritative fields"
	/// dirPath and defaultVelocity are record-authoritative at save: every write funnels through these setters, which
	/// update the native cache and the record together (guarded, no FREEZE), like Output::set*().
	/// @{

	/// @brief Sets the instrument's directory path.
	/// @param newPath The new directory path.
	void setDirPath(std::string_view newPath);
	/// @brief Sets the default note velocity.
	/// @param v The new default velocity.
	void setDefaultVelocity(uint8_t v);
	/// @}

	/// @brief Reseeds the record's identity fields from the current native values.
	///
	/// Calls the base (which covers the base fields), then reseeds dir_path and default_velocity, so every
	/// polymorphic seedDocOutputIdentity() call site (adoptOutput, the song clone/replace blocks) covers them.
	void seedDocOutputIdentity() override;
	void projectRecord(Song& song) override;

	virtual bool isNoteRowStillAuditioningAsLinearRecordingEnded(NoteRow* noteRow) = 0;
	/// @brief A value the instrument's own input moved: a MIDI channel's pitch bend, Y axis or aftertouch, or the
	/// panel's mod wheel column.
	/// @param whileRecording What the write does while its lane records: SHIFT held where it came from deletes the
	///                       lane's automation instead.
	virtual void processParamFromInputMIDIChannel(int32_t cc, int32_t newValue,
	                                              ModelStackWithTimelineCounter* modelStack,
	                                              deluge::project::WhileRecording whileRecording) = 0;

	char const* getNameXMLTag() override { return "presetName"; }
	virtual char const* getSlotXMLTag() { return "presetSlot"; }
	virtual char const* getSubSlotXMLTag() { return "presetSubSlot"; }

	virtual bool isAnyAuditioningHappening() = 0;

	uint8_t defaultVelocity = FlashStorage::defaultVelocity;
	LearnedMIDI midiInput;

protected:
	Clip* createNewClipForArrangementRecording(ModelStack* modelStack) final;

private:
	deluge::players::ActiveClipSets activeSets_{*this};
};
