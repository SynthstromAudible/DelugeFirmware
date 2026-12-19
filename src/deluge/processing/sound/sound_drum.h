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
#include "model/drum/drum.h"
#include "model/instrument/rendering_drums_link.h"
#include "model/output.h"
#include "modulation/arpeggiator.h"
#include "processing/sound/sound.h"
#include "storage/audio/sample_load_walk.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
import std.compat;

class ModelStackWithTimelineCounter;

class SoundDrum final : public Sound, public Drum, public RenderingDrumsLink {
public:
	ModelStackWithThreeMainThings* playerOwnerStack(void* memory, ParamManager* manager) override;
	ParamManagerForTimeline* playedParams() override;
	/// @brief The params this drum plays while its kit has no clip with its row, or nullptr when it holds none. Its
	/// own: built from the model's (owner, none) lanes, or the set a clip left when it went.  [interaction] [audio]
	[[nodiscard]] ParamManagerForTimeline* clipless_params() {
		return clipless_params_.containsAnyMainParamCollections() ? &clipless_params_ : nullptr;
	}
	/// @brief The slot clipless_params() reads, empty or not: where a clipless set is put and taken from.
	[[nodiscard]] ParamManagerForTimeline& clipless_slot() { return clipless_params_; }
	/// Whether the clipless slot holds a view of a clip's parked lanes (main's first backup, played but not taken), not
	/// the owner's clipless set. Set by bridge::park_params when the owner is left with no clip and no clipless set;
	/// cleared by any write of the slot (hold_params, held_clip_gone, drop_held_params, a rebuild) and by a clip
	/// attaching (bridge::take_parked), which discards the view and takes the parked lanes.
	bool clipless_is_view_ = false;
	/// Sets held for clips by id where no model key can hold them yet (a file read before the owner had its id, an
	/// owner not adopted). Filled by bridge::hold_params with a clip; each clip's attach (bridge::take_parked) takes
	/// its own; a clip gone for good leaves its set as the clipless set (held_clip_gone); drop_held_params and
	/// drop_clip_keyed_params clear them.
	std::list<std::pair<uint32_t, ParamManagerForTimeline>> held_for_clips_;

	bool nameIsDiscardable = false;

	/// @brief The folder its preset came from (`path`): its record's once it is part of a song.
	[[nodiscard]] const std::string& path() const;
	/// @brief Set the folder its preset came from: its record's once it is part of a song, else its own until then.
	/// @param path The folder.
	void set_path(std::string path);
	/// @brief Hand the folder held while unbound to the record the drum is now bound to, where it holds none.
	void take_unbound_path();

	SoundDrum() : Drum(DrumType::SOUND) {}
	~SoundDrum() override;

	using Sound::allowNoteTails;
	using Sound::anyNoteIsOn;
	using Sound::hasActiveVoices;
	using Sound::prepareForHibernation;
	void killAllVoices() override;

	bool isDrum() override { return true; }
	void noteOn(ModelStackWithThreeMainThings* modelStack, uint8_t velocity, int16_t const* mpeValues,
	            int32_t fromMIDIChannel = MIDI_CHANNEL_NONE, uint32_t sampleSyncLength = 0, int32_t ticksLate = 0,
	            uint32_t samplesLate = 0) override;
	void noteOff(ModelStackWithThreeMainThings* modelStack, int32_t velocity = kDefaultLiftValue) override;

	void setupPatchingForAllParamManagers(Song* song) override;
	bool readTagFromFile(Deserializer& reader, char const* tagName) override;
	deluge::storage::Walk walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) override;
	/// @brief Play the record as it stands now (an undo may have put another version in place): its arp, and the sound
	/// its slot holds (Sound::followSlot), loading the samples of ranges built again.
	void projectRecord() override;
	void writeToFile(Serializer& writer, bool savingSong, ParamManager* paramManager, Song* song) override;
	void writeToFileAsInstrument(bool savingSong, ParamManager* paramManager);
	std::string getDrumName() override;
	Error readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) override;
	void choke(ModelStackWithSoundFlags* modelStack) override;
	void setSkippingRendering(bool newSkipping) override;
	void drumWontBeRenderedForAWhile() override;

	void expressionEvent(int32_t newValue, int32_t expressionDimension) override;
	void polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
	                                              int32_t channelOrNoteNumber,
	                                              MIDICharacteristic whichCharacteristic) override;

	ArpeggiatorBase* getArp() override { return &arpeggiator; }
	ArpeggiatorSettings* getArpSettings(InstrumentClip* clip = nullptr) override { return &arpSettings; }
	void resetTimeEnteredState();
	const char* getName() override { return name().c_str(); }

private:
	/// The preset folder while the drum has no record to hold it (a preset being read, before the song adopts it).
	std::string unbound_path_;
	ParamManagerForTimeline clipless_params_; ///< see clipless_params()
};
