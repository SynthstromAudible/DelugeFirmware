/// @file
/// @brief The menu's last custom items drawn through present members (`menu/nodes/{actions,context_menu_items,sample,
///        edit_name,sound_osc,scales}.cpp`): each presents what its page shows, from its state and context alone.

#include "gui/l10n/l10n.h"
#include "gui/l10n/language.h"
#include "project/setting_group.h"
#include "support/scale_presets.h"
#include "ui/gfx/oled/icon.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/actions.h"
#include "ui/scenes/menu/nodes/context_menu_items.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/nodes/edit_name.h"
#include "ui/scenes/menu/nodes/output_items.h"
#include "ui/scenes/menu/nodes/sample.h"
#include "ui/scenes/menu/nodes/scales.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/profile.h"

#include "music/scales.h"
#include "project/track_kind.h"
#include "ui/gfx/oled/icons.h"

#include "fakes.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/menu.h"
#include "ui/views/oled/menu_output_source.h"
#include "ui/views/oled/menu_readout.h"
#include "unit/ui/widgets/support/frames.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::MenuState;

namespace nodes = deluge::ui::scenes::menu::nodes;

namespace {

void english() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
}

/// @brief A state focused on @p node, at depth 0.
MenuState focused_on(const deluge::ui::scenes::menu::Node& node) {
	MenuState state{};
	state.path[0] = &node;
	return state;
}

std::string title_of(const deluge::ui::scenes::menu::Node& node) {
	deluge::ui::shell::TextScratch scratch;
	return std::string{deluge::ui::scenes::deluge_profile().text_or_digits(node.title, scratch)};
}

} // namespace

// clang-format off
describe menu_settings_presents("scenes::menu::nodes -- the last custom items' present members", ${
	it("the title-only items present their node's title", _ {
		english();
		const MenuState state = focused_on(nodes::midi_devices);
		const std::string want = title_of(nodes::midi_devices);
		deluge::ui::shell::TextScratch s;
		expect(std::string{nodes::kStartStemExportItem.present(state, s)}).to_equal(want);
		expect(std::string{nodes::kAudioSourceItem.present(state, s)}).to_equal(want);
		expect(std::string{nodes::kEditClipName.present(state, s)}).to_equal(want);
		expect(std::string{nodes::kPending.present(state, s)}).to_equal(want);
	});

	it("the sample scene item presents its node's title", _ {
		english();
		const MenuState state = focused_on(nodes::midi_devices);
		deluge::ui::shell::TextScratch s;
		expect(std::string{nodes::kFile0Selector.present(state, s)}).to_equal(title_of(nodes::midi_devices));
	});

	it("the perform editor presents its three modes, the cursor and its node's title", _ {
		english();
		MenuState state = focused_on(nodes::midi_devices);
		state.list[0].cursor = 2;
		nodes::OptionWords words;
		const deluge::ui::views::oled::MenuEnum m = nodes::kPerformEditorItem.present(state, words);
		expect(std::string{m.title}).to_equal(title_of(nodes::midi_devices));
		expect(m.index).to_equal(2);
		const std::array<std::string_view, 3> names = nodes::PerformEditorItem::option_names();
		expect(m.names.size()).to_equal(size_t{3});
		for (size_t i = 0; i < 3 && i < m.names.size(); i++) {
			expect(std::string{m.names[i]}).to_equal(std::string{names[i]});
		}
	});

	it("the scale list presents every preset scale with its box, accelerating", _ {
		english();
		const MenuState state = focused_on(nodes::midi_devices);
		const MenuContext ctx{};
		nodes::ScaleRows rows;
		const deluge::ui::views::oled::MenuList m = nodes::kDefaultActiveScalesItem.present(ctx, state, rows);
		expect(std::string{m.title}).to_equal(title_of(nodes::midi_devices));
		expect(m.accelerate).to_be_true();
		expect(m.rows.size()).to_equal(static_cast<size_t>(deluge::test::preset_count()));
		for (size_t i = 0; i < m.rows.size(); i++) {
			expect(std::string{m.rows[i].label}).to_equal(std::string{deluge::test::preset_name(i)});
			const deluge::ui::gfx::oled::Icon* want = nodes::kDefaultActiveScalesItem.is_disabled(ctx, i)
			                                              ? &deluge::ui::gfx::oled::icons::uncheckedBox
			                                              : &deluge::ui::gfx::oled::icons::checkedBox;
			expect(m.rows[i].icon).to_equal(want);
			expect(m.rows[i].selectable).to_be_true();
		}
	});

	it("the clip name page draws nothing at depth 0", _ {
		english();
		const MenuState state = focused_on(nodes::midi_devices);
		MenuState mutable_state = state;
		deluge::ui::test::Rig48 rig;
		deluge::ui::test::Rig48 blank;
		(void)nodes::kEditClipName.draw(rig.frame, MenuContext{}, mutable_state);
		expect(rig.pbm()).to_equal(blank.pbm());
	});
});

describe menu_settings_readouts("scenes::menu::nodes -- the readouts' and the record source's present members", ${
	using deluge::ui::scenes::bind::test::FakeHost;

	it("the firmware page presents the build's version, and nothing with no UI port", _ {
		english();
		FakeHost host;
		MenuContext ctx{};
		ctx.ports = host.ports();
		const MenuState state = focused_on(nodes::firmware_version);
		nodes::ReadoutText text;
		const deluge::ui::views::oled::MenuReadout m = nodes::kFirmwareVersionItem.present(ctx, state, text);
		expect(std::string{m.title}).to_equal(title_of(nodes::firmware_version));
		expect(std::string{m.text}).to_equal(std::string{host.ui.firmware});
		nodes::ReadoutText none;
		expect(std::string{nodes::kFirmwareVersionItem.present(MenuContext{}, state, none).text}).to_equal(std::string{});
	});

	it("the battery page presents the level, FULL at the top, and CHG once a rise is seen across the check", _ {
		english();
		FakeHost host;
		MenuContext ctx{};
		ctx.ports = host.ports();
		MenuState state = focused_on(nodes::battery_level);

		host.ui.battery_mv = 4200;
		nodes::ReadoutText full;
		expect(std::string{nodes::kBatteryLevelItem.present(ctx, state, full).text})
		    .to_equal(std::string{"100% (4200mV) FULL"});

		// The charge check runs in the draw: a baseline, then a rise of more than 5 mV two seconds on.
		host.ui.battery_mv = 3470;
		deluge::ui::test::Rig48 first;
		first.begin_tick(100000);
		(void)nodes::kBatteryLevelItem.draw(first.frame, ctx, state);
		host.ui.battery_mv = 3480;
		deluge::ui::test::Rig48 second;
		second.begin_tick(102000);
		(void)nodes::kBatteryLevelItem.draw(second.frame, ctx, state);
		expect(second.gate.next_deadline()).to_equal(std::optional<uint32_t>{102500});
		nodes::ReadoutText charging;
		expect(std::string{nodes::kBatteryLevelItem.present(ctx, state, charging).text})
		    .to_equal(std::string{"55% (3480mV) CHG"});
		host.ui.battery_mv = 4184; // 99%: FULL wins over CHG, the charge check still saying it rises
		nodes::ReadoutText nearly;
		expect(std::string{nodes::kBatteryLevelItem.present(ctx, state, nearly).text})
		    .to_equal(std::string{"99% (4184mV) FULL"});

		host.ui.battery_mv = 2600;
		deluge::ui::test::Rig48 third;
		third.begin_tick(104000);
		(void)nodes::kBatteryLevelItem.draw(third.frame, ctx, state);
		nodes::ReadoutText empty;
		expect(std::string{nodes::kBatteryLevelItem.present(ctx, state, empty).text})
		    .to_equal(std::string{"0% (2600mV)"});
	});

	it("the record source presents the cursor's track's type, and No track where it cannot record", _ {
		english();
		FakeHost host;
		host.tracks.track_list = {{.output_id = 1, .kind = deluge::project::TrackKind::AUDIO},
		                          {.output_id = 2, .kind = deluge::project::TrackKind::SYNTH}};
		MenuContext ctx{};
		ctx.ports = host.ports();
		ctx.addresses.track = deluge::project::TrackAddress{1};
		MenuState state = focused_on(nodes::midi_devices);

		state.list[0].cursor = 1;
		nodes::OutputText text;
		const deluge::ui::views::oled::MenuOutputSource synth = nodes::kSpecificOutputSelector.present(ctx, state, text);
		expect(synth.has_track).to_be_true();
		expect(std::string{synth.type}).to_equal(std::string{"Synth"});
		expect(std::string{synth.title}).to_equal(title_of(nodes::midi_devices));

		state.list[0].cursor = 0; // the audio track itself
		nodes::OutputText none;
		const deluge::ui::views::oled::MenuOutputSource own = nodes::kSpecificOutputSelector.present(ctx, state, none);
		expect(own.has_track).to_be_false();
		expect(std::string{own.empty}).to_equal(std::string{"No track"});
	});

	it("the record source names another audio track Audio Player whatever its mode, as main's selector does", _ {
		english();
		FakeHost host;
		host.tracks.track_list = {{.output_id = 1, .kind = deluge::project::TrackKind::AUDIO},
		                          {.output_id = 2,
		                           .kind = deluge::project::TrackKind::AUDIO,
		                           .kind_detail = deluge::project::AudioMode::Looper}};
		MenuContext ctx{};
		ctx.ports = host.ports();
		ctx.addresses.track = deluge::project::TrackAddress{1};
		MenuState state = focused_on(nodes::midi_devices);

		state.list[0].cursor = 1;
		nodes::OutputText text;
		const deluge::ui::views::oled::MenuOutputSource looper = nodes::kSpecificOutputSelector.present(ctx, state, text);
		expect(std::string{looper.type}).to_equal(std::string{"Audio Player"});
	});
});
// clang-format on

DELUGE_SPEC(menu_settings_pages_spec, menu_settings_presents, menu_settings_readouts)
