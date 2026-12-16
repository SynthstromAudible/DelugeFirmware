/// @file
/// @brief The MIDI, MPE, CV and gate menu pages drawn alone (`menu/nodes/{dynamic,midi_device}.cpp`): the gate page's
///        off-time row taken on the tick it is turned to, the device list with nothing connected, and the member
///        channels held at their ends.

#include "gui/l10n/l10n.h"
#include "gui/l10n/language.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/nodes/dynamic.h"
#include "ui/scenes/menu/nodes/midi_device.h"
#include "ui/scenes/menu/nodes/output_items.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/menu.h"

#include "midi/device_id.h"

#include "fakes.h"
#include "ui/widgets/core/response.h"
#include "unit/ui/widgets/support/frames.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::ui::scenes::bind::test::FakeHost;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::MenuState;

namespace nodes = deluge::ui::scenes::menu::nodes;

namespace {

void english() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
}

std::string word(uint16_t id) {
	return std::string{deluge::ui::scenes::text_lookup(id)};
}

std::string word(deluge::l10n::String id) {
	return word(nodes::sid(id));
}

/// @brief @p names joined by '|', so one comparison shows them all.
std::string joined(std::span<const std::string_view> names) {
	std::string out;
	for (const std::string_view n : names) {
		out += std::string{n} + "|";
	}
	return out;
}

} // namespace

// clang-format off
describe menu_midi_pages("scenes::menu::nodes -- the MIDI, MPE, CV and gate pages drawn alone", ${
	it("a turn onto the off-time row and SELECT in one tick take the off-time row and keep the last real output", _ {
		english();
		deluge::ui::test::Rig48 rig;
		MenuState state{};
		state.path[0] = &nodes::gate_selection;
		state.list[0].cursor = 3;
		state.real_output_choice = 2;
		rig.begin_tick(0);
		rig.input.turn = 1;
		rig.input.select_pressed = true;
		const deluge::ui::widgets::core::Response resp =
		    nodes::kGateSelectionItem.draw(rig.frame, MenuContext{}, state);
		expect(resp.entered).to_be_true();
		expect(int32_t{state.walk.source_choice}).to_equal(4);
		expect(int32_t{state.real_output_choice}).to_equal(2);
	});

	it("lists no rows and chooses no device with none connected", _ {
		english();
		FakeHost host;
		host.midi.list.clear();
		MenuContext ctx{};
		ctx.ports = host.ports();
		MenuState state{};
		state.path[0] = &nodes::midi_devices;
		state.walk.midi_device_choice = deluge::midi::kUpstreamUsb1;

		deluge::ui::test::Rig48 title_only;
		deluge::ui::shell::TextScratch scratch;
		deluge::ui::views::oled::menu_title(title_only.frame,
		                                    deluge::ui::scenes::deluge_profile().text_or_digits(nodes::midi_devices.title,
		                                                                                        scratch));
		deluge::ui::test::Rig48 rig;
		rig.begin_tick(0);
		rig.input.turn = 1;
		(void)nodes::kMidiDevicesItem.draw(rig.frame, ctx, state);
		expect(rig.pbm()).to_equal(title_only.pbm());
		expect(state.walk.midi_device_choice.value).to_equal(deluge::midi::kUpstreamUsb1.value);

		deluge::ui::test::Rig48 pressed;
		pressed.begin_tick(10);
		pressed.input.select_pressed = true;
		const deluge::ui::widgets::core::Response resp = nodes::kMidiDevicesItem.draw(pressed.frame, ctx, state);
		expect(resp.entered).to_be_false();
	});

	it("clamps the member channels at either end under SHIFT, with no change", _ {
		english();
		FakeHost host;
		MenuContext ctx{};
		ctx.ports = host.ports();
		ctx.midi_device = deluge::midi::kDin;
		MenuState state{};
		state.path[0] = &nodes::mpe_zone_num_member_channels;
		nodes::kMpeZoneChannelsItem.on_focus(ctx, state);

		deluge::ui::test::Rig48 up;
		up.begin_tick(0);
		up.input.turn = 20;
		(void)nodes::kMpeZoneChannelsItem.draw(up.frame, ctx, state);
		const int32_t top = state.edit_int;
		expect(top).to_be_greater_than(0);

		state.tick = {};
		deluge::ui::test::Rig48 past;
		past.begin_tick(10);
		past.input.turn = 1;
		past.input.shift = true;
		(void)past.gate.needs_frame(10, false, false); // spend the gate's first frame, so only a request reads true
		const deluge::ui::widgets::core::Response at_top =
		    nodes::kMpeZoneChannelsItem.draw(past.frame, ctx, state);
		expect(state.edit_int).to_equal(top);
		expect(at_top.changed).to_be_false();
		expect(state.tick.value_changed).to_be_false();
		expect(past.gate.needs_frame(10, false, false)).to_be_false();

		state.edit_int = 0;
		state.tick = {};
		deluge::ui::test::Rig48 below;
		below.begin_tick(20);
		below.input.turn = -1;
		below.input.shift = true;
		const deluge::ui::widgets::core::Response at_zero =
		    nodes::kMpeZoneChannelsItem.draw(below.frame, ctx, state);
		expect(state.edit_int).to_equal(0);
		expect(at_zero.changed).to_be_false();
		expect(state.tick.value_changed).to_be_false();
	});
});

describe menu_midi_presents("scenes::menu::nodes -- the MIDI, MPE, CV and gate pages' present members", ${
	it("the selectors present main's options and titles", _ {
		english();
		using deluge::l10n::String;
		MenuState state{};
		nodes::OptionWords words;

		state.path[0] = &nodes::cv_selection;
		state.list[0].cursor = 1;
		const deluge::ui::views::oled::MenuEnum cv = nodes::kCvSelectionItem.present(state, words);
		expect(std::string{cv.title}).to_equal(word(nodes::cv_selection.title));
		expect(cv.index).to_equal(1);
		expect(joined(cv.names)).to_equal(word(nodes::kCvOutputNames[0]) + "|" + word(nodes::kCvOutputNames[1]) + "|");

		state.path[0] = &nodes::gate_selection;
		state.list[0].cursor = 4;
		const deluge::ui::views::oled::MenuEnum gate = nodes::kGateSelectionItem.present(state, words);
		expect(std::string{gate.title}).to_equal(word(nodes::gate_selection.title));
		expect(gate.index).to_equal(4);
		std::string gates;
		for (const uint16_t id : nodes::kGateOutputNames) {
			gates += word(id) + "|";
		}
		expect(joined(gate.names)).to_equal(gates);

		state.path[0] = &nodes::mpe_direction;
		state.list[0].cursor = 0;
		const deluge::ui::views::oled::MenuEnum in = nodes::kMpeDirectionItem.present(state, words);
		expect(std::string{in.title}).to_equal(word(String::STRING_FOR_MPE_INPUT));
		expect(joined(in.names)).to_equal(word(String::STRING_FOR_IN) + "|" + word(String::STRING_FOR_OUT) + "|");
		state.list[0].cursor = 1;
		const deluge::ui::views::oled::MenuEnum out = nodes::kMpeDirectionItem.present(state, words);
		expect(std::string{out.title}).to_equal(word(String::STRING_FOR_MPE_OUTPUT));
		expect(out.index).to_equal(1);

		state.path[0] = &nodes::mpe_zone;
		state.list[0].cursor = 1;
		const deluge::ui::views::oled::MenuEnum zone = nodes::kMpeZoneItem.present(state, words);
		expect(std::string{zone.title}).to_equal(std::string{});
		expect(zone.index).to_equal(1);
		expect(joined(zone.names))
		    .to_equal(word(String::STRING_FOR_LOWER_ZONE) + "|" + word(String::STRING_FOR_UPPER_ZONE) + "|");
	});

	it("the device list presents the connected devices' names in the port's order", _ {
		english();
		FakeHost host;
		host.midi.list = {deluge::midi::kUpstreamUsb1, deluge::midi::kDin};
		MenuContext ctx{};
		ctx.ports = host.ports();
		MenuState state{};
		state.path[0] = &nodes::midi_devices;
		nodes::DeviceRows rows;
		const deluge::ui::views::oled::MenuList m = nodes::kMidiDevicesItem.present(ctx, state, rows);
		expect(std::string{m.title}).to_equal(word(nodes::midi_devices.title));
		expect(m.rows.size()).to_equal(size_t{2});
		expect(std::string{m.rows[0].label}).to_equal(std::string{host.midi.name(deluge::midi::kUpstreamUsb1)});
		expect(std::string{m.rows[1].label}).to_equal(std::string{host.midi.name(deluge::midi::kDin)});
		expect(m.rows[0].selectable).to_be_true();
		expect(m.accelerate).to_be_false();
		expect(m.empty_press_enters).to_be_false();
	});

	it("the member-channel page presents its value and bounds", _ {
		english();
		FakeHost host;
		MenuContext ctx{};
		ctx.ports = host.ports();
		ctx.midi_device = deluge::midi::kDin;
		MenuState state{};
		state.path[0] = &nodes::mpe_zone_num_member_channels;
		state.edit_int = 3;
		deluge::ui::shell::TextScratch scratch;
		const deluge::ui::views::oled::MenuInt m = nodes::kMpeZoneChannelsItem.present(ctx, state, scratch);
		expect(std::string{m.title}).to_equal(word(nodes::mpe_zone_num_member_channels.title));
		expect(m.value).to_equal(3);
		expect(m.range.min).to_equal(0);
		expect(m.range.max).to_equal(15); // the upper zone off: every channel but the master
		expect(m.look.off_at_zero).to_be_true();
	});

	it("LINKED presents its title", _ {
		english();
		MenuState state{};
		state.path[0] = &nodes::midi_device_linked;
		deluge::ui::shell::TextScratch scratch;
		expect(std::string{nodes::kMidiDeviceLinked.present(state, scratch)})
		    .to_equal(word(nodes::midi_device_linked.title));
	});
});
// clang-format on

DELUGE_SPEC(menu_midi_pages_spec, menu_midi_pages, menu_midi_presents)
