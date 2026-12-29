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

// What tools/deluge-upgrade's settings pass needs from the firmware, and what the app does with a card's MIDI
// settings. Run as the midi_settings_reference scenario (scenarios/drivers/driver.h):
//
//   midi_settings_reference reference <out.json>
//       the factory follow map, each old follow-file tag's params, each device's factory settings, MIDI follow's
//       default settings and the settings documents' schema revisions
//
//   midi_settings_reference roundtrip <SETTINGS/MIDI dir> <slots.json|-> <out.json>
//       the folder's documents decoded by the firmware's codecs into the store as the loader assembles it, the command
//       slots imported as flash holds them, the store applied, and what the app then does (midi_settings_snapshot.h)
//
// The expected behaviour of the old XML files (tests/golden/midi/expected/) was recorded by next's readers before
// stage 3 deleted them, and is fixed from here on.
//
// Exit: 0 = written; 255 = usage or IO.

#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_app.h"
#include "model/project_bridge/param_ids.h"
#include "modulation/params/param.h"
#include "plugin/types/param.h"
#include "project/device_settings.h"
#include "project/midi_command_codec.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_codec.h"
#include "project/midi_settings_projection.h"
#include "project/midi_settings_store.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/midi_settings_snapshot.h"
#include "serialization/parse_json.h"
#include "serialization/write_json.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

import deluge.instruments.classic.params;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

namespace {

using deluge::scenarios::driver::Io;
using deluge::serialization::Value;

constexpr int kUsage = 255;

/// @p path's bytes; none when it cannot be read.
std::optional<std::string> read_file(const std::filesystem::path& path) {
	std::ifstream in{path, std::ios::binary};
	if (!in) {
		return std::nullopt;
	}
	return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

bool write_file(const char* path, std::string_view bytes) {
	std::ofstream out{path, std::ios::binary};
	return out && out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

/// Every name the old follow file's reader matched against, in its order: patched, unpatched sound, arp, unpatched
/// global.
std::vector<std::string> follow_tags() {
	std::vector<std::string> tags;
	std::set<std::string> seen;
	const auto add = [&](const char* name) {
		if (name != nullptr && *name != '\0' && seen.insert(name).second) {
			tags.emplace_back(name);
		}
	};
	for (uint8_t id = 0; id < deluge::modulation::params::GLOBAL_NONE; id++) {
		add(deluge::modulation::params::paramNameForFile(deluge::modulation::params::Kind::Patched, id, true));
	}
	for (uint8_t id = 0; id < deluge::modulation::params::UNPATCHED_SOUND_MAX_NUM; id++) {
		add(deluge::modulation::params::paramNameForFile(deluge::modulation::params::Kind::UnpatchedSound,
		                                                 deluge::modulation::params::UNPATCHED_START + id, true));
	}
	for (const deluge::note_devices::arp::params::Param& row : deluge::note_devices::arp::params::kParams) {
		add(std::string{row.info.file_name}.c_str());
	}
	for (uint8_t id = 0; id < deluge::modulation::params::UNPATCHED_GLOBAL_MAX_NUM; id++) {
		add(deluge::modulation::params::paramNameForFile(deluge::modulation::params::Kind::UnpatchedGlobal,
		                                                 deluge::modulation::params::UNPATCHED_START + id, true));
	}
	return tags;
}

/// The params an old follow file's tag named: a sound's and a global effectable's, as next's reader mapped it.
struct TagParams {
	std::optional<deluge::project::ParamTarget> sound;
	std::optional<deluge::project::ParamTarget> global;
};

/// What next's `MidiFollow::readDefaultMappingsFromFile` mapped @p tag to, in its order: a patched param (not a cable
/// destination alone), else an unpatched sound param; an arp param on a global effectable, and on a sound where no
/// sound param took the name; else an unpatched global param.
TagParams tag_params(const std::string& tag) {
	namespace params = deluge::modulation::params;
	using deluge::project::OwnerPlugin;
	TagParams found;
	for (uint8_t id = 0; id < params::GLOBAL_NONE && !found.sound; id++) {
		const deluge::plugin::ParamInfo* row = deluge::plugin::find_param(
		    deluge::instruments::classic::params::kParams, deluge::instruments::classic::params::flat_param_id(id));
		if ((row == nullptr || !row->flags.has(deluge::plugin::ParamFlag::DestinationOnly))
		    && tag == params::paramNameForFile(params::Kind::Patched, id, true)) {
			found.sound = deluge::bridge::targetOf(OwnerPlugin::INSTRUMENT, params::Kind::Patched, id);
		}
	}
	for (uint8_t id = 0; id < params::UNPATCHED_SOUND_MAX_NUM && !found.sound; id++) {
		if (tag == params::paramNameForFile(params::Kind::UnpatchedSound, params::UNPATCHED_START + id, true)) {
			found.sound = deluge::bridge::targetOf(OwnerPlugin::INSTRUMENT, params::Kind::UnpatchedSound, id);
		}
	}
	if (const std::optional<deluge::plugin::ParamId> arp = deluge::note_devices::arp::params::find_by_file_name(tag)) {
		const deluge::project::ParamTarget target{.space = deluge::project::ParamSpace::ARP, .id = *arp};
		found.sound = found.sound.value_or(target);
		found.global = target;
		return found;
	}
	for (uint8_t id = 0; id < params::UNPATCHED_GLOBAL_MAX_NUM; id++) {
		if (tag == params::paramNameForFile(params::Kind::UnpatchedGlobal, params::UNPATCHED_START + id, true)) {
			found.global = deluge::bridge::targetOf(OwnerPlugin::GLOBAL_EFFECTABLE, params::Kind::UnpatchedGlobal, id);
			break;
		}
	}
	return found;
}

/// Each tag's params, for the tags that name any.
Value params_json() {
	Value params = Value::make_map();
	const Value none = Value::make_null();
	for (const std::string& tag : follow_tags()) {
		const TagParams found = tag_params(tag);
		if (!found.sound && !found.global) {
			continue;
		}
		Value both = Value::make_map();
		both.set("sound", found.sound ? deluge::scenarios::midi_settings::param_json(*found.sound,
		                                                                             deluge::project::ParamScope::Sound)
		                              : none);
		both.set("global", found.global ? deluge::scenarios::midi_settings::param_json(
		                                      *found.global, deluge::project::ParamScope::Global)
		                                : none);
		params.set(tag, std::move(both));
	}
	return params;
}

/// Each kind of device's factory settings, as a device file's body: DIN, the three upstream USB ports and a hosted
/// device (any hosted device's are the same).
Value factory_devices_json() {
	using namespace deluge::project;
	Value devices = Value::make_array();
	for (const MidiDeviceRef& device :
	     {MidiDeviceRef{MidiDin{}}, MidiDeviceRef{MidiUsbUpstream{.port = 1}},
	      MidiDeviceRef{MidiUsbUpstream{.port = 2}}, MidiDeviceRef{MidiUsbUpstream{.port = 3}},
	      MidiDeviceRef{MidiUsbDownstream{.name = "hosted", .vendor_id = 0, .product_id = 0, .port = std::nullopt}}}) {
		const Value file = encode_midi_device(deluge::midi::settings::factory_device(device), "reference");
		const Value* body = file.find("midiDevice");
		devices.append(body != nullptr ? *body : Value::make_map());
	}
	return devices;
}

/// The header a settings document of @p kind is written with.
Value header_of(const Value& document) {
	const Value* header = document.find("deluge");
	return header != nullptr ? *header : Value::make_map();
}

Value reference_json() {
	Value reference = Value::make_map();
	Value schema = Value::make_map();
	schema.set("midiDevice", header_of(deluge::project::encode_midi_device({}, "reference")));
	schema.set("midiMappings", header_of(deluge::project::encode_midi_mappings({}, "reference")));
	schema.set("midiFollow", header_of(deluge::project::encode_midi_follow({}, "reference")));
	reference.set("schema", std::move(schema));
	const Value factory = deluge::project::encode_midi_mappings(factoryFollowMappings(), "reference");
	const Value* body = factory.find("midiMappings");
	const Value* bindings = body != nullptr ? body->find("bindings") : nullptr;
	reference.set("factory", bindings != nullptr ? *bindings : Value::make_array());
	reference.set("params", params_json());
	reference.set("devices", factory_devices_json());
	const Value follow = deluge::project::encode_midi_follow({}, "reference");
	const Value* follow_body = follow.find("midiFollow");
	reference.set("followDefaults", follow_body != nullptr ? *follow_body : Value::make_map());
	return reference;
}

int reference_main(const char* out, Io io) {
	if (!write_file(out, deluge::serialization::write_json(reference_json()))) {
		std::fprintf(io.err, "cannot write %s\n", out);
		return kUsage;
	}
	return 0;
}

/// The settings document at @p path decoded by @p decode; none when absent or unreadable (noted on @p io).
template <typename Decode>
auto decode_file(const std::filesystem::path& path, Decode decode, Io io) {
	using Loaded = decltype(decode(std::declval<const Value&>())->value);
	const std::optional<std::string> text = read_file(path);
	const auto document = deluge::serialization::parse_json(text.value_or(""));
	if (!text || !document) {
		return std::optional<Loaded>{};
	}
	auto loaded = decode(*document);
	if (!loaded) {
		std::fprintf(io.err, "%s: does not decode\n", path.string().c_str());
		return std::optional<Loaded>{};
	}
	return std::optional<Loaded>{std::move(loaded->value)};
}

/// The store a load of @p midi assembles: Follow.json, each Devices/ file (in name order) and each map a stack names.
deluge::project::MidiSettings load_folder(const std::filesystem::path& midi, Io io) {
	using namespace deluge::project;
	MidiSettings store;
	if (auto follow = decode_file(midi / "Follow.json", &decode_midi_follow, io)) {
		store.follow = std::move(*follow);
		store.follow_state = FileState::Loaded;
	}
	std::vector<std::filesystem::path> devices;
	if (std::error_code error; std::filesystem::is_directory(midi / "Devices", error)) {
		for (const auto& entry : std::filesystem::directory_iterator{midi / "Devices"}) {
			if (entry.path().extension() == ".json") {
				devices.push_back(entry.path());
			}
		}
	}
	std::ranges::sort(devices);
	for (const std::filesystem::path& path : devices) {
		if (auto device = decode_file(path, &decode_midi_device, io)) {
			store.devices.push_back(
			    DeviceFile{.label = path.stem().string(), .settings = std::move(*device), .state = FileState::Loaded});
		}
	}
	std::vector<std::string> names;
	const auto add = [&](const std::vector<std::string>& stack) {
		for (const std::string& name : stack) {
			if (std::ranges::find(names, name) == names.end()) {
				names.push_back(name);
			}
		}
	};
	add(store.follow.mappings);
	for (const DeviceFile& device : store.devices) {
		add(device.settings.mappings);
	}
	for (const std::string& name : names) {
		MappingsFile file{.name = name, .mappings = {}};
		if (auto mappings = decode_file(midi / "Mappings" / (name + ".json"), &decode_midi_mappings, io)) {
			file.mappings = std::move(*mappings);
			file.state = FileState::Loaded;
		}
		store.library.push_back(std::move(file));
	}
	return store;
}

/// The command slots a slots file sets, as flash holds them: `[{"slot", "channelOrZone", "noteOrCc", "device"?,
/// "anyPort"?}…]`; every other slot empty.
std::optional<std::array<deluge::project::LegacySlot, deluge::project::kGlobalCommandCount>>
read_slots(const std::string& text, Io io) {
	std::array<deluge::project::LegacySlot, deluge::project::kGlobalCommandCount> slots{};
	const auto list = deluge::serialization::parse_json(text);
	if (!list || !list->is_array()) {
		std::fprintf(io.err, "slots: not a JSON array\n");
		return std::nullopt;
	}
	for (const Value& slot : list->items()) {
		const auto number = [&](std::string_view key) {
			const Value* v = slot.find(key);
			return v != nullptr && v->is_scalar() ? std::strtoll(v->str().c_str(), nullptr, 10) : 0LL;
		};
		const int64_t index = number("slot");
		if (index < 0 || index >= static_cast<int64_t>(slots.size())) {
			std::fprintf(io.err, "slots: slot %lld out of range\n", static_cast<long long>(index));
			return std::nullopt;
		}
		deluge::project::LegacySlot& legacy = slots[index];
		legacy.channel_or_zone = static_cast<uint8_t>(number("channelOrZone"));
		legacy.note_or_cc = static_cast<uint8_t>(number("noteOrCc"));
		if (const Value* device = slot.find("device"); device != nullptr) {
			legacy.device = deluge::project::decode_device(*device);
			auto* hosted = legacy.device ? std::get_if<deluge::project::MidiUsbDownstream>(&*legacy.device) : nullptr;
			if (hosted != nullptr && number("anyPort") != 0) {
				hosted->port.reset();
			}
		}
	}
	return slots;
}

int roundtrip_main(char** argv, Io io) {
	deluge::project::MidiSettings store = load_folder(argv[0], io);
	if (std::string_view{argv[1]} != "-") {
		const std::optional<std::string> text = read_file(argv[1]);
		const auto slots = text ? read_slots(*text, io) : std::nullopt;
		if (!slots) {
			std::fprintf(io.err, "cannot read the slots %s\n", argv[1]);
			return kUsage;
		}
		if (!store.follow.flash_imported) {
			deluge::project::import_flash(store, *slots, std::nullopt);
		}
	}
	deluge::midi::settings::store() = std::move(store);
	deluge::midi::settings::apply();
	if (!write_file(argv[2], deluge::serialization::write_json(deluge::scenarios::midi_settings::snapshot()))) {
		std::fprintf(io.err, "cannot write %s\n", argv[2]);
		return kUsage;
	}
	return 0;
}

int midi_settings_reference_main(int argc, char** argv, Io io) {
	const std::string_view mode = argc > 1 ? argv[1] : "";
	if (mode == "reference" && argc == 3) {
		return reference_main(argv[2], io);
	}
	if (mode == "roundtrip" && argc == 5) {
		return roundtrip_main(argv + 2, io);
	}
	std::fprintf(io.err, "usage: %s reference <out.json> | roundtrip <SETTINGS/MIDI dir> <slots.json|-> <out.json>\n",
	             argv[0]);
	return kUsage;
}

} // namespace

DELUGE_DRIVER_SCENARIO(midi_settings_reference, midi_settings_reference_main)
