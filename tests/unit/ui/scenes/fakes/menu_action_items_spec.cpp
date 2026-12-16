/// @file
/// @brief The menu's verb items (`menu/nodes/actions.cpp`) over the UI fake: a verb asks for its action when it is
///        entered, and the performance editor's page opens on the mode the UI port answers.

#include "gui/l10n/l10n.h"
#include "gui/l10n/language.h"
#include "ui/scenes/bind/ports/ui_facts.h"
#include "ui/scenes/menu/action.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/actions.h"

#include "fakes.h"
#include "ui/widgets/core/response.h"
#include "unit/ui/widgets/support/frames.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::ui::scenes::bind::PerformanceEditing;
using deluge::ui::scenes::bind::test::FakeHost;
using deluge::ui::scenes::menu::MenuAction;
using deluge::ui::scenes::menu::MenuActionRequest;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::MenuState;

namespace nodes = deluge::ui::scenes::menu::nodes;

// clang-format off
describe menu_action_items("scenes::menu::nodes -- the verb items", ${
	it("asks for its action when entered", _ {
		MenuState state{};
		nodes::kSetClipLengthItem.on_focus(MenuContext{}, state);
		expect(state.walk.pending_action.action).to_equal(MenuAction::SetClipLengthToSampleLength);
	});

	it("opens the performance editor on the mode the UI port answers, and on Disabled with no port", _ {
		FakeHost host;
		host.ui.performance = PerformanceEditing::Param;
		MenuContext ctx{};
		ctx.ports = host.ports();
		MenuState state{};
		nodes::kPerformEditorItem.on_focus(ctx, state);
		expect(int32_t{state.list[0].cursor}).to_equal(static_cast<int32_t>(PerformanceEditing::Param));

		nodes::kPerformEditorItem.on_focus(MenuContext{}, state);
		expect(int32_t{state.list[0].cursor}).to_equal(static_cast<int32_t>(PerformanceEditing::Disabled));
	});

	it("still takes its turn and its press while it draws: a turn moves the mode, a press opens the editor in it", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		deluge::ui::test::Rig48 rig;
		MenuState state{};
		nodes::kPerformEditorItem.on_focus(MenuContext{}, state);
		rig.begin_tick(0);
		rig.input.turn = 1;
		nodes::kPerformEditorItem.draw(rig.frame, MenuContext{}, state);
		expect(int32_t{state.list[0].cursor}).to_equal(static_cast<int32_t>(PerformanceEditing::Value));
		expect(rig.ctx.claims.turn).to_be_true();

		rig.begin_tick(20);
		rig.input.turn = 0;
		rig.input.select_pressed = true;
		const deluge::ui::widgets::core::Response resp = nodes::kPerformEditorItem.draw(rig.frame, MenuContext{}, state);
		expect(state.walk.pending_action.action).to_equal(MenuAction::OpenPerformanceView);
		expect(int32_t{state.walk.pending_action.arg}).to_equal(static_cast<int32_t>(PerformanceEditing::Value));
		expect(state.tick.render_resp.entered).to_be_false();
		expect(resp.entered).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(menu_action_items_spec, menu_action_items)
