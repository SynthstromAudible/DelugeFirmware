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

// An MPE configuration message (RPN 6) received through the engine: it switches a zone on from off (fix 1), and a
// zone change releases exactly the notes held on the channels whose owner changed, leaving or joining (fix 2).

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/midi_devices.h"
#include "gui/ui/shell_host/shell_host.h"
#include "io/midi/device_registry.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/midi_io.h"
#include "midi/device.h"
#include "midi/device_id.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/group_protocol.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "storage/storage_manager.h"
#include "support/midi_live_group.h"
#include "support/midi_settings_held.h"
#include "support/received_midi.h"
#include "support/spec_device.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include "util/output_trace.h"

#include "support/song_fixture.h"

#include <cstdint>
#include <utility>

#include "cppspec.hpp"
#include "support/current_song.h"
#include "support/spec_main.h"

#include "definitions_cxx.hpp"
#include "midi/device_id.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include <cstdint>
#include <optional>
#include <utility>
using namespace CppSpec;
using deluge::midi::Message;

namespace {

/// @brief A cable this spec owns: `deluge::midi::Device` is abstract and no shipped subclass builds without a backend.
struct SpecCable final : deluge::ui::test::SpecDevice {
	SpecCable() : SpecDevice("mpe zone change") {}
};

/// @brief Whether @p instrument is sounding a received note @p note.
bool holds(MelodicInstrument& instrument, int32_t note) {
	return instrument.isNoteAuditioning(note);
}

/// @brief A song with two MIDI tracks: `zoned` learned to cable `a`'s lower zone, `plain` to its channel 5; and a
/// second cable `b`. Put back after the example.
struct Rig {
	SpecCable a;
	SpecCable b;
	Song* saved_song = currentSong;
	deluge::test::midi_settings::Held held;
	deluge::ui::test::PluggedIn plugged{a};
	deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_midi_song();
	MIDIInstrument* zoned = static_cast<MIDIInstrument*>(f.instrument);
	MIDIInstrument* plain = nullptr;

	Rig() {
		InstrumentClip* clip = deluge::ui::scenes::spec::detail::make_session_clip(f.song);
		ParamManagerForTimeline params;
		params.setupMIDI();
		plain = static_cast<MIDIInstrument*>(StorageManager::createNewInstrument(OutputType::MIDI_OUT, &params));
		deluge::ui::scenes::spec::detail::attach(f.song, clip, plain, params);
		// Only an instrument with an active clip sounds a received note, as playing or selecting the clip makes it.
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)zoned->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER);
		(void)plain->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, clip), PgmChangeSend::NEVER);
		zoned->midiInput.cable = &a;
		zoned->midiInput.channelOrZone = MIDI_CHANNEL_MPE_LOWER_ZONE;
		plain->midiInput.cable = &a;
		plain->midiInput.channelOrZone = 5;
		deluge::test::make_current(f.song);
		deluge::test::midi_settings::saved_now();
	}
	~Rig() { deluge::test::make_current(saved_song); }
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	static void receive(deluge::midi::Device& cable, Message message) {
		midiEngine.midiMessageReceived(deluge::test::group_of(cable), message);
	}
	static void note_on(deluge::midi::Device& cable, uint8_t channel, uint8_t note) {
		receive(cable, Message::note_on(channel, note, 100));
	}
	/// @brief An MPE configuration message: RPN 6 on @p master_channel with @p members.
	static void mcm(deluge::midi::Device& cable, uint8_t master_channel, uint8_t members) {
		receive(cable, Message::control_change(master_channel, 101, 0));
		receive(cable, Message::control_change(master_channel, 100, 6));
		receive(cable, Message::control_change(master_channel, 6, members));
	}
	[[nodiscard]] uint8_t lower_last() {
		return a.expression_config().zones(deluge::midi::Direction::In).lower_last_member();
	}
};

} // namespace

// clang-format off
describe mpe_zone_change("an MPE configuration message received through the engine", $ {
	it("reads the zones of the group a note arrived on, not the device's own", _ {
		Rig rig;
		deluge::midi::GroupProtocol group;
		(void)group.set_zones(deluge::midi::Direction::In, 7, 15);
		bool thru = false;
		deluge::test::received::note(deluge::midi::GroupRef{rig.a, group}, true, 3, 60, 100, &thru);
		deluge::test::received::note(deluge::test::group_of(rig.a), true, 3, 62, 100, &thru);
		expect(holds(*rig.zoned, 60)).to_be_true();
		expect(holds(*rig.zoned, 62)).to_be_false();
		expect(static_cast<int32_t>(rig.lower_last())).to_equal(0);
	});

	it("switches the lower zone on from off, and the next save keeps it", _ {
		Rig rig;
		Rig::mcm(rig.a, 0, 7);
		expect(static_cast<int32_t>(rig.lower_last())).to_equal(7);
		expect(deluge::test::midi_settings::next_save_writes(rig.a)).to_be_true();
	});

	it("switches the upper zone on from off", _ {
		Rig rig;
		Rig::mcm(rig.a, 15, 5);
		expect(static_cast<int32_t>(rig.a.expression_config().zones(deluge::midi::Direction::In).upper_last_member()))
		    .to_equal(10);
	});

	it("still resizes a zone that is on, and the next save keeps it", _ {
		Rig rig;
		deluge::test::set_zones(rig.a, deluge::midi::Direction::In, 3, 15);
		deluge::test::midi_settings::saved_now();
		Rig::mcm(rig.a, 0, 9);
		expect(static_cast<int32_t>(rig.lower_last())).to_equal(9);
		expect(deluge::test::midi_settings::next_save_writes(rig.a)).to_be_true();
	});

	it("releases a note on a channel that leaves the zone, and keeps one on a channel that stays", _ {
		Rig rig;
		deluge::test::set_zones(rig.a, deluge::midi::Direction::In, 7, 15);
		Rig::note_on(rig.a, 2, 60);
		Rig::note_on(rig.a, 5, 64);
		expect(holds(*rig.zoned, 60)).to_be_true();
		expect(holds(*rig.zoned, 64)).to_be_true();
		Rig::mcm(rig.a, 0, 3);
		expect(holds(*rig.zoned, 64)).to_be_false();
		expect(holds(*rig.zoned, 60)).to_be_true();
		expect(holds(*rig.plain, 64)).to_be_false();
	});

	it("releases a note held on a plain channel that joins a zone switched on", _ {
		Rig rig;
		Rig::note_on(rig.a, 5, 64);
		expect(holds(*rig.plain, 64)).to_be_true();
		Rig::mcm(rig.a, 0, 7);
		expect(holds(*rig.plain, 64)).to_be_false();
	});

	it("releases nothing when the configuration repeats the zone as it is", _ {
		Rig rig;
		deluge::test::set_zones(rig.a, deluge::midi::Direction::In, 7, 15);
		Rig::note_on(rig.a, 5, 64);
		Rig::mcm(rig.a, 0, 7);
		expect(holds(*rig.zoned, 64)).to_be_true();
	});

	it("releases nothing for a configuration on a member channel", _ {
		Rig rig;
		deluge::test::set_zones(rig.a, deluge::midi::Direction::In, 7, 15);
		Rig::note_on(rig.a, 5, 64);
		Rig::mcm(rig.a, 3, 2);
		expect(holds(*rig.zoned, 64)).to_be_true();
		expect(static_cast<int32_t>(rig.lower_last())).to_equal(7);
	});

	it("releases only the notes of the cable that sent the configuration", _ {
		// Two instruments learned to channel 5, one on each cable, each holding note 64: with inputs told apart by
		// device, a zone switched on by cable a releases a's note and leaves b's. (Told apart by none, a note-off from
		// any cable reaches both, the configuration's as a played one's.)
		Rig rig;
		const bool saved_differentiating = MIDIDeviceManager::differentiatingInputsByDevice;
		MIDIDeviceManager::differentiatingInputsByDevice = true;
		MIDIInstrument* on_b = rig.zoned;
		on_b->midiInput.cable = &rig.b;
		on_b->midiInput.channelOrZone = 5;
		Rig::note_on(rig.a, 5, 64);
		Rig::note_on(rig.b, 5, 64);
		expect(holds(*rig.plain, 64)).to_be_true();
		expect(holds(*on_b, 64)).to_be_true();
		Rig::mcm(rig.a, 0, 7);
		expect(holds(*rig.plain, 64)).to_be_false();
		expect(holds(*on_b, 64)).to_be_true();
		MIDIDeviceManager::differentiatingInputsByDevice = saved_differentiating;
	});

	it("hears a sibling port of the learned device only when the binding means any port", _ {
		// ANY-PORT: `plain` learned to port 1 of a two-port endpoint, channel 5, inputs told apart by device. A note on
		// port 2 reaches it only with any_port.
		Rig rig;
		const bool saved_differentiating = MIDIDeviceManager::differentiatingInputsByDevice;
		MIDIDeviceManager::differentiatingInputsByDevice = true;
		deluge::midi::Device second = deluge::midi::Device::hosted(rig.a.own_endpoint, 1, false);
		rig.a.own_endpoint.set_port(1, &second);
		Rig::note_on(second, 5, 64);
		expect(holds(*rig.plain, 64)).to_be_false();
		rig.plain->midiInput.any_port = true;
		Rig::note_on(second, 5, 65);
		expect(holds(*rig.plain, 65)).to_be_true();
		rig.plain->midiInput.clear();
		expect(rig.plain->midiInput.any_port).to_be_false();
		rig.a.own_endpoint.set_port(1, nullptr);
		MIDIDeviceManager::differentiatingInputsByDevice = saved_differentiating;
	});

	it("forgets the notes held on the computer's ports when the computer goes", _ {
		Rig rig;
		deluge::midi::Device& usb = MIDIDeviceManager::upstreamUSBMIDICable1;
		deluge_host_usb_midi_attach(true);
		midiEngine.checkIncomingUsbMidi();
		Rig::note_on(usb, 5, 64);
		expect(deluge::test::live_group(usb).held(5, 64)).to_be_true();
		deluge_host_usb_midi_attach(false);
		midiEngine.checkIncomingUsbMidi();
		expect(deluge::test::live_group(usb).held(5, 64)).to_be_false();
	});

	it("keeps a menu zone edit on the computer's MPE port in step with its live group, releasing nothing", _ {
		Rig rig;
		using deluge::midi::Direction;
		deluge::midi::Device& mpe = MIDIDeviceManager::upstreamUSBMIDICable2;
		deluge::midi::GroupProtocol& live = MIDIDeviceManager::computerGroup(0, deluge::midi::UpstreamPort::Mpe);
		const deluge::midi::MpeZones zones_were = mpe.expression_config().zones(Direction::In);
		const deluge::midi::MpeZones live_was = live.zones(Direction::In);
		// The port's lower zone to channel 7, as it boots, in its configuration and its live group
		(void)mpe.expression_config().set_zones(Direction::In, 7, 8);
		(void)live.set_zones(Direction::In, 7, 8);
		rig.zoned->midiInput.cable = &mpe; // an instrument on the lower zone, which the edit moves channel 3 out of
		rig.zoned->midiInput.channelOrZone = MIDI_CHANNEL_MPE_LOWER_ZONE;
		deluge::markMappingIndexStale(); // the learned input changed: the index the note is matched through rebuilds
		Rig::note_on(mpe, 3, 60);
		expect(live.held(3, 60)).to_be_true();
		expect(holds(*rig.zoned, 60)).to_be_true();
		deluge::ui::scenes::bind::MidiDevices& devices = deluge::gui::shell_host::midi_devices();
		const deluge::midi::DeviceId id = deluge::midi::id_of(mpe);
		const auto was = devices.settings(id);
		expect(was.has_value()).to_be_true();
		auto edited = *was;
		edited.zones[std::to_underlying(deluge::ui::scenes::bind::MidiDirection::IN)].lower_last_member = 1;
		expect(devices.write(id, edited)).to_be_true();
		expect(static_cast<int32_t>(live.zones(Direction::In).lower_last_member())).to_equal(1);
		expect(static_cast<int32_t>(mpe.expression_config().zones(Direction::In).lower_last_member())).to_equal(1);
		expect(live.held(3, 60)).to_be_true();
		expect(holds(*rig.zoned, 60)).to_be_true(); // no note-off reached it: the note sounds on
		(void)devices.write(id, *was);
		live.forget_held();
		(void)mpe.expression_config().set_zones(Direction::In, zones_were.lower_last_member(),
		                                        zones_were.upper_last_member());
		(void)live.set_zones(Direction::In, live_was.lower_last_member(), live_was.upper_last_member());
	});

	it("forgets every cable's held notes when the song is swapped", _ {
		Rig rig;
		Rig::note_on(MIDIDeviceManager::dinMIDIPorts, 5, 64);
		expect(deluge::test::live_group(MIDIDeviceManager::dinMIDIPorts).held(5, 64)).to_be_true();
		MIDIDeviceManager::forgetHeldNotes();
		expect(deluge::test::live_group(MIDIDeviceManager::dinMIDIPorts).held(5, 64)).to_be_false();
	});

	it("sends the released note-offs nowhere through MIDI thru", _ {
		Rig rig;
		rig.a.settings().thru = true;
		rig.plain->midiInput.channelOrZone = 9; // nothing listens on channel 5 or the zone's channels
		rig.zoned->midiInput.channelOrZone = 9;
		const auto sent_by_mcm = [&](bool hold) {
			deluge::test::set_zones(rig.a, deluge::midi::Direction::In, 0, 15);
			if (hold) {
				Rig::note_on(rig.a, 5, 64);
			}
			const uint32_t before = deluge::output_trace::midi.count;
			Rig::mcm(rig.a, 0, 7);
			return deluge::output_trace::midi.count - before;
		};
		const uint32_t without = sent_by_mcm(false);
		const uint32_t with = sent_by_mcm(true);
		expect(with).to_equal(without);
	});
});
// clang-format on

DELUGE_SPEC(mpe_zone_change_spec, mpe_zone_change)
