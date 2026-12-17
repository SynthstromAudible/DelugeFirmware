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

#include "io/midi/midi_settings_app.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_files.h"
#include "midi/device.h"
#include "midi/device_settings.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/mpe_zones.h"
#include "model/project_bridge/midi_command.h"
#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_projection.h"
#include "project/midi_settings_store.h"
#include "storage/byte_channel.h"
#include "storage/flash_storage.h"
#include "util/notify.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <variant>

namespace deluge::midi::settings {

namespace {

namespace bytes = deluge::storage::bytes;
using project::MidiDeviceRef;

project::MidiSettings g_store;
uint32_t g_generation = 0;

/// A save asked for while a load or save ran.
bool g_save_pending = false;
/// A load asked for while a load or save ran: a card reinserted.
bool g_load_pending = false;
/// The factory reset's emptying of `SETTINGS/MIDI/`, asked for while a load or save ran.
bool g_clear_pending = false;
/// The import ran with the c1.1/c1.2 follow settings in flash: once the save lands, flash is stamped.
bool g_stamp_after_save = false;
/// What load()'s caller hears.
bytes::DoneFn g_load_done = nullptr;

/// The commands play from no factory map: only MIDI follow has one.
const project::MidiMappings kNoFactory{};

/// Every device the engine holds, built-in and hosted.
template <typename F>
void for_each_device(F&& f) {
	f(MIDIDeviceManager::dinMIDIPorts);
	f(MIDIDeviceManager::upstreamUSBMIDICable1);
	f(MIDIDeviceManager::upstreamUSBMIDICable2);
	f(MIDIDeviceManager::upstreamUSBMIDICable3);
	MIDIDeviceManager::forEachHostedDevice([&](Device& device) { f(device); });
}

[[nodiscard]] std::optional<MidiDeviceRef> device_of(Device* cable, bool any_port) {
	return cable != nullptr ? bridge::reference_of(*cable, any_port) : std::nullopt;
}

void point_at(LearnedMIDI& slot, const std::optional<MidiDeviceRef>& device) {
	slot.cable = device.has_value() ? bridge::cable_for(*device) : nullptr;
	slot.any_port = device.has_value() && project::any_port_of(*device);
}

[[nodiscard]] project::MidiZoneCounts counts_of(const MpeZones& zones) {
	return project::MidiZoneCounts{.lower_members = zones.members(Zone::Lower),
	                               .upper_members = zones.members(Zone::Upper)};
}

[[nodiscard]] MpeZones zones_of(const project::MidiZoneCounts& counts) {
	return MpeZones::with_last_members(counts.lower_members,
	                                   static_cast<uint8_t>(MpeZones::kUpperOff - counts.upper_members));
}

[[nodiscard]] project::MidiConnection connection_of(const DeviceSettings& s) {
	return project::MidiConnection{.send_clock = s.send_clock,
	                               .receive_clock = s.receive_clock,
	                               .thru = s.thru,
	                               .relative = s.relative,
	                               .velocity_to_level = s.velocity_to_level};
}

/// @p device's settings as the engine holds them.
[[nodiscard]] project::MidiDeviceSettings engine_settings(Device& device, const MidiDeviceRef& ref) {
	project::MidiDeviceSettings now{.device = ref};
	now.connection = connection_of(device.settings());
	now.zones.in = counts_of(device.expression_config().zones(Direction::In));
	now.zones.out = counts_of(device.expression_config().zones(Direction::Out));
	return now;
}

/// Sets @p device's connection and zones, its live groups' too (as a menu edit does); an output zone that changes is
/// announced to the device, as reading its settings always has.
void set_engine_device(Device& device, const project::MidiDeviceSettings& settings) {
	const project::MidiConnection& c = settings.connection;
	device.settings() = DeviceSettings{.send_clock = c.send_clock,
	                                   .receive_clock = c.receive_clock,
	                                   .relative = c.relative,
	                                   .thru = c.thru,
	                                   .velocity_to_level = c.velocity_to_level};
	const MpeZones in = zones_of(settings.zones.in);
	const MpeZones before = device.expression_config().zones(Direction::Out);
	const MpeZones after = zones_of(settings.zones.out);
	// Only a direction whose zones change: an apply that moves none (Reset MIDI Follow, Unlearn All) leaves each
	// plugged-in unit's own zones, as a twin's MCM set them, where they are
	if (in != device.expression_config().zones(Direction::In)) {
		MIDIDeviceManager::setPortZones(device, Direction::In, in.lower_last_member(), in.upper_last_member());
	}
	if (after != before) {
		MIDIDeviceManager::setPortZones(device, Direction::Out, after.lower_last_member(), after.upper_last_member());
	}
	if (after.lower_last_member() != before.lower_last_member()) {
		midiEngine.send_rpn(device, 0, 6, after.lower_last_member());
	}
	if (after.upper_last_member() != before.upper_last_member()) {
		midiEngine.send_rpn(device, 15, 6, after.members(Zone::Upper));
	}
}

/// Projects the commands onto the engine's slots. @p write_flash: whether a change is written to flash, which caches
/// them; a learn leaves it to the learn's end and the settings menu's close, which write flash outside the audio
/// routine.
void apply_commands(bool write_flash) {
	const std::array<project::CommandSlot, project::kGlobalCommandCount> slots =
	    project::command_slots(g_store, kNoFactory);
	bool changed = false;
	for (size_t c = 0; c < slots.size(); ++c) {
		const project::LegacySlot legacy = project::legacy_slot(slots[c]);
		LearnedMIDI& slot = midiEngine.globalMIDICommands[c];
		const LearnedMIDI before = slot;
		slot.channelOrZone = legacy.channel_or_zone;
		slot.noteOrCC = legacy.note_or_cc;
		point_at(slot, legacy.device);
		changed = changed || slot.channelOrZone != before.channelOrZone || slot.noteOrCC != before.noteOrCC
		          || slot.cable != before.cable || slot.any_port != before.any_port;
	}
	if (changed && write_flash) {
		FlashStorage::writeSettings();
	}
}

void apply_follow() {
	// Replayed binding by binding, so the param-to-CC maps MIDI follow's feedback reads agree with the CC tables
	const project::FollowCcs ccs = project::follow_ccs(g_store, factoryFollowMappings());
	midiFollow.clearMappings();
	for (const project::FollowCc& binding : ccs.written) {
		if (binding.scope == project::ParamScope::Sound) {
			midiFollow.mapSound(binding.cc, binding.param);
		}
		else {
			midiFollow.mapGlobal(binding.cc, binding.param);
		}
	}
	const project::MidiFollowSettings& follow = g_store.follow;
	for (size_t i = 0; i < follow.channels.size(); ++i) {
		LearnedMIDI& slot = midiEngine.midiFollowChannelType[i];
		const std::optional<project::FollowChannel>& channel = follow.channels[i];
		if (!channel.has_value()) {
			slot.clear();
			continue;
		}
		slot.channelOrZone = channel->channel_or_zone;
		point_at(slot, channel->device);
	}
	midiEngine.midiFollowKitRootNote = static_cast<uint8_t>(follow.kit_root_note);
	midiEngine.midiFollowDisplayParam = follow.display_param_popup;
	midiEngine.midiFollowFeedbackChannelType = static_cast<MIDIFollowFeedbackChannelType>(follow.feedback.channel);
	midiEngine.midiFollowFeedbackAutomation = static_cast<MIDIFollowFeedbackAutomationMode>(follow.feedback.automation);
	midiEngine.midiFollowFeedbackFilter = follow.feedback.filter;
}

void apply_devices() {
	for (const project::DeviceFile& file : g_store.devices) {
		// Only to the cable the file names: a multi-port device's any-port file (a command learned from any of its
		// ports) holds a stack, not one port's settings
		Device* device = bridge::cable_for(file.settings.device);
		if (device != nullptr && bridge::reference_of(*device, false) == file.settings.device) {
			set_engine_device(*device, file.settings);
		}
	}
	// A device with no file holds its factory settings: a store re-read from another card leaves nothing behind.
	for_each_device([](Device& device) {
		const std::optional<MidiDeviceRef> ref = bridge::reference_of(device, false);
		if (!ref.has_value()) {
			return;
		}
		const bool has_file = std::ranges::any_of(
		    g_store.devices, [&](const project::DeviceFile& file) { return file.settings.device == *ref; });
		if (!has_file && engine_settings(device, *ref) != factory_device(*ref)) {
			set_engine_device(device, factory_device(*ref));
		}
	});
	MIDIDeviceManager::recountSmallestMPEZones();
}

[[nodiscard]] project::MidiFollowSettings engine_follow() {
	project::MidiFollowSettings flat;
	for (size_t i = 0; i < flat.channels.size(); ++i) {
		const LearnedMIDI& slot = midiEngine.midiFollowChannelType[i];
		if (slot.channelOrZone == MIDI_CHANNEL_NONE) {
			continue;
		}
		flat.channels[i] = project::FollowChannel{.channel_or_zone = slot.channelOrZone,
		                                          .device = device_of(slot.cable, slot.any_port)};
	}
	flat.kit_root_note = midiEngine.midiFollowKitRootNote;
	flat.display_param_popup = midiEngine.midiFollowDisplayParam;
	flat.feedback.channel = static_cast<project::FollowFeedbackChannel>(midiEngine.midiFollowFeedbackChannelType);
	flat.feedback.automation = static_cast<project::FollowFeedbackAutomation>(midiEngine.midiFollowFeedbackAutomation);
	flat.feedback.filter = midiEngine.midiFollowFeedbackFilter;
	return flat;
}

/// The old flash settings as the import reads them: the slots flash filled the engine's with at boot, and the c1.1/c1.2
/// follow settings when flash still held them.
/// Gives each device file the store made past the first @p had its device's factory settings: the store makes a file
/// for a device it learns a command from with none of the device's settings, and applying it would set the device's
/// connection and zones to nothing.
void start_at_factory(size_t had) {
	for (project::DeviceFile& file : std::span{g_store.devices}.subspan(had)) {
		const project::MidiDeviceSettings factory = factory_device(file.settings.device);
		file.settings.connection = factory.connection;
		file.settings.zones = factory.zones;
	}
}

void import_from_flash() {
	std::array<project::LegacySlot, project::kGlobalCommandCount> slots{};
	for (size_t c = 0; c < slots.size(); ++c) {
		const LearnedMIDI& slot = midiEngine.globalMIDICommands[c];
		slots[c] = project::LegacySlot{.channel_or_zone = slot.channelOrZone,
		                               .note_or_cc = slot.noteOrCC,
		                               .device = device_of(slot.cable, slot.any_port)};
	}
	const bool legacy_follow = FlashStorage::areLegacyMidiFollowSettingsPending();
	const size_t had = g_store.devices.size();
	project::import_flash(
	    g_store, slots, legacy_follow ? std::optional{engine_follow()} : std::optional<project::MidiFollowSettings>{});
	g_stamp_after_save = legacy_follow;
	start_at_factory(had);
}

void cleared(bool ok, void* ctx);
void load_done(bool ok, void* ctx);

/// Runs what waited for the load or save that just ended.
void run_pending() {
	if (g_clear_pending) {
		g_clear_pending = !begin_clear(&cleared, nullptr);
		return;
	}
	if (g_load_pending) {
		// The card's files replace the store: a save waiting would write another card's settings onto this one.
		g_load_pending = false;
		g_save_pending = false;
		(void)begin_load(g_store, &load_done, nullptr);
		return;
	}
	if (g_save_pending) {
		g_save_pending = false;
		save();
	}
}

void save_done(bool ok, void* /*ctx*/) {
	if (took_from_card()) {
		apply(); // a map took the card's bindings under the store's: they play from now on
	}
	if (ok && g_stamp_after_save) {
		// `Follow.json` holds the imported follow settings and the import flag: flash may forget them now.
		g_stamp_after_save = false;
		FlashStorage::clearLegacyMidiFollowSettingsPending();
		FlashStorage::writeSettings();
	}
	run_pending();
}

/// Tells each hosted device's specific handler its settings were written, as saving the device table always has.
void tell_hosted_devices() {
	MIDIDeviceManager::forEachHostedDevice([](Device& device) {
		callSpecificDeviceHook(device, SpecificDeviceHook::HOOK_ON_WRITE_HOSTED_DEVICE_TO_FILE);
	});
}

[[nodiscard]] bool anything_dirty() {
	return g_store.follow_dirty
	       || std::ranges::any_of(g_store.devices, [](const project::DeviceFile& f) { return f.dirty; })
	       || std::ranges::any_of(g_store.library, [](const project::MappingsFile& f) { return f.dirty; });
}

void write_store() {
	if (!begin_save(g_store, &factory_device, &save_done, nullptr)) {
		g_save_pending = true;
	}
}

void load_done(bool ok, void* /*ctx*/) {
	if (g_load_pending) {
		// Read from a card since swapped: nothing it read is projected or imported. Its caller hears the re-read's end.
		run_pending();
		return;
	}
	// An unreadable Follow.json holds the import flag the store cannot see: importing would write over it, and the
	// slots flash still holds are imported once it reads again.
	if (!g_store.follow.flash_imported && g_store.follow_state != project::FileState::Unreadable) {
		import_from_flash();
	}
	apply();
	tell_hosted_devices();
	if (anything_dirty()) {
		write_store();
	}
	if (bytes::DoneFn done = std::exchange(g_load_done, nullptr); done != nullptr) {
		done(nullptr, ok ? bytes::SettingsOutcome::Parsed : bytes::SettingsOutcome::Unreadable);
	}
	if (!busy()) {
		run_pending();
	}
}

void cleared(bool /*ok*/, void* /*ctx*/) {
	write_store();
}

} // namespace

project::MidiSettings& store() {
	return g_store;
}

uint32_t generation() {
	return g_generation;
}

project::MidiDeviceSettings factory_device(const MidiDeviceRef& device) {
	project::MidiDeviceSettings factory{.device = device};
	if (const auto* upstream = std::get_if<project::MidiUsbUpstream>(&device)) {
		Device fresh = Device::upstream(MIDIDeviceManager::computerEndpoint,
		                                static_cast<UpstreamPort>(upstream->port - 1), midiEngine.midiThru);
		factory = engine_settings(fresh, device);
	}
	return factory;
}

void apply() {
	apply_commands(true);
	apply_follow();
	apply_devices();
	++g_generation;
}

void capture() {
	project::set_follow(g_store, engine_follow());
	for_each_device([](Device& device) {
		const std::optional<MidiDeviceRef> ref = bridge::reference_of(device, false);
		if (!ref.has_value()) {
			return;
		}
		const project::MidiDeviceSettings now = engine_settings(device, *ref);
		const bool has_file = std::ranges::any_of(
		    g_store.devices, [&](const project::DeviceFile& file) { return file.settings.device == *ref; });
		if (has_file || now != factory_device(*ref)) {
			project::set_device(g_store, *ref, now.connection, now.zones);
		}
	});
}

void save() {
	if (busy()) {
		g_save_pending = true; // captured when it runs: a load running holds a store not yet the card's
		return;
	}
	capture();
	if (std::ranges::any_of(g_store.devices, [](const project::DeviceFile& f) { return f.dirty; })) {
		tell_hosted_devices();
	}
	write_store();
}

bool load(bytes::DoneFn on_done) {
	if (on_done != nullptr || !busy()) {
		g_load_done = on_done;
	}
	if (busy()) {
		g_load_pending = true;
		return true;
	}
	return begin_load(g_store, &load_done, nullptr);
}

void slot_changed(project::GlobalCommand command) {
	const LearnedMIDI& slot = midiEngine.globalMIDICommands[std::to_underlying(command)];
	const std::optional<project::MidiControl> control =
	    project::command_control_of_legacy(command, slot.channelOrZone, slot.noteOrCC);
	if (control.has_value()) {
		const size_t had = g_store.devices.size();
		project::learn_command(g_store, command, *control, device_of(slot.cable, slot.any_port),
		                       MIDIDeviceManager::differentiatingInputsByDevice);
		start_at_factory(had);
	}
	else {
		project::unlearn_command(g_store, command);
	}
	// The commands only: the follow and device settings the engine holds may be newer than the store's (a menu edit
	// not yet captured), and projecting them would undo it. A learn runs from MIDI input: flash is written when it
	// ends.
	apply_commands(false);
	++g_generation;
}

bool unsaved() {
	return anything_dirty();
}

void reset_follow() {
	deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_RESET_MIDI_FOLLOW);
	capture();
	project::reset_follow(g_store);
	apply();
	write_store();
}

void reset_devices() {
	deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_RESET_MIDI_DEVICES);
	capture();
	project::reset_devices(g_store, &factory_device);
	apply();
	write_store();
}

void unlearn_all_commands() {
	capture(); // the follow and device settings the engine holds are newer than the store's, and are kept
	project::unlearn_all_commands(g_store);
	apply();
	write_store();
}

void factory_reset() {
	g_store = project::MidiSettings{};
	g_store.follow.flash_imported = true;
	g_store.follow_dirty = true;
	apply();
	g_save_pending = false;
	g_clear_pending = !begin_clear(&cleared, nullptr);
}

} // namespace deluge::midi::settings
