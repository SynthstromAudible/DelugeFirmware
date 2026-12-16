#pragma once
#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/column_drawings.h"
#include "ui/widgets/oled/columns.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/value_steps.h"
#include "ui/widgets/oled/values.h"

#include <cstdint>
#include <span>
#include <string_view>

/// @file
/// @brief The menu's screens, one view per page kind: the vertical list and each value editor.
///
/// Every word arrives finished (formatted and localised by the menu's present functions); a view formats nothing.
/// The UI-state input a screen owns (the list's cursor, the select press, the decimal's blink) is claimed through the
/// widgets it calls and returned as their `Response`; the value turn is the scene's, applied before the struct is
/// filled, so no view here reads it.

namespace deluge::ui::views::oled {

/// @brief A page's title alone: the screen of a page kind with no view of its own yet. Reads no input.
void menu_title(widgets::oled::OledFrame& f, std::string_view title);

/// @brief A vertical menu page: its title and its rows.
struct MenuList {
	std::string_view title;
	std::span<const widgets::oled::ListRow> rows;
	/// SHIFT moves the cursor five rows a detent (`list`'s `accelerate`): a bespoke list whose legacy item takes the
	/// select turn as a value item does (`PatchCables`, `SourceSelection`).
	bool accelerate = false;
	/// A select press on an empty list reports `entered`: legacy's "there were no items" arm, which goes up a level.
	bool empty_press_enters = false;
};

/// @brief `Submenu::drawPixelsForOled`: the title, then `list` in `menu_rect`, which walks @p state's cursor with the
///        select turn and reports `entered` on a press, claiming both.
widgets::core::Response menu_list(widgets::oled::OledFrame& f, const MenuList& m, widgets::core::ListState& state,
                                  widgets::core::ScrollText& scroll);

/// @brief A horizontal page drawn whole in place of its columns -- legacy's `renderMenuItems` overrides -- as the
/// values
///        its graph shows.
struct MenuPage {
	enum class Kind : uint8_t { None, Envelope, Eq };
	Kind kind = Kind::None;
	/// `EnvelopeMenu`'s graph.
	widgets::oled::EnvelopeGraph envelope{};
	/// `EqMenu`'s graph: each handle's position, 0..1.
	struct Eq {
		float bass = 0.f, treble = 0.f, bass_freq = 0.f, treble_freq = 0.f;
	} eq{};
	/// The focused column, numbered among the page's own.
	int32_t focused = 0;
};

/// @brief A whole-page drawing: `envelope_graph` or `eq_graph` with @p m's focused handle; nothing for `Kind::None`.
void menu_page(widgets::oled::OledFrame& f, const MenuPage& m);

/// @brief A horizontal page: its title, its columns (each drawn by a widget over data the present step filled) and, for
///        a member drawn whole, its page drawing.
struct MenuColumns {
	std::string_view title;
	std::span<const widgets::oled::Column> cols;
	MenuPage page{};
};

/// @brief What a horizontal page's input did: the columns' own `Response` (focus moved, a submenu column entered),
///        and whether a select press landed on a value column, which `columns` leaves to its caller.
struct MenuColumnsResponse {
	widgets::core::Response page;
	bool value_press = false;
};

/// @brief `HorizontalMenu::renderMenuItems`: `columns` over the whole panel, which owns its title band and moves focus
///        with the horizontal encoder; then a press on a value column (`Submenu::selectButtonPress` forwarding to the
///        focused item), read on the same frame so the claim is idempotent.
MenuColumnsResponse menu_columns(widgets::oled::OledFrame& f, const MenuColumns& m, widgets::core::ColumnsState& state);

/// @brief An integer's number screen: the value after this tick's turn and how it is drawn.
struct MenuInt {
	std::string_view title;
	int32_t value = 0;
	widgets::oled::Range range{0, 0, 1};
	widgets::oled::IntLook look{};
	/// The item's own screen in place of the digits (`MidiFollowChannel`'s), drawn when `has_lines`.
	bool has_lines = false;
	widgets::oled::IntLines lines{};
};

/// @brief `Integer::drawPixelsForOled` and its overrides: the title, then `show_int` over the whole panel.
/// @param scroll The side-scroll state of the item's own lines' scrolling row.
/// @return `entered` on a select press.
widgets::core::Response menu_int(widgets::oled::OledFrame& f, const MenuInt& m, widgets::core::ScrollText& scroll);

/// @brief A decimal's number screen.
struct MenuDecimal {
	std::string_view title;
	int32_t value = 0;
	uint8_t places = 0;
	int8_t edit_pos = 0;
	/// What this tick's input moved, for the cursor's blink.
	widgets::oled::DecimalTick tick{};
	/// A named value's word in place of the digits (`cv::Volts`' Hz/V, `RetriggerPhase`'s OFF); empty for digits.
	std::string_view word;
};

/// @brief `Decimal::drawPixelsForOled`: the title, then `show_decimal` over the whole panel.
/// @param blink The cursor's blink phase: the scene's.
/// @return `entered` on a select press.
widgets::core::Response menu_decimal(widgets::oled::OledFrame& f, const MenuDecimal& m, widgets::core::Blink& blink);

/// @brief An enumeration's page: its title, the staged option and every option's name.
struct MenuEnum {
	std::string_view title;
	int32_t index = 0;
	std::span<const std::string_view> names;
};

/// @brief `Enumeration::drawPixelsForOled`: the title, then `show_enum` in `menu_rect`, which publishes the window into
///        @p state and reports a press.
widgets::core::Response menu_enum(widgets::oled::OledFrame& f, const MenuEnum& m, widgets::core::ListState& state,
                                  widgets::core::ScrollText& scroll);

/// @brief A toggle's page: its title, the staged value and the two rows' words.
struct MenuToggle {
	std::string_view title;
	bool value = false;
	std::string_view off;
	std::string_view on;
};

/// @brief `Toggle::drawPixelsForOled`: the title, then `show_toggle` in `menu_rect`.
widgets::core::Response menu_toggle(widgets::oled::OledFrame& f, const MenuToggle& m,
                                    widgets::core::ScrollText& scroll);

/// @brief A range's screen: its title and, when the node has a spelling, its two ends spelled and the edge being
///        edited.
struct MenuRange {
	std::string_view title;
	/// False for a range with no spelling: the title alone is drawn and no press read.
	bool has_ends = false;
	widgets::oled::RangeEdge edge = widgets::oled::RangeEdge::Off;
	std::string_view lower;
	/// Empty when the ends are equal and no edge is selected (`mayShowJustOne`).
	std::string_view upper;
};

/// @brief `Range::drawPixelsForOled`: the title, then `show_range` over the whole panel.
widgets::core::Response menu_range(widgets::oled::OledFrame& f, const MenuRange& m);

/// @brief A sync level's screen: its title and the value's name.
struct MenuSyncLevel {
	std::string_view title;
	std::string_view name; ///< OFF at zero, else the note length.
};

/// @brief `SyncLevel::drawPixelsForOled`: the title, then @p m's name centred in the Big face at `kSyncValueY`.
/// @return `entered` on a select press.
widgets::core::Response menu_sync_level(widgets::oled::OledFrame& f, const MenuSyncLevel& m);

} // namespace deluge::ui::views::oled
