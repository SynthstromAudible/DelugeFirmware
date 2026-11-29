/// @file
/// @brief The MIDI, MPE, CV and gate menu pages drawn alone (`menu/nodes/{dynamic,midi_device}.cpp`): the gate page's
///        off-time row taken on the tick it is turned to, the device list with nothing connected, and the member
///        channels held at their ends.

#include "gui/l10n/l10n.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/dynamic.h"
#include "ui/scenes/menu/nodes/midi_device.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/profile.h"
#include "ui/views/oled/menu.h"

#include "midi/device_id.h"

#include "fakes.h"
#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"

#include <cstdint>

#include "support/spec_main.h"

using deluge::ui::scenes::bind::test::FakeHost;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::MenuState;

namespace nodes = deluge::ui::scenes::menu::nodes;

namespace {

void english() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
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
		const deluge::ui::widgets::core::Response at_top =
		    nodes::kMpeZoneChannelsItem.draw(past.frame, ctx, state);
		expect(state.edit_int).to_equal(top);
		expect(at_top.changed).to_be_false();
		expect(state.tick.value_changed).to_be_false();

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
// clang-format on

DELUGE_SPEC(menu_midi_pages_spec, menu_midi_pages)
