#pragma once

/// @file
/// @brief The fixtures of the per-device MIDI page: two cables the page can be pointed at, the whole observable state
///        of both as one string, and the asymmetric baseline every example starts from. The spec and the menu oracle
///        freezer share them.

#include "base/notify/dirty_set.h"
#include "gui/l10n/language.h"
#include "gui/ui/menu_view_of.h"
#include "midi/device.h"
#include "midi/protocol/expression_config.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/midi_device.h"
#include "ui/scenes/menu/nodes/nodes.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/l10n.h"

#include "integration/scenarios/support/usb_midi_capture.h"
#include "io/midi/midi_device.h"
#include "libdeluge/midi_io.h"
#include "model/song/song.h"
#include "support/midi_live_group.h"
#include "support/spec_device.h"

#include "support/menu_context.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace deluge::ui::scenes::spec::mididev {

namespace nodes = deluge::ui::scenes::menu::nodes;
namespace usb = deluge::scenarios::usb_midi;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;

/// @brief A device the fixture owns outright, which **records what was sent** to it: how the member-channel write's MCM
///        tail is checked rather than assumed.
///
/// A hosted device routed to the harness's USB peripheral on its own cable; what it sent is read back from the
/// harness's out-take.
struct SpecCable final : deluge::ui::test::SpecDevice {
	explicit SpecCable(const char* n, uint8_t cable = 11) : SpecDevice(n), cable_{cable} {}

	/// @brief Routes the device to the harness's USB connection, attaching it.
	void attach() {
		deluge_host_usb_midi_attach(true);
		// The board serves the connection once the app accepts it, as the MIDI routine does on connecting
		DelugeMidiEndpoint computer{};
		if (deluge_midi_endpoint(deluge_midi_usb_peripheral_port(), &computer)) {
			deluge_midi_endpoint_accept(deluge_midi_usb_peripheral_port(), computer.generation);
		}
		routes().clear();
		(void)routes().add({.port = deluge_midi_usb_peripheral_port(), .group = cable_, .may_send = true});
	}

	/// @brief Each control change sent to this device since the last call (or `forget_sent`), as `ch:data1=data2`.
	std::vector<std::string> sent() {
		for (const auto& packet : usb::on_cable(usb::take_usb(), cable_)) {
			if ((packet[0] & 0x0F) == 0xB) {
				sent_.push_back(std::to_string(packet[1] & 0x0F) + ":" + std::to_string(packet[2]) + "="
				                + std::to_string(packet[3]));
			}
		}
		return sent_;
	}
	/// @brief Forgets what was sent so far.
	void forget_sent() {
		(void)usb::take_usb();
		sent_.clear();
	}

private:
	uint8_t cable_;
	std::vector<std::string> sent_;
};

/// @brief Every field the page can touch, on both cables, as one string.
///
/// Five per-cable settings and both directions' two member-channel numbers, for cable A **and** cable B. A hook wired
/// to the wrong field, the wrong port or the wrong cable moves this string; a hook that merely round-trips through
/// itself does not.
struct CableState {
	static std::string of(deluge::midi::Device& c) {
		std::string s{displayName(c)};
		s += " vel=" + std::to_string(c.settings().velocity_to_level);
		s += " sendClock=" + std::to_string(int(c.settings().send_clock));
		s += " recvClock=" + std::to_string(int(c.settings().receive_clock));
		s += " relative=" + std::to_string(int(c.settings().relative));
		s += " thru=" + std::to_string(int(c.settings().thru));
		for (int32_t p = 0; p < 2; p++) {
			s += (p == 0 ? " in[" : " out[");
			s += std::to_string(c.expression_config().zones(midiDirection(static_cast<int32_t>(p))).lower_last_member())
			     + ","
			     + std::to_string(
			         c.expression_config().zones(midiDirection(static_cast<int32_t>(p))).upper_last_member())
			     + "]";
		}
		return s;
	}
	static std::string capture(deluge::midi::Device& a, deluge::midi::Device& b) { return of(a) + " | " + of(b); }
};

/// @brief Put both cables into a known, **asymmetric** baseline: every field differs from every other and A differs
///        from B, so any mis-wiring lands on a value the correct wiring would not have produced.
inline void baseline(SpecCable& a, SpecCable& b) {
	a.settings().velocity_to_level = 0;
	a.settings().send_clock = true;
	a.settings().receive_clock = false;
	a.settings().relative = false;
	a.settings().thru = true;
	deluge::test::set_zones(a, deluge::midi::Direction::In, 3, 12);
	deluge::test::set_zones(a, deluge::midi::Direction::Out, 5, 10);
	a.forget_sent();

	b.settings().velocity_to_level = 1073741824;
	b.settings().send_clock = false;
	b.settings().receive_clock = true;
	b.settings().relative = true;
	b.settings().thru = false;
	deluge::test::set_zones(b, deluge::midi::Direction::In, 1, 14);
	deluge::test::set_zones(b, deluge::midi::Direction::Out, 2, 13);
	b.forget_sent();
}

/// @brief The two cables, and the settings-root context that points at the first of them.
///
/// Built once (`song_fixture.h`'s ownership note) and shared by every example; `baseline()` is what each example
/// resets.
struct Fixture {
	spec::SongFixture song;
	std::unique_ptr<SpecCable> a;
	std::unique_ptr<SpecCable> b;
	MenuContext ctx{};
};

inline Fixture& fixture() {
	static Fixture f = [] {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		deluge::base::notify::Notice discard;
		while (deluge::base::notify::notices().pop(discard)) {}
		deluge::base::notify::dirty().drain();
		Fixture k;
		k.song = spec::make_synth_song();
		k.a = std::make_unique<SpecCable>("CABLE A", 9);
		k.b = std::make_unique<SpecCable>("CABLE B", 10);
		k.a->attach();
		// The settings root's own context: no clip, not a session root. `context_for` never assigns `midi_device` --
		// the device list publishes it -- so each example sets it, as `MenuScene::after_render` would.
		k.ctx = spec::ctx_of(*k.song.song, deluge::gui::menuViewOf(nullptr), 0, false, false, false, false);
		return k;
	}();
	return f;
}

/// @brief A node pointer as a name the failure message can print: the pages the device list and the MPE arm chain
///        onto.
inline std::string chain_name(const Node* n) {
	if (n == nullptr) {
		return "<ascend>";
	}
	if (n == &nodes::midi_device) {
		return "device";
	}
	if (n == &nodes::mpe_zone) {
		return "mpe_zone";
	}
	if (n == &nodes::mpe_zone_num_member_channels) {
		return "mpe_members";
	}
	return "UNMAPPED";
}

} // namespace deluge::ui::scenes::spec::mididev
