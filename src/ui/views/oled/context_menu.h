#pragma once
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/popup.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

/// @file
/// @brief A context menu's window: its heading, its options with one selected, and an optional line under them.

namespace deluge::ui::views::oled {

/// @brief What one context menu's window shows, every word finished.
struct ContextMenuWindow {
	std::string_view heading;                  ///< The window's heading.
	std::span<const std::string_view> options; ///< The options shown, in order.
	uint8_t selected = 0;                      ///< The selected option, an index into `options`.
	uint8_t first = 0;                         ///< The first visible row, an index into `options`.
	std::optional<std::string_view> footer;    ///< The line under the rows, or none.
	/// How the footer is drawn: pointed at by an arrow, or plain under the heading's column.
	widgets::oled::OptionFooter footer_style = widgets::oled::OptionFooter::Pointed;
};

/// @brief What the window claimed this frame: the two presses a context menu answers.
struct ContextMenuInput {
	bool accept = false; ///< The select press.
	bool back = false;   ///< BACK.
	[[nodiscard]] bool operator==(const ContextMenuInput&) const = default;
};

/// @brief The window on the whole panel, through `option_window`, claiming the select press and BACK. It acts on
///        neither: the caller decides what each means. A turn is the caller's, which moves `selected` before the call.
/// @param f The root frame; the window is drawn on its panel frame, from the panel's own top.
/// @param w What the window shows.
/// @param row The selected row's side scroller, kept by the caller across frames.
/// @param footer The footer's side scroller, kept by the caller across frames.
/// @return The presses claimed this frame.
[[nodiscard]] ContextMenuInput context_menu(widgets::oled::OledFrame& f, const ContextMenuWindow& w,
                                            widgets::core::ScrollText& row, widgets::core::ScrollText& footer);

} // namespace deluge::ui::views::oled
