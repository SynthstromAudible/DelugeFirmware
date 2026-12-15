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
//       the factory follow map, each follow-file tag's params and the settings documents' schema revisions
//   midi_settings_reference devices <source.XML> <out.XML>
//       <source.XML> read by the device manager and written back by it: a fixture in the firmware's own form
//   midi_settings_reference expected <devices.XML|-> <follow.XML|-> <slots.json|-> <out.json>
//       the files loaded as next's readers load them, the command slots set as flash sets them, and what the app
//       then does (midi_settings_snapshot.h)
//
// Exit: 0 = written; 255 = usage or IO.

#include "arp/params.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "model/project_bridge/midi_command.h"
#include "modulation/params/param.h"
#include "project/midi_command_codec.h"
#include "project/midi_settings_codec.h"
#include "scenarios/drivers/driver.h"
#include "scenarios/drivers/midi_settings_snapshot.h"
#include "serialization/parse_json.h"
#include "serialization/value.h"
#include "serialization/write_json.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace MIDIDeviceManager {
// The device manager's reader and writer of a whole MIDIDevices.XML, file-scope in midi_device_manager.cpp.
void parseDevicesBytes(void* ctx, char* bytes, uint32_t len);
void serialiseDevices(Serializer& writer);
} // namespace MIDIDeviceManager

namespace {

using deluge::scenarios::driver::Io;
using deluge::serialization::ScalarKind;
using deluge::serialization::Value;

constexpr int kUsage = 255;
constexpr uint32_t kCapacity = 64U * 1024;

/// @p path's bytes; none when it cannot be read.
std::optional<std::string> read_file(const char* path) {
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

/// Every name the follow file's reader matches against, in the reader's order: patched, unpatched sound, arp,
/// unpatched global.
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
	for (const deluge::arp::Param& row : deluge::arp::kParams) {
		add(std::string{row.info.file_name}.c_str());
	}
	for (uint8_t id = 0; id < deluge::modulation::params::UNPATCHED_GLOBAL_MAX_NUM; id++) {
		add(deluge::modulation::params::paramNameForFile(deluge::modulation::params::Kind::UnpatchedGlobal,
		                                                 deluge::modulation::params::UNPATCHED_START + id, true));
	}
	return tags;
}

/// A follow file's bytes handed to MIDI follow's reader, as the card's would be.
void read_follow(std::string text) {
	MidiFollow::parseDefaultsBytes(&midiFollow, text.data(), static_cast<uint32_t>(text.size()));
}

/// A CC no factory param follows in either table.
std::optional<uint8_t> free_cc() {
	for (uint8_t cc = 0; cc < 120; cc++) {
		if (!midiFollow.ccToSoundTarget[cc] && !midiFollow.ccToGlobalTarget[cc]) {
			return cc;
		}
	}
	return std::nullopt;
}

/// Each tag's params: what the reader maps a tag to, on a CC that held nothing.
Value params_json() {
	Value params = Value::makeMap();
	midiFollow.resetToDefaults();
	const std::optional<uint8_t> cc = free_cc();
	if (!cc) {
		return params;
	}
	for (const std::string& tag : follow_tags()) {
		midiFollow.resetToDefaults();
		read_follow("<defaults><cc_mappings><" + tag + ">" + std::to_string(*cc) + "</" + tag
		            + "></cc_mappings></defaults>");
		Value both = Value::makeMap();
		const auto& sound = midiFollow.ccToSoundTarget[*cc];
		const auto& global = midiFollow.ccToGlobalTarget[*cc];
		both.set("sound", sound
		                      ? deluge::scenarios::midi_settings::param_json(*sound, deluge::project::ParamScope::Sound)
		                      : Value::makeScalar("null", ScalarKind::LITERAL));
		both.set("global",
		         global ? deluge::scenarios::midi_settings::param_json(*global, deluge::project::ParamScope::Global)
		                : Value::makeScalar("null", ScalarKind::LITERAL));
		if (sound || global) {
			params.set(tag, std::move(both));
		}
	}
	midiFollow.resetToDefaults();
	return params;
}

/// The header a settings document of @p kind is written with.
Value header_of(const Value& document) {
	const Value* header = document.find("deluge");
	return header != nullptr ? *header : Value::makeMap();
}

Value reference_json() {
	Value reference = Value::makeMap();
	Value schema = Value::makeMap();
	schema.set("midiDevice", header_of(deluge::project::encode_midi_device({}, "reference")));
	schema.set("midiMappings", header_of(deluge::project::encode_midi_mappings({}, "reference")));
	schema.set("midiFollow", header_of(deluge::project::encode_midi_follow({}, "reference")));
	reference.set("schema", std::move(schema));
	const Value factory = deluge::project::encode_midi_mappings(factoryFollowMappings(), "reference");
	const Value* body = factory.find("midiMappings");
	const Value* bindings = body != nullptr ? body->find("bindings") : nullptr;
	reference.set("factory", bindings != nullptr ? *bindings : Value::makeArray());
	reference.set("params", params_json());
	return reference;
}

/// The command slots a slots file sets: `[{"slot", "channelOrZone", "noteOrCc", "device"?, "anyPort"?}…]`.
bool set_slots(const std::string& text, Io io) {
	const std::optional<Value> slots = deluge::serialization::parseJson(text);
	if (!slots || !slots->isArray()) {
		std::fprintf(io.err, "slots: not a JSON array\n");
		return false;
	}
	for (const Value& slot : slots->items()) {
		const auto number = [&](std::string_view key) {
			const Value* v = slot.find(key);
			return v != nullptr && v->isScalar() ? std::strtoll(v->str().c_str(), nullptr, 10) : 0LL;
		};
		const int64_t index = number("slot");
		if (index < 0 || index >= static_cast<int64_t>(std::size(midiEngine.globalMIDICommands))) {
			std::fprintf(io.err, "slots: slot %lld out of range\n", static_cast<long long>(index));
			return false;
		}
		LearnedMIDI& learned = midiEngine.globalMIDICommands[index];
		learned.clear();
		learned.channelOrZone = static_cast<uint8_t>(number("channelOrZone"));
		learned.noteOrCC = static_cast<uint8_t>(number("noteOrCc"));
		learned.any_port = number("anyPort") != 0;
		if (const Value* device = slot.find("device"); device != nullptr) {
			const std::optional<deluge::project::MidiDeviceRef> ref = deluge::project::decode_device(*device);
			learned.cable = ref ? deluge::bridge::cable_for(*ref) : nullptr;
		}
	}
	return true;
}

int reference_main(const char* out, Io io) {
	if (!write_file(out, deluge::serialization::write_json(reference_json()))) {
		std::fprintf(io.err, "cannot write %s\n", out);
		return kUsage;
	}
	return 0;
}

int devices_main(const char* source, const char* out, Io io) {
	std::optional<std::string> text = read_file(source);
	if (!text) {
		std::fprintf(io.err, "cannot read %s\n", source);
		return kUsage;
	}
	MIDIDeviceManager::parseDevicesBytes(nullptr, text->data(), static_cast<uint32_t>(text->size()));
	deluge::scenarios::driver::beginCapture(smSerializer);
	std::vector<char> buf(kCapacity);
	long n = -1;
	{
		ActiveWriterScope scope(smSerializer);
		smSerializer.reset();
		smSerializer.write(StorageManager::kXmlDocumentHead);
		MIDIDeviceManager::serialiseDevices(smSerializer);
		n = deluge::scenarios::driver::endCapture(smSerializer, buf.data(), kCapacity);
	}
	if (n < 0 || !write_file(out, std::string_view{buf.data(), static_cast<size_t>(n)})) {
		std::fprintf(io.err, "cannot write %s\n", out);
		return kUsage;
	}
	return 0;
}

int expected_main(char** argv, Io io) {
	const auto given = [](const char* arg) { return std::string_view{arg} != "-"; };
	if (given(argv[0])) {
		std::optional<std::string> text = read_file(argv[0]);
		if (!text) {
			std::fprintf(io.err, "cannot read %s\n", argv[0]);
			return kUsage;
		}
		MIDIDeviceManager::parseDevicesBytes(nullptr, text->data(), static_cast<uint32_t>(text->size()));
	}
	if (given(argv[1])) {
		std::optional<std::string> text = read_file(argv[1]);
		if (!text) {
			std::fprintf(io.err, "cannot read %s\n", argv[1]);
			return kUsage;
		}
		midiFollow.resetToDefaults();
		read_follow(std::move(*text));
	}
	if (given(argv[2])) {
		const std::optional<std::string> text = read_file(argv[2]);
		if (!text || !set_slots(*text, io)) {
			return kUsage;
		}
	}
	if (!write_file(argv[3], deluge::serialization::write_json(deluge::scenarios::midi_settings::snapshot()))) {
		std::fprintf(io.err, "cannot write %s\n", argv[3]);
		return kUsage;
	}
	return 0;
}

int midi_settings_reference_main(int argc, char** argv, Io io) {
	const std::string_view mode = argc > 1 ? argv[1] : "";
	if (mode == "reference" && argc == 3) {
		return reference_main(argv[2], io);
	}
	if (mode == "devices" && argc == 4) {
		return devices_main(argv[2], argv[3], io);
	}
	if (mode == "expected" && argc == 6) {
		return expected_main(argv + 2, io);
	}
	std::fprintf(io.err,
	             "usage: %s reference <out.json> | devices <source.XML> <out.XML> | "
	             "expected <devices.XML|-> <follow.XML|-> <slots.json|-> <out.json>\n",
	             argv[0]);
	return kUsage;
}

} // namespace

DELUGE_DRIVER_SCENARIO(midi_settings_reference, midi_settings_reference_main)
