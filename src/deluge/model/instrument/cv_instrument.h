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
#include "model/instrument/instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "modulation/arpeggiator.h"
#include "project/cv_mode.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
import std.compat;

class ParamManagerForTimeline;
class ModelStackWithThreeMainThings;
class ModelStackWithSoundFlags;
using deluge::project::CVMode;
enum CVInstrumentMode { one, two, both };
constexpr int32_t kNumCVInstrumentChannels = both + 1;

class CVInstrument final : public NonAudioInstrument {
public:
	CVInstrument();
	void noteOnPostArp(int32_t noteCodePostArp, ArpNote* arpNote, int32_t noteIndex) override;
	void noteOffPostArp(int32_t noteCode, int32_t oldMIDIChannel, int32_t velocity, int32_t noteIndex) override;
	void polyphonicExpressionEventPostArpeggiator(int32_t newValue, int32_t noteCodeAfterArpeggiation,
	                                              int32_t expressionDmiension, ArpNote* arpNote,
	                                              int32_t noteIndex) override;
	bool writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) override;
	bool readTagFromFile(Deserializer& reader, const char* tagName) override;

	/// @copydoc Output::recordUnboundSettings
	void recordUnboundSettings() override;
	void monophonicExpressionEvent(int32_t newValue, int32_t expressionDmiension) override;
	bool setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) override;
	void setupWithoutActiveClip(ModelStack* modelStack) override;
	static int32_t navigateChannels(int oldChannel, int offset) {
		auto newChannel = (oldChannel + offset) % kNumCVInstrumentChannels;
		if (newChannel == -1) {
			newChannel = kNumCVInstrumentChannels - 1;
		}
		return newChannel;
	}
	bool matchesPreset(OutputType otherType, int32_t otherChannel, int32_t channelSuffix, char const* otherName,
	                   char const* otherPath) override {
		bool match{false};
		if (type == otherType) {
			auto ourChannel = getChannel();
			match = ourChannel == otherChannel || ourChannel == both || otherChannel == both; // 3 means both
		}
		return match;
	}

	// It's much easier to store local copies of the most recent of these, so we never have to go doing complex quizzing
	// of the arp, or MPE params, which we otherwise would have to do regularly.
	int32_t monophonicPitchBendValue;
	int32_t polyPitchBendValue;

	char const* getXMLTag() override { return "cvChannel"; }
	/// @brief [interaction] Sets the channel and the second CV's source as the channel leaves it
	///        (project::cv_channel_modes): in the record when the track has one, else in what it holds unbound.
	/// @param channel The CV channel (a CVInstrumentMode value); out-of-range values fall back to channel 0.
	void setChannel(int channel) override;
	/// @return [audio] [interaction] The second CV's source, as cvMode() reads it.
	[[nodiscard]] CVMode getCV2Mode() const { return cvMode(1); }
	/// @return [audio] [interaction] What the track's CV outputs and gates play: on the render as the take published
	///         it, else as its record says (project::cv_play_modes), or what it holds while it has none.
	[[nodiscard]] deluge::project::CvPlayModes playModes() const;
	/// @return [audio] [interaction] What CV output @p i (0 or 1) carries, as playModes() reads.
	[[nodiscard]] CVMode cvMode(std::size_t i) const;

	void setCV2Mode(CVMode mode);

	/// @brief The CV channel that carries pitch: in "both" mode (channel 2) that's CV 1.
	int32_t getPitchChannel() { return pitchChannelFor(getChannel()); }
	/// @return The CV channel that carries pitch for a track on @p channel (getChannel()'s).
	static constexpr int32_t pitchChannelFor(int32_t channel) { return channel > 1 ? 0 : channel; }
	/// @brief What a note reads of the track's settings: its pitch channel and what the second CV carries.
	struct NoteSettings {
		int32_t pitch_channel;
		CVMode cv2;
	};
	/// @return [audio] [interaction] The settings a note reads, as getPitchChannel() and cvMode(1) read them, with one
	///         tier check: a post-arp note reads them once.
	[[nodiscard]] NoteSettings noteSettings() const;

private:
	void updatePitchBendOutput(bool outputToo = true) { updatePitchBendOutput(outputToo, getPitchChannel()); }
	/// @brief updatePitchBendOutput for the pitch channel @p pitchChannel (read by the caller).
	void updatePitchBendOutput(bool outputToo, int32_t pitchChannel);
	deluge::project::CvPlayModes modesUnbound_{}; ///< What the CV outputs and gates play while the track has no record
	void sendMonophonicExpressionEvent(int32_t dimension);
};
