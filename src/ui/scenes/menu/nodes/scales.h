#pragma once

/// @file
/// @brief `ActiveScalesItem` -- the two preset-scale checklists.
///
/// Mirrors main's `deluge::gui::menu_item::ActiveScaleMenu` (`origin/main:src/deluge/gui/menu_item/active_scales.h`),
/// which main instantiates twice (`origin/main:src/deluge/gui/ui/menus.cpp`):
///
// clang-format off
/// | node | legacy global | `ActiveScaleMenu::Kind` | the bitset it edits |
/// |---|---|---|---|
/// | `default_active_scale` | `defaultActiveScaleMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `DEFAULT` | the device's `defaults/scales/disabled/<i>` rows (`FlashStorage::defaultDisabledScales`) |
/// | `active_scales` | `activeScaleMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `SONG` | `currentSong->disabledPresetScales` (`Song::disabledPresetScales`) |
// clang-format on
///
/// One row per built-in preset (`music::built_in_scales()`), in menu order,
/// labelled with its name, each carrying a checked or unchecked box. The select
/// press toggles the row's bit and stays put; there is nothing to navigate into.
///
/// ## Why this needs no new widget
///
/// `ActiveScaleMenu::drawSubmenuItemsForOled` (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`) says so
/// itself: its own comment is "adapted from submenu.cpp & toggle.cpp". It is `Submenu::drawSubmenuItemsForOled` with a
/// checkbox in place of the arrow, and `ui::widgets::oled::list` already ports that renderer -- same label origin
/// (`style.inset_x` == `kTextSpacingX`), same icon x (`rect.right() - kSubmenuIconSpacingX - 3`,
/// `ui/widgets/oled/list.cpp` against `MenuItem::getSubmenuItemTypeRenderIconStart` in
/// `origin/main:src/deluge/gui/menu_item/menu_item.h`), same label shortening (`4 + kSubmenuIconSpacingX + 3`,
/// `ui/widgets/oled/list.cpp` against `MenuItem::getSubmenuItemTypeRenderLength` in
/// `origin/main:src/deluge/gui/menu_item/menu_item.h`), same `invertLeftEdgeForMenuHighlighting` highlight, same side
/// scroller on the focused row. So this item composes `list` and hands it `icons::checkedBox` / `icons::uncheckedBox`,
/// which is the same thing `ContextMenuScene` could *not* do and had to grow `option_window` for.
///
/// The windowing agrees too, and that is worth stating because it looks like it might not.
/// `ActiveScaleMenu::drawPixelsForOled` builds its three-row window by hand -- row 0 at the top of the list, row 2 at
/// the bottom, row 1 everywhere in between -- and `list_window_start` (`ui/widgets/oled/list.h`) derives exactly that
/// from "keep the cursor near the middle as the ends allow" for a three-row window. On the 64-row panel
/// `style.menu_rows` is five and the port shows five, where legacy's hand-built vector is `kOLEDMenuNumOptionsVisible`
/// (3, `static_assert`ed at `SourceSelection::drawPixelsForOled` in
/// `origin/main:src/deluge/gui/menu_item/source_selection.cpp`) whatever the panel; that is the same
/// let-the-widget-own-the-window simplification `MidiDevicesItem` and `MultiRangeItem` already make
/// (`nodes/dynamic.h`), and it only differs on a panel geometry no shipped device has.
///
/// ## The cursor
///
/// Legacy's `currentPos` is a mutable member of the menu item, so it survives leaving the page and
/// coming back, and `beginSession` deliberately does **not** reset it (it only calls `readValueAgain`, a redraw).
/// A `CustomItem` here is `const`, so the cursor lives in `MenuState::list[depth]` -- which survives
/// the same round trip, because the scene keeps one per depth and both of these nodes are always at
/// the same depth (a direct child of their own root). The one case the two spellings could diverge
/// is a visit that arrives at a *different* depth, which no path in the tree produces.
///
/// ## The write
///
/// `ActiveScaleMenu::selectButtonPress` flips the bit and returns `NO_NAVIGATION`. A `CustomItem::render`
/// may not touch the model (`menu_scene.h`), so the render records the press through
/// `MenuTick::value_changed`/`value_node` and `commit()` performs the flip -- the same split the
/// three patch-cable pages use, and the one place in the scene where a write is allowed.

#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"

#include "music/scales.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/list.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace deluge::ui::scenes::menu::nodes {

/// @brief Which bitset an `ActiveScalesItem` edits -- legacy's `ActiveScaleMenu::Kind`
///        (`origin/main:src/deluge/gui/menu_item/active_scales.h`).
enum class ScaleSet : uint8_t {
	/// `currentSong->disabledPresetScales` (`ActiveScaleMenu::isDisabled` in
	/// `origin/main:src/deluge/gui/menu_item/active_scales.cpp`, `ActiveScaleMenu::setDisabled`).
	Song,
	/// The device's `defaults/scales/disabled/<i>` rows, through the context's device port; the host keeps them in
	/// `FlashStorage::defaultDisabledScales`.
	Default,
};

/// @brief The scale list's page (`views::oled::MenuList`): the title's fallback digits and one row per preset scale,
///        kept by `ActiveScalesItem::draw` for as long as the view call.
struct ScaleRows {
	deluge::ui::shell::TextScratch title{};
	std::array<deluge::ui::widgets::oled::ListRow, deluge::music::kBuiltInScaleDefs.size()> rows{};
};

/// @brief One preset-scale checklist.
class ActiveScalesItem final : public CustomItem {
public:
	explicit ActiveScalesItem(ScaleSet set) : set_{set} {}

	/// @brief The page: its node's title and one row per preset scale, its box checked unless the scale is disabled
	///        (`ActiveScaleMenu::drawPixelsForOled`), the cursor moving five a click under SHIFT.
	deluge::ui::views::oled::MenuList present(const MenuContext& ctx, const MenuState& state, ScaleRows& rows) const;
	deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext& ctx,
	                                         MenuState& state) const override;
	deluge::ui::widgets::core::InputClaims owned_input(const MenuContext& /*ctx*/,
	                                                   const MenuState& /*state*/) const override {
		return kListInput;
	}
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ui_ctx, const MenuContext& ctx,
	                                 MenuState& state) const override;
	bool commit(const MenuContext& ctx, MenuState& state) const override;

	/// @brief Which bitset this item edits. Exposed so a spec can assert the two-item mapping by
	///        identity rather than re-deriving it.
	ScaleSet set() const { return set_; }

	/// @brief Is scale @p index currently *disabled*? `ActiveScaleMenu::isDisabled`
	///        (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`), including its "no song, nothing is disabled"
	///        arm.
	bool is_disabled(const MenuContext& ctx, size_t index) const;
	/// @brief `ActiveScaleMenu::setDisabled` (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`). A null song is
	///        a no-op, exactly as legacy's `else if (currentSong)` makes it.
	void set_disabled(const MenuContext& ctx, size_t index, bool value) const;

private:
	ScaleSet set_;
};

/// @name The two instances. `inline const`, like every other real `CustomItem` here.
/// @{
inline const ActiveScalesItem kSongActiveScalesItem{ScaleSet::Song};
inline const ActiveScalesItem kDefaultActiveScalesItem{ScaleSet::Default};
/// @}

/// @brief The preset scales' names, the rows both pages draw, in their order (`with_value_names`).
size_t preset_scale_names(const MenuContext& ctx, std::span<std::string_view> out);

} // namespace deluge::ui::scenes::menu::nodes
