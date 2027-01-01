/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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
#include "model/drum/drum.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_collection.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
#include <cstddef>
import std.compat;

class NonAudioDrum : public Drum {
	bool state_ = false;

public:
	NonAudioDrum(DrumType newType) : Drum(newType) {}

	// Voiced overrides
	bool anyNoteIsOn() final { return state_; };
	[[nodiscard]] bool hasActiveVoices() const final { return state_; };
	void killAllVoices() override;
	bool allowNoteTails(ModelStackWithSoundFlags* modelStack, bool disregardSampleLoop = false) final { return true; }

	bool readDrumTagFromFile(Deserializer& reader, char const* tagName);

	virtual int32_t getNumChannels() = 0;

	/// @brief A gold knob turned over the drum's held audition in the clip view: the lower knob steps its channel.
	/// @return Whether a value the drum's name shows moved, for the view to show the name.
	[[nodiscard]] virtual bool modEncoderAction(ModelStackWithThreeMainThings* modelStack, int8_t offset,
	                                            uint8_t whichModEncoder);

	uint8_t lastVelocity{};

	int8_t channelEncoderCurrentOffset = 0;

	/// @brief [audio] [interaction] The non-audio drum channel (MIDI channel for MIDIDrum, gate channel for GateDrum):
	///        on the render as the take published it, else its record's `DocDrum::channel`.
	/// @pre The drum is bound to its DocDrum.
	/// @return The channel.
	[[nodiscard]] uint8_t channel() const;
	/// @brief Set the non-audio drum channel, writing the authoritative `DocDrum::channel`.
	/// @pre The drum is bound to its DocDrum.
	/// @param newChannel The channel.
	void setChannel(uint8_t newChannel);

	ArpeggiatorBase* getArp() { return &arpeggiator; }
	ArpeggiatorSettings* getArpSettings(InstrumentClip* clip = NULL) { return &arpSettings; }

	/// @brief Sounds @p noteCodePostArp, storing the channel it goes out on in @p arpNote's
	///        `outputMemberChannel[noteIndex]`, where its note-off finds it.
	virtual void noteOnPostArp(int32_t noteCodePostArp, ArpNote* arpNote, int32_t noteIndex) { state_ = true; };
	/// @brief Ends @p noteCodePostArp on the channel its note-on stored, @p sentOn (the arpeggiator's
	///        `outputMIDIChannelOff`), so a channel change while it sounds doesn't leave it on; on the drum's own
	///        channel where none is stored.
	virtual void noteOffPostArp(int32_t noteCodePostArp, ArpNoteOutput sentOn) { state_ = false; };

	void writeArpeggiatorToFile(Serializer& writer);

protected:
	/// @brief A gold knob's turn by @p offset, gathered in @p encoderOffset: at four detents either way it steps the
	///        record's @p field by one (wrapping in @p numValues), retriggering the drum's sounding note on the new
	///        value.
	/// @return Whether @p field stepped.
	bool modChange(ModelStackWithThreeMainThings* modelStack, int32_t offset, int8_t* encoderOffset,
	               uint8_t deluge::project::DrumIdentity::* field, int32_t numValues);
};
