/// @file
/// @brief MidiBindings: the resolver's answers over today's command slots and follow tables, through the stage-2
///        adapter, equal to what the slots and tables answer themselves.
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_bindings.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_app.h"
#include "project/device_settings.h"
#include "project/midi_settings.h"
#include "project/param_address.h"
#include "support/midi_settings_held.h"
#include "support/spec_device.h"
#include "ui/controls/follow.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "util/misc.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.midi.device;
import deluge.note_devices.arp.params;
import deluge.host.midi.control;

namespace project = deluge::project;

namespace {

/// @brief A hosted device of its own, one port, with the vendor and product ids of @p name's twin if it has one.
struct BindingsDevice final : deluge::ui::test::SpecDevice {
	BindingsDevice(const char* name, uint16_t vendor_id, uint16_t product_id)
	    : SpecDevice(name, vendor_id, product_id) {}
};

/// @brief A hosted device with two ports, each its own `Device`.
struct TwoPorts {
	deluge::midi::Endpoint endpoint{deluge::midi::EndpointKind::UsbDownstream, "bindings two ports", 0x1209, 0x0003};
	deluge::midi::Device first{deluge::midi::Device::hosted(endpoint, 0, false)};
	deluge::midi::Device second{deluge::midi::Device::hosted(endpoint, 1, false)};
	TwoPorts() {
		endpoint.set_port(0, &first);
		endpoint.set_port(1, &second);
	}
	TwoPorts(const TwoPorts&) = delete;
	TwoPorts& operator=(const TwoPorts&) = delete;
};

/// The devices a message comes from, and a slot is learned from: a unit and its identical twin (same name and ids,
/// another cable), another device, and the two ports of one device.
std::array<deluge::midi::Device*, 5> devices() {
	static BindingsDevice unit{"bindings unit", 0x1209, 0x0004};
	static BindingsDevice twin{"bindings unit", 0x1209, 0x0004};
	static BindingsDevice other{"bindings other", 0x1209, 0x0005};
	static TwoPorts ports;
	static const bool connected = [] {
		// plugged in, as a device a slot is learned from is
		for (deluge::midi::Endpoint* endpoint :
		     {&unit.own_endpoint, &twin.own_endpoint, &other.own_endpoint, &ports.endpoint}) {
			MIDIDeviceManager::hostedEndpoints.push_back(endpoint);
		}
		return true;
	}();
	(void)connected;
	return {&unit, &twin, &other, &ports.first, &ports.second};
}

/// @brief The MIDI settings and input differentiation put back after one example.
struct Saved {
	bool differentiating = MIDIDeviceManager::differentiatingInputsByDevice;
	deluge::test::midi_settings::Held held;
	~Saved() { MIDIDeviceManager::differentiatingInputsByDevice = differentiating; }
	Saved() = default;
	Saved(const Saved&) = delete;
	Saved& operator=(const Saved&) = delete;
};

/// A small deterministic generator, so a failing seed reruns as it failed.
struct Rng {
	uint32_t state;
	uint32_t next(uint32_t bound) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % bound;
	}
};

/// A channel or zone within a kind's 18: a few channels, and the lower and upper zones (16, 17).
/// Note 60 on channel 3, as the single-slot legs learn PLAY.
constexpr deluge::host::midi::control::Control kPlayControl{
    .kind = deluge::host::midi::control::ControlKind::Note, .channel = 3, .zone = std::nullopt, .number = 60};

uint32_t channelOffset(Rng& rng) {
	constexpr std::array<uint32_t, 5> kOffsets{0, 1, 2, 16, 17};
	return kOffsets[rng.next(kOffsets.size())];
}

/// The CCs whose param MidiBindings follows differently from the engine's tables, empty when they agree.
std::string followDiffers() {
	const deluge::ui::controls::FollowTables tables = midiBindings().followTables();
	std::string differ;
	for (size_t cc = 0; cc < 128; cc++) {
		differ += tables.sound[cc] == midiFollow.ccToSoundTarget[cc] ? "" : " sound " + std::to_string(cc);
		differ += tables.global[cc] == midiFollow.ccToGlobalTarget[cc] ? "" : " global " + std::to_string(cc);
	}
	return differ;
}

project::ParamTarget lpfFreq() {
	// whatever param the factory follows on CC 74 for a sound
	for (const project::MidiBinding& b : factoryFollowMappings().bindings) {
		const auto& target = std::get<project::ParamBindingTarget>(b.target);
		if (target.scope == project::ParamScope::Sound && b.control->number == 74) {
			return target.param;
		}
	}
	return project::ParamTarget{};
}

} // namespace

// clang-format off
describe midi_bindings("MidiBindings over the MIDI settings store", $ {
	it("answers a command when today's slot answers the control's raw channel or its zone, for seeded slots, devices, flags and controls", _ {
		Saved saved;
		const auto from = devices();
		std::string mismatches;
		for (uint32_t seed = 1; seed <= 200 && mismatches.size() < 400; seed++) {
			Rng rng{seed};
			// Learned under the flag it is looked up under: a learn with inputs not told apart binds no device.
			MIDIDeviceManager::differentiatingInputsByDevice = rng.next(2) == 0;
			for (size_t c = 0; c < kNumGlobalMIDICommands; c++) {
				::LearnedMIDI& slot = midiEngine.globalMIDICommands[c];
				slot.clear();
				if (c >= project::kGlobalCommandCount) {
					continue;
				}
				if (rng.next(3) == 0) {
					deluge::midi::settings::slot_changed(static_cast<project::GlobalCommand>(c));
					continue;
				}
				// mostly few channels and notes, so messages hit; now and then none, or past every message
				slot.channelOrZone = rng.next(8) == 0 ? static_cast<uint8_t>(rng.next(256)) : rng.next(4) * 18 + channelOffset(rng);
				slot.noteOrCC = rng.next(8) == 0 ? 255 : rng.next(3);
				const uint32_t which = rng.next(from.size() + 1);
				slot.cable = which == from.size() ? nullptr : from[which];
				slot.any_port = rng.next(2) == 0;
				deluge::midi::settings::slot_changed(static_cast<project::GlobalCommand>(c));
			}
			for (int32_t m = 0; m < 50; m++) {
				deluge::midi::Device& device = *from[rng.next(from.size())];
				// a control of each kind on a raw channel, now and then with its zone: its legacy codes are the raw
				// channel's and the zone's, each plus the kind's offset (a CC's +18, a program change's +36)
				const auto kind = static_cast<deluge::host::midi::control::ControlKind>(rng.next(3));
				const int32_t offset = static_cast<int32_t>(kind) * 18;
				const auto raw = static_cast<uint8_t>(rng.next(3));
				const uint32_t zone_pick = rng.next(3);
				const std::optional<uint8_t> zone =
				    zone_pick == 0 ? std::nullopt : std::optional<uint8_t>{static_cast<uint8_t>(15 + zone_pick)};
				const int32_t note = kind == deluge::host::midi::control::ControlKind::Note && rng.next(10) == 0
				                         ? -32768
				                         : static_cast<int32_t>(rng.next(3));
				const deluge::host::midi::control::Control control{.kind = kind, .channel = raw, .zone = zone, .number = note};
				for (size_t c = 0; c < project::kGlobalCommandCount; c++) {
					const auto command = static_cast<project::GlobalCommand>(c);
					const ::LearnedMIDI& slot = midiEngine.globalMIDICommands[c];
					const auto answers_today = [&](int32_t channel) {
						return command == project::GlobalCommand::TRANSPOSE ? slot.equalsChannelOrZone(&device, channel)
						                                                    : slot.equalsNoteOrCC(&device, channel, note);
					};
					const bool today = answers_today(raw + offset) || (zone && answers_today(*zone + offset));
					const bool now = midiBindings().commandAnswers(command, device, control);
					if (today != now) {
						mismatches += "seed " + std::to_string(seed) + " command " + std::to_string(c) + " kind "
						              + std::to_string(static_cast<int>(kind)) + " raw " + std::to_string(raw) + " zone "
						              + std::to_string(zone.value_or(0)) + " note " + std::to_string(note) + " today "
						              + std::to_string(today) + ";";
					}
				}
			}
		}
		expect(mismatches).to_equal(std::string{});
	});

	it("answers no command before its first refresh", _ {
		Saved saved;
		const auto from = devices();
		::LearnedMIDI& play = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)];
		play.clear();
		play.channelOrZone = 3;
		play.noteOrCC = 60;
		const MidiBindings bare;
		expect(bare.commandAnswers(project::GlobalCommand::PLAY, *from[0], kPlayControl)).to_equal(false);
	});

	it("sees a learn and an unlearn between two lookups", _ {
		Saved saved;
		MIDIDeviceManager::differentiatingInputsByDevice = true;
		const auto from = devices();
		deluge::test::midi_settings::learn_command(project::GlobalCommand::PLAY, from[0], 3, 60);
		expect(midiBindings().commandAnswers(project::GlobalCommand::PLAY, *from[0], kPlayControl)).to_equal(true, "learned");
		midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)].clear();
		deluge::midi::settings::slot_changed(project::GlobalCommand::PLAY);
		expect(midiBindings().commandAnswers(project::GlobalCommand::PLAY, *from[0], kPlayControl)).to_equal(false, "cleared");
	});

	it("follows the factory's CCs with no map in the stack, the engine's tables the same", _ {
		Saved saved;
		deluge::midi::settings::store().follow.mappings.clear();
		deluge::midi::settings::apply();
		expect(midiBindings().followTables().sound[74]).to_equal(std::optional{lpfFreq()});
		expect(followDiffers()).to_equal(std::string{});
	});

	it("follows a map's CC above the factory's, and drops the factory's CC for that param", _ {
		Saved saved;
		deluge::midi::settings::store().follow.mappings.clear();
		deluge::test::midi_settings::follow_cc(20, lpfFreq());
		expect(midiBindings().followTables().sound[20]).to_equal(std::optional{lpfFreq()});
		expect(midiBindings().followTables().sound[74]).to_equal(std::optional<project::ParamTarget>{});
		expect(followDiffers()).to_equal(std::string{});
	});

	it("follows one param on two CCs", _ {
		Saved saved;
		deluge::midi::settings::store().follow.mappings.clear();
		deluge::test::midi_settings::follow_cc(30, lpfFreq());
		deluge::test::midi_settings::follow_cc(31, lpfFreq());
		expect(midiBindings().followTables().sound[30]).to_equal(std::optional{lpfFreq()});
		expect(midiBindings().followTables().sound[31]).to_equal(std::optional{lpfFreq()});
		expect(followDiffers()).to_equal(std::string{});
	});

	it("follows a CC for a sound and for the song apart", _ {
		Saved saved;
		const project::ParamTarget rate{.space = project::ParamSpace::ARP, .id = deluge::note_devices::arp::params::kRate};
		deluge::midi::settings::store().follow.mappings.clear();
		deluge::test::midi_settings::follow_cc(30, rate, project::ParamScope::Sound);
		deluge::test::midi_settings::follow_cc(30, rate, project::ParamScope::Global);
		expect(midiBindings().followTables().sound[30]).to_equal(std::optional{rate});
		expect(midiBindings().followTables().global[30]).to_equal(std::optional{rate});
		expect(followDiffers()).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(midi_bindings_spec, midi_bindings)
