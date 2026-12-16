/// @file
/// @brief The patch-cable list and source picker (`menu/nodes/patch_cables.cpp`) over an empty context: with nothing to
///        list, a select press goes up a level, as legacy's "there were no items" arm.

#include "gui/l10n/l10n.h"
#include "gui/l10n/language.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/patch_cables.h"
#include "ui/scenes/menu/nodes/sound_root.h"

#include "fakes.h"
#include "ui/widgets/core/response.h"
#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::MenuState;

namespace nodes = deluge::ui::scenes::menu::nodes;

// clang-format off
describe menu_patch_cables_empty("scenes::menu::nodes -- the patch-cable lists, empty", ${
	it("goes up a level on a press over an empty cable list", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		deluge::ui::test::Rig48 rig;
		MenuState state{};
		state.path[0] = &nodes::patch_cables;
		rig.begin_tick(0);
		rig.input.select_pressed = true;
		const deluge::ui::widgets::core::Response resp = nodes::kPatchCablesItem.draw(rig.frame, MenuContext{}, state);
		expect(resp.entered).to_be_true();
	});

	it("reports no press when nothing was pressed over an empty cable list", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		deluge::ui::test::Rig48 rig;
		MenuState state{};
		state.path[0] = &nodes::patch_cables;
		rig.begin_tick(0);
		const deluge::ui::widgets::core::Response resp = nodes::kPatchCablesItem.draw(rig.frame, MenuContext{}, state);
		expect(resp.entered).to_be_false();
	});

	it("goes up a level on a press over an empty source list", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		deluge::ui::test::Rig48 rig;
		MenuState state{};
		state.path[0] = &nodes::source_selection_regular;
		rig.begin_tick(0);
		rig.input.select_pressed = true;
		const deluge::ui::widgets::core::Response resp =
		    nodes::source_selection_regular.custom->draw(rig.frame, MenuContext{}, state);
		expect(resp.entered).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(menu_patch_cables_spec, menu_patch_cables_empty)
