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

/// @file
/// @brief The app on the MIDI settings store, on an empty card: a learn lands in a map and fires, survives a save and a
///        reload, the flash import runs once, a re-read replaces the store, a reset stays reset across a reboot.

#include "control/midi_dispatch.h"
#include "libdeluge/file_io.h"
#include "midi/protocol/expression_config.h"
#include "project/device_settings.h"
#include "project/midi_settings.h"

#include "gui/ui/shell_host/learn_sink.h"
#include "io/file.hpp"
#include "io/midi/device_registry.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_bindings.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_settings_app.h"
#include "io/midi/midi_settings_files.h"
#include "libdeluge/flash.h"
#include "model/project_bridge/midi_command.h"
#include "project/midi_settings_codec.h"
#include "project/midi_settings_store.h"
#include "serialization/parse_json.h"
#include "serialization/write_json.h"
#include "support/midi_settings_held.h"
#include "support/printers/midi_settings_printer.h"
#include "support/spec_device.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/scenes/bind/ports/midi_devices.h"

#include "cppspec.hpp"
#include "midi/device_id.h"
#include "project/device_settings.h"
#include "serialization/schema/extras.h"
#include "support/spec_main.h"
#include "ui/scenes/bind/ports/learn_sink.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include <cstdint>
#include <expected>

namespace settings = deluge::midi::settings;
using deluge::ui::scenes::bind::LearnedBinding;
using namespace deluge::project;

namespace {

/// An empty card, an empty store projected, no command learned in the engine, inputs not told apart.
void fresh() {
	deluge::test::midi_settings::clear_card();
	settings::store() = MidiSettings{};
	settings::store().follow.flash_imported = true;
	settings::apply();
	MIDIDeviceManager::differentiatingInputsByDevice = false;
}

/// A reboot: the engine's command slots as flash left them, then the card read.
void reload() {
	(void)settings::load(nullptr);
}

std::optional<std::string> read_file(std::string_view path) {
	auto file = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (!file.has_value()) {
		return std::nullopt;
	}
	std::string text(file->size().value_or(0), '\0');
	(void)file->read(std::as_writable_bytes(std::span{text}));
	(void)file->close();
	return text;
}

std::optional<MidiFollowSettings> follow_on_card() {
	const std::optional<std::string> text = read_file(settings::kFollowPath);
	if (!text.has_value()) {
		return std::nullopt;
	}
	const auto root = deluge::serialization::parse_json(*text);
	if (!root.has_value()) {
		return std::nullopt;
	}
	auto loaded = decode_midi_follow(*root);
	return loaded.has_value() ? std::optional{loaded->value} : std::nullopt;
}

bool fires(GlobalCommand command, const deluge::midi::Device& from, uint8_t channel, int32_t note) {
	midiBindings().refresh();
	return midiBindings().commandAnswers(
	    command, from,
	    deluge::control::Control{
	        .kind = deluge::control::ControlKind::Note, .channel = channel, .zone = {}, .number = note});
}

MidiBinding note_command(GlobalCommand c, uint8_t channel, uint8_t number) {
	return MidiBinding{
	    .control = MidiControl{.type = MidiControlType::Note, .channel = channel, .number = number, .extras = {}},
	    .target = CommandBindingTarget{.command = c},
	    .extras = {}};
}

std::vector<MidiBinding> bindings_of(std::string_view name) {
	const auto& library = settings::store().library;
	const auto found = std::ranges::find(library, name, &MappingsFile::name);
	return found != library.end() ? found->mappings.bindings : std::vector<MidiBinding>{};
}

/// @p text over @p path, the folders made first.
void write_file(std::string_view path, std::string_view text) {
	for (std::string_view dir : {"SETTINGS", "SETTINGS/MIDI", "SETTINGS/MIDI/Devices", "SETTINGS/MIDI/Mappings"}) {
		(void)deluge::io::mkdir(dir);
	}
	auto file = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE);
	if (file.has_value()) {
		(void)file->write(std::as_bytes(std::span{text}));
		(void)file->close();
	}
}

/// A mappings file holding @p bindings, as the firmware writes it.
std::string map_text(std::vector<MidiBinding> bindings) {
	return deluge::serialization::write_json(
	    encode_midi_mappings(MidiMappings{.bindings = std::move(bindings), .extras = {}}, "spec"));
}

/// The bindings of the mappings file at @p path on the card; none when it is not there or does not parse.
std::vector<MidiBinding> bindings_on_card(std::string_view path) {
	const std::optional<std::string> text = read_file(path);
	const auto root = deluge::serialization::parse_json(text.value_or(""));
	if (!root.has_value()) {
		return {};
	}
	auto loaded = decode_midi_mappings(*root);
	return loaded.has_value() ? loaded->value.bindings : std::vector<MidiBinding>{};
}

constexpr std::string_view kBroken = "{ \"mappings\": [ \"Learned\", ";

LearnedMIDI& slot(GlobalCommand c) {
	return midiEngine.globalMIDICommands[std::to_underlying(c)];
}

} // namespace

// clang-format off
describe midi_settings_app("the app on the MIDI settings store", ${
	before_each([] { fresh(); });

	it("a learn lands in Learned, fires, and survives a save and a reload", _ {
		deluge::gui::shell_host::learn_sink().learn_global(
		    GlobalCommand::PLAY, LearnedBinding{.device = std::nullopt, .channel_or_zone = 0, .note_or_cc = 60});
		expect(settings::store().follow.mappings).to_equal(std::vector<std::string>{"Learned"});
		expect(bindings_of("Learned")).to_equal(std::vector{note_command(GlobalCommand::PLAY, 0, 60)});
		expect(fires(GlobalCommand::PLAY, MIDIDeviceManager::dinMIDIPorts, 0, 60)).to_equal(true);
		expect(settings::unsaved()).to_equal(true, "saved at the next save point");
		settings::save();
		reload();
		expect(bindings_of("Learned")).to_equal(std::vector{note_command(GlobalCommand::PLAY, 0, 60)});
		expect(fires(GlobalCommand::PLAY, MIDIDeviceManager::dinMIDIPorts, 0, 60)).to_equal(true);
	});

	it("with inputs not told apart, a command learned from one device fires from another", _ {
		MIDIDeviceManager::differentiatingInputsByDevice = true;
		deluge::gui::shell_host::learn_sink().learn_global(
		    GlobalCommand::RECORD,
		    LearnedBinding{.device = deluge::midi::id_of(MIDIDeviceManager::dinMIDIPorts), .channel_or_zone = 1, .note_or_cc = 62});
		expect(bindings_of("Learned DIN")).to_equal(std::vector{note_command(GlobalCommand::RECORD, 1, 62)});
		expect(fires(GlobalCommand::RECORD, MIDIDeviceManager::upstreamUSBMIDICable1, 1, 62)).to_equal(false, "told apart");
		expect(fires(GlobalCommand::RECORD, MIDIDeviceManager::dinMIDIPorts, 1, 62)).to_equal(true);
		MIDIDeviceManager::differentiatingInputsByDevice = false;
		expect(fires(GlobalCommand::RECORD, MIDIDeviceManager::upstreamUSBMIDICable1, 1, 62)).to_equal(true);
	});

	it("the flash import puts device-less slots in Commands and a device's in its stack, once", _ {
		settings::store() = MidiSettings{}; // a card the new firmware never wrote
		slot(GlobalCommand::PLAY).cable = &MIDIDeviceManager::dinMIDIPorts;
		slot(GlobalCommand::PLAY).channelOrZone = 0;
		slot(GlobalCommand::PLAY).noteOrCC = 61;
		slot(GlobalCommand::RECORD).cable = nullptr;
		slot(GlobalCommand::RECORD).channelOrZone = 0;
		slot(GlobalCommand::RECORD).noteOrCC = 62;
		reload();
		expect(bindings_of("Commands")).to_equal(std::vector{note_command(GlobalCommand::RECORD, 0, 62)});
		expect(bindings_of("Learned DIN")).to_equal(std::vector{note_command(GlobalCommand::PLAY, 0, 61)});
		expect(fires(GlobalCommand::PLAY, MIDIDeviceManager::dinMIDIPorts, 0, 61)).to_equal(true);
		expect(fires(GlobalCommand::RECORD, MIDIDeviceManager::dinMIDIPorts, 0, 62)).to_equal(true);
		const std::optional<MidiFollowSettings> follow = follow_on_card();
		expect(follow.has_value()).to_equal(true);
		expect(follow.value_or(MidiFollowSettings{}).flash_imported).to_equal(true);
		reload();
		expect(bindings_of("Commands")).to_equal(std::vector{note_command(GlobalCommand::RECORD, 0, 62)}, "not imported twice");
	});

	it("a learn from a device does not write flash: the learn's end and the menu's close do", _ {
		std::array<uint8_t, 256> before{};
		deluge_flash_read(0, before.data(), before.size());
		// Inputs not told apart: the store binds the command with no device, so the slot the learn wrote changes.
		deluge::test::midi_settings::learn_command(GlobalCommand::PLAY, &MIDIDeviceManager::dinMIDIPorts, 0, 60, false);
		std::array<uint8_t, 256> after{};
		deluge_flash_read(0, after.data(), after.size());
		expect(after).to_equal(before);
		deluge::midi::Device* const none = nullptr;
		expect(slot(GlobalCommand::PLAY).cable).to_equal(none, "the slot follows the store");
	});

	it("an unreadable Follow.json is not written by the flash import, nor a map it named", _ {
		write_file(settings::kFollowPath, kBroken);
		const std::string commands = map_text({note_command(GlobalCommand::PLAY, 0, 61)});
		write_file("SETTINGS/MIDI/Mappings/Commands.json", commands);
		settings::store() = MidiSettings{};
		slot(GlobalCommand::RECORD).cable = nullptr; // flash holds a learned slot, never imported
		slot(GlobalCommand::RECORD).channelOrZone = 0;
		slot(GlobalCommand::RECORD).noteOrCC = 62;
		reload();
		expect(read_file(settings::kFollowPath)).to_equal(std::optional{std::string{kBroken}});
		expect(read_file("SETTINGS/MIDI/Mappings/Commands.json")).to_equal(std::optional{commands});
		slot(GlobalCommand::RECORD).channelOrZone = 255;
		slot(GlobalCommand::RECORD).noteOrCC = 255;
	});

	it("a learn into a map the card holds but the store never read keeps the card's bindings", _ {
		write_file(settings::kFollowPath, kBroken);
		write_file("SETTINGS/MIDI/Mappings/Learned.json", map_text({note_command(GlobalCommand::PLAY, 0, 60)}));
		reload();
		deluge::gui::shell_host::learn_sink().learn_global(
		    GlobalCommand::RECORD, LearnedBinding{.device = std::nullopt, .channel_or_zone = 0, .note_or_cc = 62});
		settings::save();
		const std::vector both{note_command(GlobalCommand::PLAY, 0, 60), note_command(GlobalCommand::RECORD, 0, 62)};
		expect(bindings_on_card("SETTINGS/MIDI/Mappings/Learned.json")).to_equal(both);
		expect(bindings_of("Learned")).to_equal(both, "the store holds what the card does");
		expect(fires(GlobalCommand::PLAY, MIDIDeviceManager::dinMIDIPorts, 0, 60)).to_equal(true);
	});

	it("a slot imported from the MPE port leaves the port's zones as the factory set them", _ {
		const deluge::midi::Device& mpe = MIDIDeviceManager::upstreamUSBMIDICable2;
		const uint8_t lower = mpe.expression_config().zones(deluge::midi::Direction::In).lower_last_member();
		const uint8_t upper = mpe.expression_config().zones(deluge::midi::Direction::In).upper_last_member();
		settings::store() = MidiSettings{};
		slot(GlobalCommand::PLAY).cable = &MIDIDeviceManager::upstreamUSBMIDICable2;
		slot(GlobalCommand::PLAY).any_port = false;
		slot(GlobalCommand::PLAY).channelOrZone = 0;
		slot(GlobalCommand::PLAY).noteOrCC = 61;
		reload();
		expect(bindings_of("Learned USB MPE")).to_equal(std::vector{note_command(GlobalCommand::PLAY, 0, 61)});
		expect(mpe.expression_config().zones(deluge::midi::Direction::In).lower_last_member()).to_equal(lower);
		expect(mpe.expression_config().zones(deluge::midi::Direction::In).upper_last_member()).to_equal(upper);
		slot(GlobalCommand::PLAY).cable = nullptr;
	});

	it("a slot imported from a device on any port leaves each port's settings alone", _ {
		deluge::ui::test::SpecDevice sq{"SQ-1", 0x1c75, 0x0288};
		sq.own_endpoint.set_multi_port(); // a port of its own, so its settings are not the any-port binding's
		const deluge::ui::test::PluggedIn plugged{sq};
		const bool held = !sq.settings().send_clock;
		sq.settings().send_clock = held;
		settings::store() = MidiSettings{};
		settings::save(); // the card holds the port's settings and a Follow.json not yet imported
		slot(GlobalCommand::PLAY).cable = &sq;
		slot(GlobalCommand::PLAY).any_port = true;
		slot(GlobalCommand::PLAY).channelOrZone = 0;
		slot(GlobalCommand::PLAY).noteOrCC = 61;
		reload();
		expect(sq.settings().send_clock).to_equal(held);
		slot(GlobalCommand::PLAY).cable = nullptr;
		slot(GlobalCommand::PLAY).any_port = false;
	});

	it("a re-read replaces the store", _ {
		deluge::gui::shell_host::learn_sink().learn_global(
		    GlobalCommand::PLAY, LearnedBinding{.device = std::nullopt, .channel_or_zone = 0, .note_or_cc = 60});
		settings::save();
		learn_command(settings::store(), GlobalCommand::UNDO,
		              MidiControl{.type = MidiControlType::Note, .channel = 0, .number = 70, .extras = {}}, std::nullopt, false);
		settings::apply(); // held, never saved
		reload();
		expect(bindings_of("Learned")).to_equal(std::vector{note_command(GlobalCommand::PLAY, 0, 60)});
		expect(fires(GlobalCommand::UNDO, MIDIDeviceManager::dinMIDIPorts, 0, 70)).to_equal(false);
	});

	it("a reset survives a reboot", _ {
		deluge::gui::shell_host::learn_sink().learn_global(
		    GlobalCommand::PLAY, LearnedBinding{.device = std::nullopt, .channel_or_zone = 0, .note_or_cc = 60});
		settings::save();
		settings::unlearn_all_commands();
		// The reboot finds the old slot in flash, as if the flash write had not landed.
		slot(GlobalCommand::PLAY).channelOrZone = 0;
		slot(GlobalCommand::PLAY).noteOrCC = 60;
		reload();
		expect(bindings_of("Learned")).to_equal(std::vector<MidiBinding>{});
		expect(fires(GlobalCommand::PLAY, MIDIDeviceManager::dinMIDIPorts, 0, 60)).to_equal(false);
		expect(slot(GlobalCommand::PLAY).channelOrZone).to_equal(uint8_t{255}, "the engine's copy follows the store");
	});

	it("the factory reset empties SETTINGS/MIDI and leaves the import done", _ {
		deluge::gui::shell_host::learn_sink().learn_global(
		    GlobalCommand::PLAY, LearnedBinding{.device = std::nullopt, .channel_or_zone = 0, .note_or_cc = 60});
		settings::save();
		settings::factory_reset();
		expect(read_file("SETTINGS/MIDI/Mappings/Learned.json")).to_equal(std::optional<std::string>{});
		const std::optional<MidiFollowSettings> follow = follow_on_card();
		expect(follow.value_or(MidiFollowSettings{}).flash_imported).to_equal(true);
		expect(follow.value_or(MidiFollowSettings{}).mappings).to_equal(std::vector<std::string>{});
	});
});
// clang-format on

DELUGE_SPEC(midi_settings_app_spec, midi_settings_app)
