#pragma once

/// @file
/// @brief The context menu's present step: a descriptor and its selection, as the window the view draws.

#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/context_menu.h"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace deluge::ui::scenes::context_menu {

/// @brief The words one window is drawn from; the views `present_window` returns point into it, so it outlives the
///        view call.
struct WindowText {
	deluge::ui::shell::TextScratch heading;
	std::array<deluge::ui::shell::TextScratch, kMaxOptions> options;
	std::array<std::string_view, kMaxOptions> option_views;
	std::array<char, kFooterScratch> footer;
};

/// @brief The window @p d shows: its heading, the available options in order with the selected one, and the footer.
/// @param d The descriptor.
/// @param ctx What its hooks read.
/// @param available The available options, as indexes into `d.options`, in order.
/// @param sel The selection, over @p available.
/// @param text The words' storage.
/// @return The window, its views pointing into @p text and the descriptor's own strings.
[[nodiscard]] deluge::ui::views::oled::ContextMenuWindow present_window(const Descriptor& d,
                                                                        const menu::MenuContext& ctx,
                                                                        std::span<const uint8_t> available,
                                                                        Selection sel, WindowText& text);

} // namespace deluge::ui::scenes::context_menu
