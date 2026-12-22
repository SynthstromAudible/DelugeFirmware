#include "ui/scenes/bind/ports/midi_devices.h"
#include "gui/ui/shell_host/midi_devices.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "io/midi/device_registry.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "model/project_bridge/midi_command.h"
#include "project/device_settings.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "util/misc.h"

#include "project/midi_device_ref.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include "util/misc.h"
import std.compat;
import deluge.midi.device;
import deluge.midi.device_id;
import deluge.midi.protocol;

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::LearnedBinding;
using deluge::ui::scenes::bind::MidiDeviceSettings;
using deluge::ui::scenes::bind::MidiDirection;
using project::FollowInput;
using project::GlobalCommand;

// The ports' own indices, which `MidiDeviceSettings::zones` is ordered by.
static_assert(std::to_underlying(MidiDirection::IN) == MIDI_DIRECTION_INPUT_TO_DELUGE);
static_assert(std::to_underlying(MidiDirection::OUT) == MIDI_DIRECTION_OUTPUT_FROM_DELUGE);

// The engine's slots, which a global command and a follow input index: legacy's enums count them in the same order.
// Legacy's LAST is a boundary past the commands; the engine's array has a slot for it too.
static_assert(project::kGlobalCommandCount == util::to_underlying(GlobalMIDICommand::LAST));
static_assert(project::kGlobalCommandCount <= kNumGlobalMIDICommands);
static_assert(std::to_underlying(GlobalCommand::PLAYBACK_RESTART)
              == util::to_underlying(GlobalMIDICommand::PLAYBACK_RESTART));
static_assert(std::to_underlying(GlobalCommand::PLAY) == util::to_underlying(GlobalMIDICommand::PLAY));
static_assert(std::to_underlying(GlobalCommand::RECORD) == util::to_underlying(GlobalMIDICommand::RECORD));
static_assert(std::to_underlying(GlobalCommand::TAP) == util::to_underlying(GlobalMIDICommand::TAP));
static_assert(std::to_underlying(GlobalCommand::LOOP) == util::to_underlying(GlobalMIDICommand::LOOP));
static_assert(std::to_underlying(GlobalCommand::LOOP_CONTINUOUS_LAYERING)
              == util::to_underlying(GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING));
static_assert(std::to_underlying(GlobalCommand::UNDO) == util::to_underlying(GlobalMIDICommand::UNDO));
static_assert(std::to_underlying(GlobalCommand::REDO) == util::to_underlying(GlobalMIDICommand::REDO));
static_assert(std::to_underlying(GlobalCommand::FILL) == util::to_underlying(GlobalMIDICommand::FILL));
static_assert(std::to_underlying(GlobalCommand::TRANSPOSE) == util::to_underlying(GlobalMIDICommand::TRANSPOSE));
static_assert(std::to_underlying(GlobalCommand::NEXT_SONG) == util::to_underlying(GlobalMIDICommand::NEXT_SONG));
static_assert(std::to_underlying(GlobalCommand::SHIFT) == util::to_underlying(GlobalMIDICommand::SHIFT));
static_assert(project::kFollowInputCount == kNumMIDIFollowChannelTypesIncludingTracks);
static_assert(std::to_underlying(FollowInput::A) == util::to_underlying(MIDIFollowChannelType::A));
static_assert(std::to_underlying(FollowInput::C) == util::to_underlying(MIDIFollowChannelType::C));
static_assert(std::to_underlying(FollowInput::TRACK_1) == util::to_underlying(MIDIFollowChannelType::Track1));
static_assert(std::to_underlying(FollowInput::TRACK_16) == util::to_underlying(MIDIFollowChannelType::Track16));
// The message-kind bands of a learned channel.
static_assert(project::kFirstCcChannel == IS_A_CC);
static_assert(project::kFirstProgramChangeChannel == IS_A_PC);

/// @brief @p learned as a binding, whatever it holds: its cable as a device, and its channel and number, each none
///        when unset.
LearnedBinding binding_of(const ::LearnedMIDI& learned) {
	return LearnedBinding{
	    .device = learned.cable != nullptr ? std::optional{midi::id_of(*learned.cable)} : std::nullopt,
	    .channel_or_zone = learned.containsSomething() ? std::optional<uint8_t>{learned.channelOrZone} : std::nullopt,
	    .note_or_cc =
	        learned.noteOrCC != project::MidiCommand::kNone ? std::optional<uint8_t>{learned.noteOrCC} : std::nullopt,
	};
}

/// The MIDI devices: the cables `MIDIDeviceManager` keeps, by their session handles.
class HostMidiDevices final : public deluge::ui::scenes::bind::MidiDevices {
public:
	[[nodiscard]] std::span<const midi::DeviceId> connected() const override {
		// `Devices::getCable` and `Devices::drawPixelsForOled`
		// (`origin/main:src/deluge/gui/menu_item/midi/devices.cpp`): DIN, the first two upstream USB cables, then the
		// hosted ones in their own order, keeping only those with a connection ("Disconnected devices aren't drawn, so
		// they don't take up a row", `computeScrollForSelected`). The third upstream cable carries sysex only and is
		// never listed.
		listed_.clear();
		const auto keep = [this](const deluge::midi::Device& cable) {
			if (cable.attachment().slots != 0u) {
				if (const midi::DeviceId id = midi::id_of(cable)) {
					listed_.push_back(id);
				}
			}
		};
		keep(MIDIDeviceManager::dinMIDIPorts);
		keep(MIDIDeviceManager::upstreamUSBMIDICable1);
		keep(MIDIDeviceManager::upstreamUSBMIDICable2);
		// Each port of a hosted endpoint is its own row, endpoints by name, ports in order
		MIDIDeviceManager::forEachHostedDevice(keep);
		return listed_;
	}

	[[nodiscard]] std::string_view name(midi::DeviceId device) const override {
		deluge::midi::Device* const cable = midi::cable_of(device);
		if (cable == nullptr) {
			return {};
		}
		// Static or cable-owned storage, so the view outlives the call.
		const char* const text = displayName(*cable);
		return text != nullptr ? std::string_view{text} : std::string_view{};
	}

	[[nodiscard]] std::optional<MidiDeviceSettings> settings(midi::DeviceId device) const override {
		const deluge::midi::Device* const cable = midi::cable_of(device);
		if (cable == nullptr) {
			return std::nullopt;
		}
		return settings_of(*cable);
	}

	[[nodiscard]] std::optional<project::MidiDeviceRef> reference(midi::DeviceId device) const override {
		deluge::midi::Device* const cable = midi::cable_of(device);
		if (cable == nullptr) {
			return std::nullopt;
		}
		return bridge::reference_of(*cable);
	}

	bool write(midi::DeviceId device, const MidiDeviceSettings& settings) override {
		deluge::midi::Device* const cable = midi::cable_of(device);
		if (cable == nullptr) {
			return false;
		}
		const MidiDeviceSettings was = settings_of(*cable);
		if (settings == was) {
			return true;
		}
		// The per-device items' `writeCurrentValue`s (`origin/main:src/deluge/gui/menu_item/midi/`): each assigns its
		// field and marks the devices to be saved.
		cable->settings().velocity_to_level = settings.velocity_to_level;
		cable->settings().send_clock = settings.send_clock;
		cable->settings().receive_clock = settings.receive_clock;
		cable->settings().relative = settings.relative;
		cable->settings().thru = settings.thru;
		for (size_t dir = 0; dir < settings.zones.size(); dir++) {
			const deluge::midi::Direction direction = midiDirection(static_cast<int32_t>(dir));
			const uint8_t lower = settings.zones[dir].lower_last_member;
			const uint8_t upper = settings.zones[dir].upper_last_member;
			MIDIDeviceManager::setPortZones(*cable, direction, lower, upper);
		}
		// `ZoneNumMemberChannels::writeCurrentValue`
		// (`origin/main:src/deluge/gui/menu_item/mpe/zone_num_member_channels.cpp`): the zone, the recount (the next
		// save point captures the change; main marked it here), then -- for an output -- the MCM that tells the device
		// its zone.
		if (settings.zones != was.zones) {
			MIDIDeviceManager::recountSmallestMPEZones();
		}
		const auto out = static_cast<size_t>(std::to_underlying(MidiDirection::OUT));
		const deluge::ui::scenes::bind::MpeZones& now = settings.zones[out];
		const deluge::ui::scenes::bind::MpeZones& before = was.zones[out];
		if (now.lower_last_member != before.lower_last_member) {
			midiEngine.send_rpn(*cable, 0, 6, now.lower_last_member);
		}
		if (now.upper_last_member != before.upper_last_member) {
			midiEngine.send_rpn(*cable, 15, 6, 15 - now.upper_last_member);
		}
		return true;
	}

	[[nodiscard]] std::optional<LearnedBinding> global_command(GlobalCommand command) const override {
		// `Command::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/midi/command.cpp`) shows a command as
		// learned only when its channel is (`containsSomething`).
		const ::LearnedMIDI& learned = midiEngine.globalMIDICommands[std::to_underlying(command)];
		return learned.containsSomething() ? std::optional{binding_of(learned)} : std::nullopt;
	}

	[[nodiscard]] std::optional<LearnedBinding> follow_input(FollowInput input) const override {
		// `InputChannel::drawInteger` (`origin/main:src/deluge/gui/menu_item/midi/input_channel.h`), FollowChannel's,
		// names the cable whatever the channel, and the settings file can set either alone.
		const ::LearnedMIDI& learned = midiEngine.midiFollowChannelType[std::to_underlying(input)];
		if (learned.cable == nullptr && !learned.containsSomething()) {
			return std::nullopt;
		}
		return binding_of(learned);
	}

private:
	[[nodiscard]] static MidiDeviceSettings settings_of(const deluge::midi::Device& cable) {
		MidiDeviceSettings s{
		    .velocity_to_level = cable.settings().velocity_to_level,
		    .send_clock = cable.settings().send_clock,
		    .receive_clock = cable.settings().receive_clock,
		    .relative = cable.settings().relative,
		    .thru = cable.settings().thru,
		};
		for (size_t dir = 0; dir < s.zones.size(); dir++) {
			const deluge::midi::MpeZones& zones =
			    cable.expression_config().zones(midiDirection(static_cast<int32_t>(dir)));
			s.zones[dir] = {.lower_last_member = zones.lower_last_member(),
			                .upper_last_member = zones.upper_last_member()};
		}
		return s;
	}

	/// What `connected` last answered.
	mutable std::vector<midi::DeviceId> listed_;
};

} // namespace

deluge::ui::scenes::bind::MidiDevices& midi_devices() {
	static HostMidiDevices devices;
	return devices;
}

char const* displayName(const deluge::midi::Device& device) {
	using deluge::midi::DeviceKind;
	using deluge::midi::UpstreamPort;
	switch (device.kind()) {
	case DeviceKind::Din:
		return deluge::l10n::get(deluge::l10n::String::STRING_FOR_DIN_PORTS);
	case DeviceKind::UsbUpstream:
		switch (device.upstream_port()) {
		case UpstreamPort::Midi:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_1);
		case UpstreamPort::Mpe:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_2);
		case UpstreamPort::Sysex:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_3_SYSEX);
		}
		return "";
	case DeviceKind::UsbDownstream:
		return device.name().c_str();
	}
	return "";
}

} // namespace deluge::gui::shell_host
