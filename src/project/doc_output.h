/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "project/arp_record.h"
#include "project/controller_mapping.h"
#include "project/cv_mode.h"
#include "project/fx_chain.h"
#include "project/instrument_slot.h"
#include "project/parts.h"
#include "serialization/schema/extras.h"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace deluge::project {

/// @brief The CC one of a MIDI track's mod knobs sends, as its file names it.
struct ModKnobCc {
	enum class Kind : uint8_t {
		NONE,       ///< sends nothing
		NUMBER,     ///< sends CC `number`
		BEND,       ///< sends pitch bend
		AFTERTOUCH, ///< sends channel aftertouch
	};
	/// The number a file says for the expression Y axis; a file's CC 1 (the mod wheel) is read as it too.
	static constexpr uint8_t kYAxisNumber = 122;

	Kind kind{Kind::NONE};
	uint8_t number{0}; ///< the CC, for NUMBER
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;
	bool operator==(const ModKnobCc&) const = default;
};

/// @brief An output's name and look, and an instrument's folder and default velocity.
struct OutputIdentity {
	std::string name;
	int16_t colour{0};
	std::string dir_path;        ///< Instrument (non-AUDIO)
	uint8_t default_velocity{0}; ///< Instrument
	bool operator==(const OutputIdentity&) const = default;
};

/// @brief What the arrangement does with an output: mute, solo, arm.
struct ArrangementFlags {
	bool muted_in_arrangement{false};
	bool soloing_in_arrangement{false};
	bool armed_for_recording{false};
	bool operator==(const ArrangementFlags&) const = default;
};

/// @brief How a MIDI or CV track talks to its device. Its fields change together (a device definition names its
/// labels; a channel and its suffix agree).
struct OutputDevice {
	int32_t channel{0};                       ///< NonAudioInstrument (MIDI_OUT/CV)
	int32_t channel_suffix{-1};               ///< MIDIInstrument
	std::string device_definition_file_name;  ///< MIDIInstrument
	bool collapse_aftertouch{false};          ///< MIDIInstrument
	bool collapse_mpe{true};                  ///< MIDIInstrument
	uint8_t output_mpe_y{0};                  ///< MIDIInstrument (CCNumber underlying)
	CVMode cv2_source{CVMode::OFF};           ///< CVInstrument
	bool hide_unlabeled_cc{false};            ///< MIDIInstrument: its CC menus offer only labelled CCs
	std::map<uint8_t, std::string> cc_labels; ///< MIDIInstrument: the user's names for its CCs, by number
	bool operator==(const OutputDevice&) const = default;
};

/// @brief What an audio track records and plays. Its fields change together (a mode and the track it records from).
struct AudioSettings {
	int8_t input_channel{1};                          ///< an index of kInputChannelWords (left)
	uint8_t audio_mode{0};                            ///< an index of kAudioModeWords (player)
	std::optional<uint32_t> recording_from_output_id; ///< the track it records from, by id
	bool operator==(const AudioSettings&) const = default;
};

/// @brief The DOM-owned record for one engine Output, in shared parts (parts.h): a copy shares every part, a write
/// copies only the part it changes, and an undo puts back the parts its step changed.
///
/// Keyed by Output::id() in OutputStructure, mirroring DocDrum/DrumStructure. Covers the fields common to every
/// output type (instruments, kits, audio outputs) plus per-instrument-type descriptors. Rebuilt from the engine at
/// load and save.
struct DocOutput {
	Part<OutputIdentity> identity;
	Part<ArrangementFlags> arrangement;
	Part<OutputDevice> device;
	/// MIDIInstrument: what each mod knob sends, knob 0 then 1 of each mod button in turn; a knob past the end sends
	/// nothing.
	PartArray<ModKnobCc> mod_knob_ccs;
	Part<AudioSettings> audio; ///< AudioOutput
	/// The instrument a synth track (a `sound` element) plays; absent for every other kind.
	Part<std::optional<InstrumentSlot>> instrument;
	/// The output's knobs: a synth track's mod knobs and learned MIDI knobs, a kit's or an audio track's learned MIDI
	/// knobs, each pointed at a param of its engine.
	Part<std::vector<ControllerMapping>> controls;
	/// A kit's or an audio track's effects; absent for every other kind.
	Part<std::optional<FxChain>> effects;
	/// A synth track's own arp, which a new clip on it starts from; absent unless its element held one.
	Part<std::optional<ArpRecord>> arp;
	/// Keys a document held here that this firmware does not know, written back unchanged.
	Part<serialization::schema::Extras> extras;
	/// A melodic track's bend ranges while it has no clip ("bendRange", "bendRangeMPE"), in semitones: set by a MIDI
	/// bend-range message or a learn on the clipless track, carried with its expression set to its first clip; none
	/// for a range never set, which plays the device default and writes nothing (P5-4a2c3b3, decision 8).
	std::optional<int32_t> bend_range;
	std::optional<int32_t> bend_range_mpe;
	/// A kit's selected row, by its drum's id; none when no row is selected.
	std::optional<uint32_t> selected_drum;
	uint8_t mod_knob_mode{0};
	/// Track Link: the track's controls edit its baselines, every clip following, instead of the clip's value. Saved
	/// in songs, never in presets; carried to the instrument that replaces this one.
	bool track_link{false};

	auto parts() {
		return std::tie(identity, arrangement, device, mod_knob_ccs, audio, instrument, controls, effects, arp, extras,
		                bend_range, bend_range_mpe, selected_drum, mod_knob_mode, track_link);
	}
	[[nodiscard]] auto parts() const {
		return std::tie(identity, arrangement, device, mod_knob_ccs, audio, instrument, controls, effects, arp, extras,
		                bend_range, bend_range_mpe, selected_drum, mod_knob_mode, track_link);
	}

	/// Equal when every part's payload and every field is.
	bool operator==(const DocOutput&) const = default;
};

static_assert(parts_cover<DocOutput>(), "every member of DocOutput is in its parts()");

} // namespace deluge::project
