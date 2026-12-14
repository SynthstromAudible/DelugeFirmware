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

#include "arp/params.h"
#include "definitions_cxx.hpp"
#include "model/project_bridge/owner_plugin.h"
#include "modulation/params/param.h"
#include "project/midi_settings.h"
#include "project/param_address.h"
#include "storage/byte_channel.h"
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
namespace deluge::midi {
class Device;
class GroupRef;
} // namespace deluge::midi
class Output;
class ModelStack;
class ModelStackWithThreeMainThings;
class ModelStackWithAutoParam;
enum class MIDIMatchType;

namespace params = deluge::modulation::params;

/// @brief MIDI follow's factory map: each CC a sound and a global effectable follow by default, as bindings on the
///        follow channel (ParamScope::Sound for a sound's param, ParamScope::Global for a global effectable's).
/// @return The map, built once.
[[nodiscard]] const deluge::project::MidiMappings& factoryFollowMappings();

class MidiFollow final {
public:
	MidiFollow();
	void factoryReset(bool showPopup = true);
	void writeDefaultsToFile();
	/// @brief writeDefaultsToFile's body, run where blocking on the card is legal.
	/// @return Whether the file reached the card.
	bool writeDefaultsInline();
	/// @brief Read the follow defaults, preferring the channel.
	/// @param onDone Told how the channel operation ended, when the channel took it.
	/// @return Whether the CHANNEL accepted the read -- i.e. whether @p onDone will be called.
	bool readDefaultsFromFile(deluge::storage::bytes::DoneFn onDone = nullptr);
	/// @brief readDefaultsFromFile's body, run where blocking on the card is legal.
	void readDefaultsInline();
	/// @brief Put the in-memory follow settings into their out-of-the-box state.
	///
	/// What must be true whether the file turns up or not, so both arms do it before reading.
	void resetToDefaults();
	/// @brief Walk an already-opened document into the in-memory follow settings.
	void parseDefaults(Deserializer& reader);
	/// @brief Write the follow settings into an already-opened serialiser, file- or memory-backed.
	void serialiseDefaults(Serializer& writer);
	/// @brief `deluge::storage::bytes::ParseFn` for @ref parseDefaults.
	static void parseDefaultsBytes(void* ctx, char* bytes, uint32_t len);
	/// @brief `deluge::storage::bytes::AbsentFn`: no MIDIFollow.XML, so write one.
	static void writeDefaultsAbsent(void* ctx);

	void noteMessageReceived(deluge::midi::GroupRef from, bool on, int32_t channel, int32_t note, int32_t velocity,
	                         bool* doingMidiThru, bool shouldRecordNotesNowNow, ModelStack* modelStack);
	Output* sendNoteToClip(deluge::midi::GroupRef from, Clip* clip, MIDIMatchType match, bool on, int32_t channel,
	                       int32_t note, int32_t velocity, bool* doingMidiThru, bool shouldRecordNotesNowNow,
	                       ModelStack* modelStack, bool updateClipForLastNoteReceived = true);
	void midiCCReceived(deluge::midi::GroupRef from, uint8_t channel, uint8_t ccNumber, uint8_t ccValue,
	                    bool* doingMidiThru, ModelStack* modelStack);
	void pitchBendReceived(deluge::midi::GroupRef from, uint8_t channel, uint8_t data1, uint8_t data2,
	                       bool* doingMidiThru, ModelStack* modelStack);
	void aftertouchReceived(deluge::midi::GroupRef from, int32_t channel, int32_t value, int32_t noteCode,
	                        bool* doingMidiThru, ModelStack* modelStack);

	/// @brief [interaction] Forget every clip stored for a note-off that is not one of currentSong's. Called by the
	///        interaction tier's side of a song swap (deluge::playback::songSwappedOut()), so no note-off reaches a
	///        swapped-out song's clip, while one a handler sent to the incoming song's clip still finds it.
	void forgetClipsNotOfCurrentSong();
	/// @brief [interaction] Forget @p clip, which is being deleted, wherever it is stored for a note-off.
	void removeClip(Clip* clip);

	// midi CC mappings
	/// @brief The CC that follows @p target for an owner of @p owner's plugin, or nullopt.
	[[nodiscard]] std::optional<uint8_t> ccOf(deluge::bridge::OwnerPlugin owner,
	                                          deluge::project::ParamTarget target) const;
	bool isGlobalEffectableContext();

	/// The param each CC follows in a sound (the instrument's ids) and in a global effectable (its table's ids).
	std::array<std::optional<deluge::project::ParamTarget>, kMaxMIDIValue + 1> ccToSoundTarget{};
	std::array<std::optional<deluge::project::ParamTarget>, kMaxMIDIValue + 1> ccToGlobalTarget{};
	/// The CC that follows each param, as the defaults or the file last assigned it (MIDI_CC_NONE for none): a sound's
	/// indexed by the instrument's id, a global effectable's by its runtime index.
	std::array<uint8_t, params::UNPATCHED_START + params::UNPATCHED_SOUND_MAX_NUM> soundParamToCC{};
	std::array<uint8_t, params::UNPATCHED_GLOBAL_MAX_NUM> globalParamToCC{};
	/// The CC that follows each arp param, by its arp id: a sound's, and a global effectable's (a kit's own arp).
	std::array<uint8_t, deluge::arp::kParamCount> soundArpParamToCC{};
	std::array<uint8_t, deluge::arp::kParamCount> globalArpParamToCC{};

	int32_t previousKnobPos[kMaxMIDIValue + 1]{};
	uint32_t timeLastCCSent[kMaxMIDIValue + 1]{};
	uint32_t timeAutomationFeedbackLastSent{};

	// public so it can be called from View::sendMidiFollowFeedback
	bool isFeedbackEnabled();
	void sendCCWithoutModelStackForMidiFollowFeedback(bool isAutomation = false);
	/// One CC the feedback sends: the CC and the knob position of the param it follows.
	struct FollowFeedback {
		uint8_t cc;
		int32_t knobPos;
	};
	/// @brief The CCs the feedback scan sends for the selected or active clip, in CC order: each followed param's knob
	/// position, read in the clip itself (never its take), at the step region's start while one is held. Only automated
	/// params for @p isAutomation, and none while a region is held then.
	/// @return How many were written to @p out.
	size_t collectFollowFeedback(bool isAutomation, std::array<FollowFeedback, kMaxMIDIValue + 1>& out);
	/// Resolve the configured MIDI Follow feedback targets and send a learned CC value to each one.
	void sendCCForMidiFollowFeedback(int32_t ccNumber, int32_t knobPos);

	/// @brief Move the param @p ccNumber follows on @p clip's owner, as takeover and the value @p ccValue say.
	void handleReceivedCC(deluge::midi::GroupRef from, Clip* clip, int32_t ccNumber, int32_t ccValue);

private:
	// initialize
	void init();
	void initState();
	void clearMappings();
	void initDefaultMappings();
	/// Make @p cc follow the sound param @p target, both ways.
	void mapSound(int32_t cc, deluge::project::ParamTarget target);
	/// Make @p cc follow the global-effectable param @p target, both ways.
	void mapGlobal(int32_t cc, deluge::project::ParamTarget target);

	// note recieved
	Output* noteMessageReceivedForSelectedOrActiveClip(deluge::midi::GroupRef from, bool on, int32_t channel,
	                                                   int32_t note, int32_t velocity, bool* doingMidiThru,
	                                                   bool shouldRecordNotesNowNow, ModelStack* modelStack);
	void noteMessageReceivedForSpecificTrack(deluge::midi::GroupRef from, bool on, int32_t channel, int32_t note,
	                                         int32_t velocity, bool* doingMidiThru, bool shouldRecordNotesNowNow,
	                                         ModelStack* modelStack, Output* specific_track,
	                                         int32_t specific_track_index);
	// cc received
	Output* midiCCReceivedForSelectedOrActiveClip(deluge::midi::GroupRef from, uint8_t channel, uint8_t ccNumber,
	                                              uint8_t ccValue, bool* doingMidiThru, ModelStack* modelStack);
	void midiCCReceivedForSpecificTrack(deluge::midi::GroupRef from, uint8_t channel, uint8_t ccNumber, uint8_t ccValue,
	                                    bool* doingMidiThru, ModelStack* modelStack, Output* specific_track,
	                                    int32_t specific_track_index);

	// pitch bend received
	Output* pitchBendReceivedForSelectedOrActiveClip(deluge::midi::GroupRef from, uint8_t channel, uint8_t data1,
	                                                 uint8_t data2, bool* doingMidiThru, ModelStack* modelStack);
	void pitchBendReceivedForSpecificTrack(deluge::midi::GroupRef from, uint8_t channel, uint8_t data1, uint8_t data2,
	                                       bool* doingMidiThru, ModelStack* modelStack, Output* specific_track,
	                                       int32_t specific_track_index);

	// after touch received
	Output* aftertouchReceivedForSelectedOrActiveClip(deluge::midi::GroupRef from, int32_t channel, int32_t value,
	                                                  int32_t noteCode, bool* doingMidiThru, ModelStack* modelStack);
	void aftertouchReceivedForSpecificTrack(deluge::midi::GroupRef from, int32_t channel, int32_t value,
	                                        int32_t noteCode, bool* doingMidiThru, ModelStack* modelStack,
	                                        Output* specific_track, int32_t specific_track_index);

	Clip* getSelectedOrActiveClip();
	Clip* getSelectedClip();
	Clip* getActiveClip(ModelStack* modelStack);
	using Tracks = std::array<Output*, kNumMIDIFollowChannelTrackTypes>;
	size_t getTracks(Tracks& tracks) const;
	[[nodiscard]] bool anyTrackChannelMatches(deluge::midi::GroupRef from, int32_t channel) const;

	using Target = std::optional<deluge::project::ParamTarget>;
	/// A write follow made moved the param at @p address on @p clip: refresh the editor or view showing it, and show
	/// its new value unless the view is editing it.
	void showWrittenParam(Clip* clip, const deluge::project::ParamAddress& address, int32_t newKnobPos);
	void displayParamControlError(Target sound, Target global);

	MIDIMatchType checkMidiFollowMatch(deluge::midi::GroupRef from, uint8_t channel);
	MIDIMatchType checkMidiFollowMatchForSpecificTrack(deluge::midi::GroupRef from, uint8_t channel,
	                                                   int32_t specific_track_index);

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
	bool successfullyReadDefaultsFromFile{};

	void completeLegacyFlashMigration(bool defaultsWereWritten);
	/// @brief `deluge::storage::bytes::DoneFn` for writeDefaultsToFile's channel write.
	static void defaultsWritten(void* ctx, deluge::storage::bytes::SettingsOutcome outcome);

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
