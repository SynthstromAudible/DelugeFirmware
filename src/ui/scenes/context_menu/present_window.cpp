#include "ui/scenes/context_menu/present_window.h"

#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/profile.h"

import std.compat;
import deluge.ui.views.oled.context_menu;
import deluge.ui.shell.profile;

namespace deluge::ui::scenes::context_menu {

deluge::ui::views::oled::ContextMenuWindow present_window(const Descriptor& d, const menu::MenuContext& ctx,
                                                          std::span<const uint8_t> available, Selection sel,
                                                          WindowText& text) {
	const deluge::ui::shell::BoardProfile& profile = deluge_profile();
	const std::size_t n = std::min(available.size(), text.option_views.size());
	for (std::size_t i = 0; i < n; i++) {
		const uint8_t option = available[i];
		text.option_views[i] = option < d.options.size()
		                           ? profile.text_or_digits(std::to_underlying(d.options[option]), text.options[i])
		                           : std::string_view{};
	}
	return {
	    .heading = profile.text_or_digits(std::to_underlying(d.title), text.heading),
	    .options = std::span<const std::string_view>{text.option_views.data(), n},
	    .selected = sel.option,
	    .first = sel.scroll,
	    .footer = d.footer != nullptr ? d.footer(ctx, std::span{text.footer}) : std::nullopt,
	    .footer_style = d.footer_style,
	};
}

} // namespace deluge::ui::scenes::context_menu
