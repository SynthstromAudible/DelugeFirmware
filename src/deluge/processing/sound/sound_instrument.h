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
#include "dsp/core/fixed_point.h"
#include "model/fx/reverb_candidate.h"
#include "model/instrument/instrument.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_manager.h"
#include "processing/players/player_block.h"
#include "processing/sound/sound.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
#include <cstdint>
#include <span>

class ParamManagerForTimeline;
class ParamManagerForTimeline;
class ModelStack;
class ModelStackWithThreeMainThings;

class SoundInstrument final : public Sound, public MelodicInstrument {
public:
	ModelStackWithThreeMainThings* playerOwnerStack(void* memory, ParamManager* manager) override;
	ParamManagerForTimeline* playedParams() override;
	SoundInstrument();
	bool writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) override;
	Error readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) override;
	void cutAllSound() override;
	/// @copydoc Output::projectRecord
	/// The track's own arp settings are its record's; the sound follows its slot (Sound::followSlot).
	void projectRecord(Song& song) override;
	bool noteIsOn(int32_t noteCode, bool resetTimeEntered);

	void renderOutput(ModelStack* modelStack, std::span<StereoSample> buffer, deluge::dsp::Q<31>* reverbBuffer,
	                  int32_t reverbAmountAdjust, int32_t sideChainHitPending, bool shouldLimitDelayFeedback,
	                  bool isClipActive) override;

	deluge::storage::Walk walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) override;
	void resyncLFOs(bool reset_state = false) override;
	bool setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) override;
	void setupPatchingForAllParamManagers(Song* song) override;
	void setupPatching(ModelStackWithTimelineCounter* modelStack) override;

	void deleteBackedUpParamManagers(Song* song) override;
	void polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
	                                              int32_t channelOrNoteNumber,
	                                              MIDICharacteristic whichCharacteristic) override;
	void monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) override;

	void sendNote(ModelStackWithThreeMainThings* modelStack, bool isOn, int32_t noteCode, int16_t const* mpeValues,
	              int32_t fromMIDIChannel, uint8_t velocity, uint32_t sampleSyncLength, int32_t ticksLate,
	              uint32_t samplesLate) override;

	ArpeggiatorSettings* getArpSettings(InstrumentClip* clip = nullptr) override;
	bool readTagFromFile(Deserializer& reader, char const* tagName) override;

	void prepareForHibernationOrDeletion() override;
	bool isSkippingRendering() override { return skippingRendering; }
	deluge::storage::Walk walkCrucialSampleDemands(deluge::storage::SampleLoadVisitor& visitor) override;
	void beenEdited(bool shouldMoveToEmptySlot = true) override;
	int32_t doTickForwardForArp(ModelStack* modelStack, int32_t currentPos) override;
	void setupWithoutActiveClip(ModelStack* modelStack) override;
	void bindPlayer() override;
	/// @brief [render] The sound's player where it plays @p clip's sets, and the clip player.
	[[nodiscard]] deluge::players::OwnerPlayers playersFor(Clip& clip) override;
	using Instrument::playersFor;
	[[nodiscard]] deluge::model::ReverbCandidate reverbCandidate(deluge::model::ReverbCandidate best) override;
	ArpeggiatorBase* getArp() override;
	char const* getXMLTag() override { return "sound"; }
	const char* getName() override { return name.c_str(); }

	ArpeggiatorSettings defaultArpSettings;
};
