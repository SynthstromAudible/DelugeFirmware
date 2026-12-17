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
#include "model/drum/non_audio_drum.h"
#include "model/model_stack.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_manager.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
#include <cstdint>
#include <string>

class MIDIDrum final : public NonAudioDrum {
public:
	MIDIDrum();

	void noteOn(ModelStackWithThreeMainThings* modelStack, uint8_t velocity, int16_t const* mpeValues,
	            int32_t fromMIDIChannel = MIDI_CHANNEL_NONE, uint32_t sampleSyncLength = 0, int32_t ticksLate = 0,
	            uint32_t samplesLate = 0) override;
	void noteOff(ModelStackWithThreeMainThings* modelStack, int32_t velocity = kDefaultLiftValue) override;
	void noteOnPostArp(int32_t noteCodePostArp, ArpNote* arpNote, int32_t noteIndex) override;
	void noteOffPostArp(int32_t noteCodePostArp) override;
	void writeToFile(Serializer& writer, bool savingSong, ParamManager* paramManager, Song* song) override;
	Error readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) override;
	std::string getDrumName() override;
	int32_t getNumChannels() override { return 16; }
	void killAllVoices() override;

	/// @brief As a non-audio drum's; the upper knob steps its note.
	[[nodiscard]] bool modEncoderAction(ModelStackWithThreeMainThings* modelStack, int8_t offset,
	                                    uint8_t whichModEncoder) override;

	void expressionEvent(int32_t newValue, int32_t expressionDimension) override;

	void polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
	                                              int32_t channelOrNoteNumber,
	                                              MIDICharacteristic whichCharacteristic) override;

	int8_t noteEncoderCurrentOffset{};

	/// @brief The MIDI drum note: the engine's copy of `DocDrum::note`, which projectRecord() takes after each write
	///        of the record.
	/// @pre The drum is bound to its DocDrum.
	/// @return The MIDI note number.
	[[nodiscard]] uint8_t note() const;
	/// @brief Set the MIDI drum note, writing the authoritative `DocDrum::note`.
	/// @pre The drum is bound to its DocDrum.
	/// @param newNote The MIDI note number.
	void setNote(uint8_t newNote);
	void projectRecord() override;

private:
	uint8_t note_{0}; ///< the record's note, as projectRecord() last took it
};
