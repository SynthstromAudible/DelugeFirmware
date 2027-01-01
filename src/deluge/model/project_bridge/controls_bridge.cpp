/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "model/project_bridge/controls_bridge.h"
#include "model/edits/write_recorder.h"

#include "base/error.h"
#include "base/function_ref.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "host/chains/naming.h"
#include "instruments/classic/cable_codec.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/codec.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/naming.h"
#include "instruments/classic/pages.h"
#include "instruments/classic/route_key.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_rules.h"
#include "instruments/classic/words.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/preview_scope.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_controls.h"
#include "model/edits/setting_step.h"
#include "model/fx/effects_binding.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/model_log.h"
#include "model/output.h"
#include "model/project_bridge/cable_bridge.h"
#include "model/project_bridge/chain_bridge.h"
#include "model/project_bridge/clean_entries.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "modulation/knob_target.h"
#include "modulation/params/param.h"
#include "plugin/state_handle.h"
#include "plugin/types/param_naming.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/capture_stores.h"
#include "project/controller_mapping.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"

import std.compat;
import deluge.instruments.classic.patch;
import deluge.serialization.version;
import deluge.serialization.value;

using namespace deluge::log::literals;
using deluge::model::model_log;

namespace deluge::bridge {

namespace params = deluge::modulation::params;
using deluge::project::ControllerMapping;
using deluge::project::ModKnobControl;

deluge::project::ParamTarget controlTargetOf(const deluge::modulation::KnobTarget& knob, params::Kind unpatchedKind) {
	if (knob && knob->space == deluge::project::ParamSpace::ARP) {
		return *knob;
	}
	const deluge::instruments::classic::patch::CableTarget word = deluge::modulation::knobWord(knob);
	if (!word.is_param()) {
		return deluge::project::engine_target(cableDepthIdOf(word.word).value);
	}
	const int32_t p = word.param_index();
	if (p >= params::UNPATCHED_START) {
		return deluge::project::engine_target(paramIdOf(unpatchedKind, p - params::UNPATCHED_START).value);
	}
	return deluge::project::engine_target(paramIdOf(params::Kind::Patched, p).value);
}

deluge::project::ParamTarget controlTargetOf(const deluge::modulation::KnobTarget& knob, project::OwnerPlugin owner) {
	return controlTargetOf(knob, owner == project::OwnerPlugin::INSTRUMENT ? params::Kind::UnpatchedSound
	                                                                       : params::Kind::UnpatchedGlobal);
}

std::vector<ControllerMapping> controlsOf(::Sound& sound) {
	std::vector<ControllerMapping> controls;
	for (uint8_t button = 0; button < kNumModButtons; ++button) {
		for (uint8_t knob = 0; knob < kNumPhysicalModKnobs; ++knob) {
			controls.push_back({ModKnobControl{button, knob},
			                    controlTargetOf(sound.modKnobs[button][knob].target, params::Kind::UnpatchedSound)});
		}
	}
	return controls;
}

static_assert(kNumModButtons == 8, "a knob pair per mod button");

deluge::instruments::classic::KnobPairs knobPairsOf(const std::vector<ControllerMapping>& controls) {
	deluge::instruments::classic::KnobPairs pairs{};
	for (const ControllerMapping& mapping : controls) {
		const ModKnobControl& knob = mapping.control;
		// The plugin's pairs name its own params; a knob on the arp's is the controls' alone (writeKnobPairs keeps it)
		if (knob.button < pairs.size() && knob.knob < kNumPhysicalModKnobs
		    && mapping.target.space == deluge::project::ParamSpace::ENGINE) {
			(knob.knob == 0 ? pairs[knob.button].lower : pairs[knob.button].upper) = mapping.target.id;
		}
	}
	return pairs;
}

std::vector<ControllerMapping> controlsOf(const deluge::instruments::classic::KnobPairs& pairs) {
	std::vector<ControllerMapping> controls;
	controls.reserve(pairs.size() * kNumPhysicalModKnobs);
	for (uint8_t button = 0; button < pairs.size(); ++button) {
		controls.push_back({ModKnobControl{button, 0}, deluge::project::engine_target(pairs[button].lower.value)});
		controls.push_back({ModKnobControl{button, 1}, deluge::project::engine_target(pairs[button].upper.value)});
	}
	return controls;
}

bool writeKnobPairs(
    ::Sound& sound, ::Song& song,
    deluge::base::function_ref<deluge::instruments::classic::KnobPairs(const deluge::instruments::classic::KnobPairs&)>
        change) {
	const std::optional<deluge::project::ControlsAddress> address = controlsAddressOf(sound);
	const std::vector<ControllerMapping>* record = address ? song.project.controls(*address) : nullptr;
	// A record not holding all the mod knobs would read the missing ones as param id 0: the engine's knobs stand in.
	const bool whole = record != nullptr && record->size() == kNumModButtons * kNumPhysicalModKnobs;
	const std::vector<ControllerMapping> before = whole ? *record : controlsOf(sound);
	const deluge::instruments::classic::KnobPairs knobs = knobPairsOf(before);
	const deluge::instruments::classic::KnobPairs changed = change(knobs);
	if (changed == knobs) {
		return false;
	}
	std::vector<ControllerMapping> controls = controlsOf(changed);
	// A knob on the arp's param stays on it where the change left its pair's slot alone
	for (const ControllerMapping& knob : before) {
		if (knob.target.space != deluge::project::ParamSpace::ARP || knob.control.button >= changed.size()) {
			continue;
		}
		const auto slot = [&knob](const deluge::instruments::classic::KnobPairs& pairs) {
			return knob.control.knob == 0 ? pairs[knob.control.button].lower : pairs[knob.control.button].upper;
		};
		if (slot(changed) == slot(knobs)) {
			for (ControllerMapping& out : controls) {
				if (out.control == knob.control) {
					out.target = knob.target;
				}
			}
		}
	}
	if (record == nullptr) {
		applyControls(sound, controls);
		return true;
	}
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetControls edit{*address, controls};
	// A step of its own (inside another write's transaction, part of that one); under a browser's preview, the
	// preview's step, which takes what it lands
	const std::optional<deluge::edits::StepOpening> preview = deluge::edits::PreviewScope::open_step();
	if (deluge::edits::apply(ctx, edit,
	                         preview ? *preview : deluge::edits::setting_step(deluge::edits::next_setting_run()))
	    != Error::NONE) {
		// The record resolved but its owner did not: write both copies, so they stay equal.
		model_log::info("controls refused: knobs written directly"_f);
		applyControls(sound, controls);
		*song.project.write_controls(*address, deluge::edits::recorder()) = std::move(controls);
	}
	return true;
}

void remapKnobsForMode(::Sound& sound, ::Song& song, deluge::instruments::classic::SynthMode from,
                       deluge::instruments::classic::SynthMode to) {
	writeKnobPairs(sound, song, [from, to](const deluge::instruments::classic::KnobPairs& knobs) {
		return deluge::instruments::classic::remap_for_mode(from, to, knobs);
	});
}

void refreshControls(::Song& song) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->doc() == nullptr) {
			continue;
		}
		switch (output->type) {
		case OutputType::SYNTH: {
			auto& sound = *static_cast<SoundInstrument*>(output);
			output->writeDoc()->controls.write() = controlsOf(sound);
			break;
		}
		case OutputType::KIT: {
			Kit* kit = static_cast<Kit*>(output);
			output->writeDoc()->controls.write().clear();
			for (Drum* drum : kit->drums()) {
				if (drum->type != DrumType::SOUND || !drum->id()) {
					continue;
				}
				auto& sound = *static_cast<SoundDrum*>(drum);
				if (song.project.drum_structure.find(*drum->id()) != nullptr) {
					auto controls = controlsOf(sound);
					song.project.drum_structure
					    .write(*drum->id(), deluge::edits::sink<deluge::project::DrumRecords>(song.project))
					    ->controls.write() = std::move(controls);
				}
			}
			break;
		}
		case OutputType::AUDIO:
			output->writeDoc()->controls.write().clear();
			break;
		default:
			break;
		}
	}
}

deluge::modulation::KnobTarget knobOfControl(deluge::plugin::ParamId target, params::Kind unpatchedKind) {
	if ((target.value & deluge::instruments::classic::kCableDepthFlag) != 0) { // a cable's depth
		return deluge::modulation::knobTargetOf({cableWordOf(target)});
	}
	if (const std::optional<int32_t> patched = runtimeIndexOf(params::Kind::Patched, target)) {
		return deluge::modulation::knobParam(static_cast<uint32_t>(*patched));
	}
	if (const std::optional<int32_t> unpatched = runtimeIndexOf(unpatchedKind, target)) {
		return deluge::modulation::knobParam(static_cast<uint32_t>(params::UNPATCHED_START + *unpatched));
	}
	return std::nullopt;
}

deluge::modulation::KnobTarget knobOfControl(deluge::project::ParamTarget target, params::Kind unpatchedKind) {
	if (target.space == deluge::project::ParamSpace::ARP) {
		return target; // the arp's param, which a knob names as itself
	}
	if (target.space != deluge::project::ParamSpace::ENGINE) {
		return std::nullopt;
	}
	return knobOfControl(target.id, unpatchedKind);
}

std::optional<deluge::project::ControlsAddress> controlsAddressOf(::Sound& sound) {
	using Kind = deluge::project::ControlsAddress::Kind;
	if (sound.isDrum()) {
		auto& drum = static_cast<SoundDrum&>(sound);
		return drum.doc() != nullptr && drum.id()
		           ? std::optional{deluge::project::ControlsAddress{Kind::DRUM, *drum.id()}}
				   : std::nullopt;
	}
	auto& synth = static_cast<SoundInstrument&>(sound);
	return synth.doc() != nullptr && synth.id()
	           ? std::optional{deluge::project::ControlsAddress{Kind::OUTPUT, *synth.id()}}
			   : std::nullopt;
}

namespace {

/// The owner of @p output's own controls: a synth's sound, a kit or an audio track; none for any other output.
deluge::model::LaneOwner ownControlsOf(Output& output) {
	switch (output.type) {
	case OutputType::SYNTH:
	case OutputType::KIT:
	case OutputType::AUDIO:
		return deluge::model::owner_of(output);
	default:
		return {};
	}
}

/// Call @p visit with every output and hibernating instrument of @p song until it answers true.
template <typename Visit>
void forEachOutput(::Song& song, Visit visit) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (visit(*output)) {
			return;
		}
	}
	for (Output* output : song.live.parked.parked()) {
		if (visit(*output)) {
			return;
		}
	}
}

} // namespace

std::optional<deluge::project::ControlsAddress> controlsAddressOf(const deluge::model::LaneOwner& owner, ::Song& song) {
	using Kind = deluge::project::ControlsAddress::Kind;
	if (deluge::model::is_none(owner)) {
		return std::nullopt;
	}
	if (owner == deluge::model::LaneOwner{&song.live.master_channel}) {
		return deluge::project::ControlsAddress{Kind::SONG, 0};
	}
	std::optional<deluge::project::ControlsAddress> found;
	forEachOutput(song, [&](Output& output) {
		if (ownControlsOf(output) == owner && output.doc() != nullptr && output.id()) {
			found = deluge::project::ControlsAddress{Kind::OUTPUT, *output.id()};
			return true;
		}
		if (output.type == OutputType::KIT) {
			for (Drum* drum : static_cast<Kit&>(output).drums()) {
				if (drum->type == DrumType::SOUND && deluge::model::owner_of(*drum) == owner) {
					found = controlsAddressOf(*static_cast<SoundDrum*>(drum));
					return true;
				}
			}
		}
		return false;
	});
	return found;
}

Output* outputWithId(::Song& song, uint32_t id) {
	Output* found = nullptr;
	forEachOutput(song, [&](Output& output) {
		if (output.id() == id) {
			found = &output;
		}
		return found != nullptr;
	});
	return found;
}

Drum* drumWithId(::Song& song, uint32_t id) {
	Drum* found = nullptr;
	forEachOutput(song, [&](Output& output) {
		if (output.type == OutputType::KIT) {
			found = static_cast<Kit&>(output).drumWithId(id);
		}
		return found != nullptr;
	});
	return found;
}

::Sound* soundAt(::Song& song, deluge::project::ControlsAddress address) {
	using Kind = deluge::project::ControlsAddress::Kind;
	switch (address.kind) {
	case Kind::SONG:
		return nullptr;
	case Kind::OUTPUT: {
		Output* output = outputWithId(song, address.id);
		return output != nullptr && output->type == OutputType::SYNTH ? static_cast<SoundInstrument*>(output) : nullptr;
	}
	case Kind::DRUM:
		break;
	}
	Drum* drum = drumWithId(song, address.id);
	return drum != nullptr && drum->type == DrumType::SOUND ? static_cast<SoundDrum*>(drum) : nullptr;
}

std::optional<deluge::model::EffectsOwner> effectsOwnerAt(::Song& song, deluge::project::ControlsAddress address) {
	using Kind = deluge::project::ControlsAddress::Kind;
	if (address.kind == Kind::SONG) {
		return song.live.master_channel.effectsOwner();
	}
	if (address.kind == Kind::OUTPUT) {
		Output* output = outputWithId(song, address.id);
		return output != nullptr ? deluge::model::effects_owner_of(ownControlsOf(*output)) : std::nullopt;
	}
	::Sound* sound = soundAt(song, address);
	return sound != nullptr ? sound->effectsOwner() : std::nullopt;
}

deluge::model::LaneOwner controlsSlotAt(::Song& song, deluge::project::ControlsAddress address) {
	using Kind = deluge::project::ControlsAddress::Kind;
	if (address.kind == Kind::SONG) {
		return &song.live.master_channel;
	}
	if (address.kind == Kind::OUTPUT) {
		Output* output = outputWithId(song, address.id);
		return output != nullptr ? ownControlsOf(*output) : deluge::model::LaneOwner{};
	}
	::Sound* sound = soundAt(song, address);
	return sound != nullptr ? deluge::model::LaneOwner{sound} : deluge::model::LaneOwner{};
}

void applyControls(::Sound& sound, const std::vector<ControllerMapping>& controls) {
	for (const ControllerMapping& mapping : controls) {
		const ModKnobControl& knob = mapping.control;
		if (knob.button < kNumModButtons && knob.knob < kNumPhysicalModKnobs) {
			sound.modKnobs[knob.button][knob.knob].target = knobOfControl(mapping.target, params::Kind::UnpatchedSound);
		}
	}
}

void recordOutputControls(::Output& output, ::Song& song) {
	if (output.doc() == nullptr || !output.id()) {
		return;
	}
	std::vector<ControllerMapping>* record = song.project.write_controls(
	    {deluge::project::ControlsAddress::Kind::OUTPUT, *output.id()}, deluge::edits::recorder());
	if (deluge::model::is_none(ownControlsOf(output)) || record == nullptr) {
		return;
	}
	*record = output.type == OutputType::SYNTH ? controlsOf(*static_cast<SoundInstrument*>(&output))
	                                           : std::vector<ControllerMapping>{};
}

namespace {

/// A sound element's instrument, read onto a new synth's state as a load reads it: a new sound's state follows the song
/// of @p tick_magnitude (its delay and sidechain sync), and a file that leaves those out keeps them.
deluge::plugin::StateHandle decodeInstrument(const deluge::serialization::Value& element, int32_t tick_magnitude,
                                             const serialization::version::FirmwareVersion& firmware) {
	deluge::instruments::classic::SoundState state = deluge::instruments::classic::with_song_defaults(
	    deluge::instruments::classic::SoundState{}, deluge::model::songDefaults(tick_magnitude));
	(void)readSoundElement(element, state, tick_magnitude, firmware);
	return deluge::plugin::StateHandle::of<deluge::instruments::classic::DelugeSynth>(std::move(state));
}

void encodeInstrument(const deluge::plugin::StateHandle& state, deluge::serialization::Value& element,
                      int32_t tick_magnitude) {
	for (const auto& [key, value] : state.encode({.input_tick_magnitude = tick_magnitude}).entries()) {
		element.set(key, value);
	}
}

} // namespace

deluge::project::CodecPlugins codecPlugins() {
	static const std::array<deluge::plugin::ParamNaming, 2> namings{deluge::instruments::classic::kNaming,
	                                                                deluge::host::chains::kNaming};
	return {.namings = namings,
	        .chains = chainCodec(),
	        .instruments = {.decode = &decodeInstrument,
	                        .encode = &encodeInstrument,
	                        .write_entries = &writeInstrumentEntries,
	                        .read_entries = &readInstrumentEntries,
	                        .decode_cable_depths = &decodeCableDepths,
	                        .decode_cable_list = &decodeCableList,
	                        .depth_of_cable = &depthOfCableWord,
	                        .cable_of_depth = &cableWordIdOf,
	                        .route_key = &deluge::instruments::classic::route_key,
	                        .route_of_key = &deluge::instruments::classic::route_of_key,
	                        .encode_cable_list = &deluge::instruments::classic::encode_cable_list,
	                        .target_is_live = &deluge::instruments::classic::target_is_live}};
}

} // namespace deluge::bridge
