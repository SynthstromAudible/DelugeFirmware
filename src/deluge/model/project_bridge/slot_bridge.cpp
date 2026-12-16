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

#include "model/project_bridge/slot_bridge.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/sound_state.h"
#include "libdeluge/system.h"
#include "model/edits/edit.h"
#include "model/edits/set_dx_patch.h"
#include "model/edits/set_source_ranges.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/setting_apply.h"
#include "model/project_bridge/source_bridge.h"
#include "plugin/plugin.h"
#include "plugin/state_handle.h"
#include "project/controller_mapping.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"

#include "instruments/classic/codec.h"
#include "instruments/classic/deluge_synth.h"
#include "instruments/classic/settings.h"
#include "instruments/classic/state_access.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/song/song.h"
#include "plugin/types/plugin_id.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/slot_writer.h"
#include "project/structure_codec.h"
#include "serialization/firmware_version.h"
#include "serialization/tree.h"
#include "storage/storage_manager.h"
#include "storage/value_serializer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::bridge {

std::expected<void, deluge::plugin::StateError> readSoundElement(const deluge::serialization::Value& element,
                                                                 deluge::instruments::classic::SoundState& state,
                                                                 int32_t tick_magnitude,
                                                                 const FirmwareVersion& firmware) {
	if (auto read = deluge::instruments::classic::decode(element, state, {.input_tick_magnitude = tick_magnitude});
	    !read) {
		return read;
	}
	deluge::instruments::classic::settle_as_written(state, deluge::serialization::firmware_of(element, firmware));
	return {};
}

void adoptSoundState(::Sound& sound, deluge::project::SlotAddress address, ::Song& song) {
	if (sound.slotModel() == &song.project && sound.slotAddress() == address
	    && song.project.resolveSlot(address) != nullptr) {
		return; // the sound plays this slot's state already
	}
	{
		std::optional<deluge::project::SlotWriter> slot = song.project.writeSlot(address);
		if (!slot) {
			return;
		}
		slot->slot() = deluge::project::InstrumentSlot{
		    .plugin = std::string(deluge::plugin::kDelugeInstrument.name),
		    .state = deluge::plugin::StateHandle::of<deluge::instruments::classic::DelugeSynth>({}),
		    .tick_magnitude = song.getInputTickMagnitude()};
	}
	// What the sound plays moves into the record, which it then plays: its own state, or a copy of the record it
	// plays now, which stays that record's.
	sound.bindSlot(song.project, address);
}

namespace {

/// The record slot of @p sound, when a track or kit row has adopted it.
const deluge::project::InstrumentSlot* slotOf(::Sound& sound) {
	const std::optional<deluge::project::InstrumentSlot>* slot = nullptr;
	if (sound.isDrum()) {
		const auto& drum = static_cast<const SoundDrum&>(sound);
		slot = drum.doc() != nullptr ? &drum.doc()->instrument : nullptr;
	}
	else {
		const auto& synth = static_cast<const SoundInstrument&>(sound);
		slot = synth.doc() != nullptr ? &synth.doc()->instrument.value() : nullptr;
	}
	return slot != nullptr && slot->has_value() ? &**slot : nullptr;
}

/// The sound of @p output whose slot @p address names, or nullptr.
::Sound* soundIn(Output& output, deluge::project::SlotAddress address) {
	using Kind = deluge::project::SlotAddress::Kind;
	if (output.type == OutputType::SYNTH && address.kind == Kind::OUTPUT && output.id() == address.id) {
		return static_cast<SoundInstrument*>(&output);
	}
	if (output.type == OutputType::KIT && address.kind == Kind::DRUM) {
		for (Drum* drum : static_cast<Kit&>(output).drums()) {
			if (drum->type == DrumType::SOUND && drum->id() == address.id) {
				return static_cast<SoundDrum*>(drum);
			}
		}
	}
	return nullptr;
}

} // namespace

std::optional<deluge::project::SlotAddress> slotAddressOf(::Sound& sound) {
	if (slotOf(sound) == nullptr) {
		return std::nullopt;
	}
	using Kind = deluge::project::SlotAddress::Kind;
	if (sound.isDrum()) {
		return deluge::project::SlotAddress{Kind::DRUM, *static_cast<SoundDrum&>(sound).id()};
	}
	return deluge::project::SlotAddress{Kind::OUTPUT, *static_cast<SoundInstrument&>(sound).id()};
}

::Sound* soundAt(::Song& song, deluge::project::SlotAddress address) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (::Sound* sound = soundIn(*output, address)) {
			return sound;
		}
	}
	for (Instrument* sleeping = song.live.media.first_hibernating_instrument; sleeping != nullptr;
	     sleeping = static_cast<Instrument*>(sleeping->next)) {
		if (::Sound* sound = soundIn(*sleeping, address)) {
			return sound;
		}
	}
	return nullptr;
}

::Kit* kitAt(::Song& song, uint32_t id) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->id() == id && output->type == OutputType::KIT) {
			return static_cast<Kit*>(output);
		}
	}
	return nullptr;
}

deluge::serialization::Value withLeaf(const deluge::serialization::Value& tree, std::string_view path,
                                      deluge::serialization::Value leaf) {
	const size_t slash = path.find('/');
	const std::string_view key = path.substr(0, slash);
	const deluge::serialization::Value* held = tree.isMap() ? tree.find(key) : nullptr;
	deluge::serialization::Value value =
	    slash == std::string_view::npos ? std::move(leaf)
	                                    : withLeaf(held != nullptr ? *held : deluge::serialization::Value::makeMap(),
	                                               path.substr(slash + 1), std::move(leaf));
	deluge::serialization::Value out = deluge::serialization::Value::makeMap();
	bool placed = false;
	if (tree.isMap()) {
		for (const auto& [name, entry] : tree.entries()) {
			if (name == key) {
				out.set(name, std::move(value));
				placed = true;
			}
			else {
				out.set(name, entry);
			}
		}
	}
	if (!placed) {
		out.set(std::string(key), std::move(value));
	}
	return out;
}

Error commitState(::Sound& sound, const deluge::instruments::classic::SlotChange& change, ::Song& song) {
	const deluge::instruments::classic::SoundState before = sound.state();
	sound.writeRecord().state() = change.state;
	Error error = applyChange(sound, before, change.state, song);
	// The runtime reshapes ranges as it takes a type (keeping only top notes across kinds), which it reflects into the
	// record: the gates' audit checks that the record is the change's afterwards.
	if (error == Error::NONE && typedWriteAuditOn() && !(sound.state() == change.state)) {
		error = Error::UNSPECIFIED;
	}
	return error;
}

TypedWriteAudit& typedWriteAudit() {
	static TypedWriteAudit audit;
	return audit;
}

std::optional<deluge::serialization::Value> typedWriteAuditBase(const ::Sound& sound,
                                                                const deluge::project::InstrumentSlot& slot) {
	if (!typedWriteAuditOn()) {
		return std::nullopt;
	}
	return deluge::instruments::classic::encode(sound.state(), {.input_tick_magnitude = slot.tick_magnitude});
}

void auditTypedWrite(const ::Sound& sound, const deluge::project::InstrumentSlot& slot,
                     const deluge::serialization::Value& whole, const deluge::serialization::Value& element,
                     const std::expected<deluge::instruments::classic::SlotChange, deluge::plugin::StateError>& got,
                     std::string_view what) {
	TypedWriteAudit& audit = typedWriteAudit();
	const auto want = deluge::instruments::classic::decode_change(element, whole, sound.state(),
	                                                              {.input_tick_magnitude = slot.tick_magnitude});
	audit.writes++;
	const bool same =
	    want.has_value() == got.has_value() && (!want || (want->state == got->state && want->changed == got->changed));
	if (!same) {
		audit.mismatches++;
		if (audit.first.empty()) {
			audit.first = std::string(what)
			              + (want.has_value() != got.has_value()
			                     ? " (one refused)"
			                     : (want->changed != got->changed ? " (touched entries)" : " (state)"));
		}
	}
}

void auditSettingWrite(const deluge::instruments::classic::SoundState& before, std::string_view path,
                       const deluge::serialization::Value& value,
                       const std::expected<deluge::instruments::classic::SlotChange, deluge::plugin::StateError>& want,
                       const std::expected<deluge::instruments::classic::SlotChange, deluge::plugin::StateError>& got) {
	TypedWriteAudit& audit = typedWriteAudit();
	if (!typedWriteAuditOn()) {
		return;
	}
	audit.writes++;
	std::string_view why;
	if (want.has_value() != got.has_value()) {
		why = " (one refused)";
	}
	else if (want && got->state == want->state) {
		const bool named = std::ranges::all_of(
		    got->changed, [&](std::string_view key) { return std::ranges::contains(want->changed, key); });
		if (got->changed != deluge::instruments::classic::changed_entries(before, got->state) || !named) {
			why = " (touched entries)";
		}
	}
	else if (want) {
		// The old way lost a write the file cannot hold: the typed state is the old way's with that field written.
		deluge::instruments::classic::SoundState again = want->state;
		(void)deluge::instruments::classic::write_setting(again, path, value);
		const std::string_view key = path.substr(0, path.find('/'));
		if (!(again == got->state)
		    || deluge::instruments::classic::changed_entries(want->state, got->state)
		           != std::vector<std::string_view>{key}) {
			why = " (state)";
		}
	}
	if (!why.empty()) {
		audit.mismatches++;
		if (audit.first.empty()) {
			audit.first = std::string(path) + "=" + value.str() + std::string(why);
		}
	}
}

void recordLoadedSound(::Sound& sound, ::Song& song) {
	const std::optional<deluge::project::SlotAddress> address = slotAddressOf(sound);
	const deluge::project::InstrumentSlot* slot = address ? song.project.resolveSlot(*address) : nullptr;
	if (slot == nullptr) {
		return;
	}
	{
		AudioExcludedSection section; // the render reads the effects' projection
		sound.projectEffects();
	}
	// What loading made of each oscillator reaches its record as the Edits a gesture would make, in this tick: the
	// ranges' clamped zones and found files (a source whose record already holds what it loaded takes no Edit)
	deluge::edits::Context ctx{song, song.project};
	for (int32_t s = 0; s < kNumSources; s++) {
		const auto id = static_cast<deluge::instruments::classic::SourceId>(s);
		if (std::vector<synth::SourceRange> held = rangesOf(sound.sourceResources[s]);
		    !std::ranges::equal(held, deluge::instruments::classic::source_ranges(sound.state(), id))) {
			deluge::edits::SetSourceRanges ranges{*address, static_cast<uint8_t>(s), std::move(held)};
			(void)deluge::edits::apply(ctx, ranges);
		}
	}
	if (const std::optional<deluge::project::ControlsAddress> owner = controlsAddressOf(sound)) {
		if (std::vector<deluge::project::ControllerMapping>* controls = song.project.resolveControls(*owner)) {
			*controls = controlsOf(sound); // the knobs the load read
		}
	}
}

void recordLoadedOutput(::Output& output, ::Song& song) {
	const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Load}; // a read output's records
	auto record = [&](::Sound& sound) { recordLoadedSound(sound, song); };
	if (output.type == OutputType::SYNTH) {
		record(*static_cast<SoundInstrument*>(&output));
	}
	else if (output.type == OutputType::KIT) {
		for (Drum* drum : static_cast<Kit&>(output).drums()) {
			if (drum->type == DrumType::SOUND) {
				record(*static_cast<SoundDrum*>(drum));
			}
		}
	}
}

void recordLoadedSounds(::Song& song) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		recordLoadedOutput(*output, song);
	}
	for (Output* sleeping = song.live.media.first_hibernating_instrument; sleeping != nullptr;
	     sleeping = sleeping->next) {
		recordLoadedOutput(*sleeping, song);
	}
}

} // namespace deluge::bridge
