/*
 * Copyright (c) 2024 Sean Ditny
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
#include "io/midi/device_specific/launch_control_xl_sysex.h"
#include "model/global_effectable/global_effectable.h"
#include "modulation/params/param.h"
#include "storage/storage_manager.h"
#include "util/containers.h"
#include <array>
#include <cstdint>
#include <optional>

class AudioClip;
class InstrumentClip;
class Clip;
class Kit;
class Drum;
class ModelStack;
class ModelStackWithThreeMainThings;
class ModelStackWithAutoParam;
enum class MIDIMatchType;

namespace params = deluge::modulation::params;

class MidiFollow final {
public:
	MidiFollow();
	void factoryReset(bool showPopup = true);
	/// @return true if the file was actually written to the card.
	bool writeDefaultsToFile();
	void readDefaultsFromFile();

	ModelStackWithAutoParam* getModelStackWithParam(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                                Clip* clip, int32_t soundParamId, int32_t globalParamId,
	                                                bool displayError = true);
	void noteMessageReceived(MIDICable& cable, bool on, int32_t channel, int32_t note, int32_t velocity,
	                         bool* doingMidiThru, bool shouldRecordNotesNowNow, ModelStack* modelStack);
	Output* sendNoteToClip(MIDICable& cable, Clip* clip, MIDIMatchType match, bool on, int32_t channel, int32_t note,
	                       int32_t velocity, bool* doingMidiThru, bool shouldRecordNotesNowNow, ModelStack* modelStack,
	                       bool updateClipForLastNoteReceived = true);
	void midiCCReceived(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t ccValue, bool* doingMidiThru,
	                    ModelStack* modelStack);
	void pitchBendReceived(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2, bool* doingMidiThru,
	                       ModelStack* modelStack);
	void aftertouchReceived(MIDICable& cable, int32_t channel, int32_t value, int32_t noteCode, bool* doingMidiThru,
	                        ModelStack* modelStack);

	void clearStoredClips();
	void removeClip(Clip* clip);

	// midi CC mappings
	int32_t getCCFromParam(deluge::modulation::params::Kind paramKind, int32_t paramID);
	bool isGlobalEffectableContext();

	std::array<uint8_t, kMaxMIDIValue + 1> ccToSoundParam;
	std::array<uint8_t, kMaxMIDIValue + 1> ccToGlobalParam;
	/// Where the global tables number the sequencer collection's parameters (a kit's arp's): after the unpatched ones
	static constexpr uint8_t kGlobalSequencerStart = params::UNPATCHED_GLOBAL_MAX_NUM;
	std::array<uint8_t, params::SEQUENCER_START + params::SEQUENCER_SOUND_NUM_PARAMS> soundParamToCC;
	std::array<uint8_t, kGlobalSequencerStart + params::SEQUENCER_KIT_NUM_PARAMS> globalParamToCC;

	int32_t previousKnobPos[kMaxMIDIValue + 1];
	uint32_t timeLastCCSent[kMaxMIDIValue + 1];
	uint32_t timeAutomationFeedbackLastSent;

	// public so it can be called from View::sendMidiFollowFeedback
	bool isFeedbackEnabled();
	// Whether a CC received is the controller's echo of the value feedback just sent it.
	bool isFeedbackEcho(int32_t ccNumber);
	void sendCCWithoutModelStackForMidiFollowFeedback(bool isAutomation = false);
	/// Resolve the configured MIDI Follow feedback targets and send a learned CC value to each one.
	void sendCCForMidiFollowFeedback(int32_t ccNumber, int32_t knobPos);
	/// Call when tracks are added, removed or reordered, or one's active clip, mute or solo changes - any of which can
	/// change what a Launch Control XL's mute / solo buttons show. Lights them shortly after, once for a whole burst of
	/// changes. Does nothing unless the community feature is on
	void trackFeedbackChanged();
	/// As trackFeedbackChanged(), but sends even if nothing's changed: for a unit which has just connected
	void resendTrackFeedback();

	void handleReceivedCC(MIDICable& cable, ModelStackWithTimelineCounter& modelStack, Clip* clip, int32_t ccNumber,
	                      int32_t ccValue);

private:
	// initialize
	void init();
	void initState();
	void clearMappings();
	void initDefaultMappings();

	// note recieved
	Output* noteMessageReceivedForSelectedOrActiveClip(MIDICable& cable, bool on, int32_t channel, int32_t note,
	                                                   int32_t velocity, bool* doingMidiThru,
	                                                   bool shouldRecordNotesNowNow, ModelStack* modelStack);
	void noteMessageReceivedForSpecificTrack(MIDICable& cable, bool on, int32_t channel, int32_t note, int32_t velocity,
	                                         bool* doingMidiThru, bool shouldRecordNotesNowNow, ModelStack* modelStack,
	                                         Output* specific_track, int32_t specific_track_index);
	// cc received
	Output* midiCCReceivedForSelectedOrActiveClip(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t ccValue,
	                                              bool* doingMidiThru, ModelStack* modelStack);
	void midiCCReceivedForSpecificTrack(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t ccValue,
	                                    bool* doingMidiThru, ModelStack* modelStack, Output* specific_track,
	                                    int32_t specific_track_index);

	// pitch bend received
	Output* pitchBendReceivedForSelectedOrActiveClip(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2,
	                                                 bool* doingMidiThru, ModelStack* modelStack);
	void pitchBendReceivedForSpecificTrack(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2,
	                                       bool* doingMidiThru, ModelStack* modelStack, Output* specific_track,
	                                       int32_t specific_track_index);

	// after touch received
	Output* aftertouchReceivedForSelectedOrActiveClip(MIDICable& cable, int32_t channel, int32_t value,
	                                                  int32_t noteCode, bool* doingMidiThru, ModelStack* modelStack);
	void aftertouchReceivedForSpecificTrack(MIDICable& cable, int32_t channel, int32_t value, int32_t noteCode,
	                                        bool* doingMidiThru, ModelStack* modelStack, Output* specific_track,
	                                        int32_t specific_track_index);

	Clip* getSelectedOrActiveClip();
	Clip* getSelectedClip();
	Clip* getActiveClip(ModelStack* modelStack);
	using Tracks = std::array<Output*, kNumMIDIFollowChannelTrackTypes>;
	size_t getTracks(Tracks& tracks) const;
	bool anyTrackChannelMatches(MIDICable& cable, int32_t channel);

	// get model stack with auto param for midi follow cc-param control
	ModelStackWithAutoParam* getModelStackWithParamForSong(ModelStackWithThreeMainThings* modelStackWithThreeMainThings,
	                                                       int32_t soundParamId, int32_t globalParamId);
	ModelStackWithAutoParam* getModelStackWithParamForClip(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                                       Clip* clip, int32_t soundParamId, int32_t globalParamId);
	ModelStackWithAutoParam*
	getModelStackWithParamForSynthClip(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Clip* clip,
	                                   int32_t soundParamId, int32_t globalParamId);
	ModelStackWithAutoParam*
	getModelStackWithParamForKitClip(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Clip* clip,
	                                 int32_t soundParamId, int32_t globalParamId);
	ModelStackWithAutoParam*
	getModelStackWithParamForAudioClip(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Clip* clip,
	                                   int32_t soundParamId, int32_t globalParamId);
	void displayParamControlError(int32_t soundParamId, int32_t globalParamId);

	MIDIMatchType checkMidiFollowMatch(MIDICable& cable, uint8_t channel);
	MIDIMatchType checkMidiFollowMatchForSpecificTrack(MIDICable& cable, uint8_t channel, int32_t specific_track_index);

	static constexpr size_t kMaxMIDIFollowFeedbackTargets = 2;
	using FeedbackChannelTypes = std::array<MIDIFollowChannelType, kMaxMIDIFollowFeedbackTargets>;
	size_t getChannelTypesForFeedback(FeedbackChannelTypes& feedbackChannelTypes);
	MIDIFollowChannelType getChannelTypeForTrackFeedback();
	bool addChannelTypeForFeedback(FeedbackChannelTypes& feedbackChannelTypes, size_t& numChannelTypes,
	                               MIDIFollowChannelType feedbackChannelType);
	/// Send a learned CC value to each already-resolved feedback target.
	void sendCCForMidiFollowFeedback(FeedbackChannelTypes const& feedbackChannelTypes, size_t numChannelTypes,
	                                 int32_t ccNumber, int32_t knobPos);
	/// Send a learned CC value to one feedback target channel.
	void sendCCForMidiFollowFeedback(MIDIFollowChannelType feedbackChannelType, int32_t ccNumber, int32_t knobPos);
	/// Light a connected Launch Control XL's mute / solo buttons for the Track1-8 channels that are set, if they've
	/// changed
	void sendTrackMuteSoloFeedback();
	std::optional<launch_control_xl::Columns> last_track_feedback; // Empty to send whatever it is
	bool trackFeedbackPending = false;

	// Saving

	// CC Mappings
	void writeDefaultMappingsToFile(Serializer& writer);

	// Settings
	void writeDefaultSettingsToFile(Serializer& writer);
	void writeChannelSettingsToFile(Serializer& writer);
	void writeSpecificChannelSettingsToFile(Serializer& writer, MIDIFollowChannelType type);
	void writeKitRootNoteSettingToFile(Serializer& writer);
	void writeFeedbackSettingsToFile(Serializer& writer);
	void writeDisplayParamSettingToFile(Serializer& writer);

	// Loading
	bool successfullyReadDefaultsFromFile;

	void completeLegacyFlashMigration(bool defaultsWereWritten);

	// CC Mappings
	void readDefaultMappingsFromFile(Deserializer& reader);

	// Settings
	void readDefaultSettingsFromFile(Deserializer& reader);
	void readChannelSettingsFromFile(Deserializer& reader);
	void readSpecificChannelSettingsFromFile(Deserializer& reader, MIDIFollowChannelType type);
	void readKitRootNoteSettingFromFile(Deserializer& reader);
	void readFeedbackSettingsFromFile(Deserializer& reader);
	void readDisplayParamSettingFromFile(Deserializer& reader);

	// string tags / values
	char const* getNameFromChannelType(MIDIFollowChannelType type);
	MIDIFollowChannelType getChannelTypeFromName(char const* name);

	char const* getNameFromFeedbackChannelType(MIDIFollowFeedbackChannelType type);
	MIDIFollowFeedbackChannelType getFeedbackChannelTypeFromName(char const* name);

	char const* getNameFromFeedbackAutomationMode(MIDIFollowFeedbackAutomationMode mode);
	MIDIFollowFeedbackAutomationMode getFeedbackAutomationModeFromName(char const* name);

	char const* getNameFromBool(bool value);
	bool getBoolFromName(char const* name);
};

extern MidiFollow midiFollow;
