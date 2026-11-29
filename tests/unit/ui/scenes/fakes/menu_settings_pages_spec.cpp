/// @file
/// @brief The menu's last custom items drawn through present members (`menu/nodes/{actions,context_menu_items,sample,
///        edit_name,sound_osc,scales}.cpp`): each presents what its page shows, from its state and context alone.

#include "gui/l10n/l10n.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/actions.h"
#include "ui/scenes/menu/nodes/context_menu_items.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/nodes/edit_name.h"
#include "ui/scenes/menu/nodes/sample.h"
#include "ui/scenes/menu/nodes/scales.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/profile.h"

#include "music/preset_scales.h"
#include "ui/gfx/oled/icons.h"

#include "fakes.h"
#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"

#include <cstdint>
#include <string>
#include <string_view>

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
		expect(m.rows.size()).to_equal(static_cast<size_t>(deluge::music::NUM_PRESET_SCALES));
		for (size_t i = 0; i < m.rows.size(); i++) {
			expect(std::string{m.rows[i].label}).to_equal(std::string{deluge::music::scalelikeNames[i]});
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
// clang-format on

DELUGE_SPEC(menu_settings_pages_spec, menu_settings_presents)
