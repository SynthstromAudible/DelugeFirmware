#pragma once

/// @file
/// @brief The menu's OLED rendering, and the input claims it makes -- stated here twice, once as the render reads
///        and once as `owned_input` predicts it, so the two stay in one file.

#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/present.h"
#include "ui/widgets/core/frame_context.h"

namespace deluge::ui::scenes::menu {

/// @brief The inputs the render claims for @p st's focused node: the `render_*` function it dispatches to, answered
///        before it runs. `MenuScene::owns` reads it.
deluge::ui::widgets::core::InputClaims owned_input(const MenuContext& ctx, const MenuState& st);

/// @brief Draws the focused node and consumes its input the toolkit way -- a widget claims what it owns while it is
///        drawn -- recording what it observed in `MenuState::tick` for `after_render`.
class MenuView {
public:
	/// @brief Draw @p node, which is `focused()` and is a custom item (`MenuScene::draw_screen`
	///        draws the rest), and record this tick's observations.
	void render(MenuCore core, deluge::ui::widgets::oled::OledFrame& f, const Node& node);
};

} // namespace deluge::ui::scenes::menu
