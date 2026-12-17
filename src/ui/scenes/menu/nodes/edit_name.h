#pragma once

/// @brief `EditNameItem` -- the `CustomItem` behind the three name-editor menu items, and the one
///        that opens `rename::RenameScene`.
///
/// Mirrors main's `deluge::gui::menu_item::EditName` (`origin/main:src/deluge/gui/menu_item/edit_name.h`), which is a
/// `MenuItem` whose entire body is a `beginSession` override: it points the right `RenameUI` at the
/// right model object and calls `openUI()` on it. `CustomItem::on_focus` is `beginSession`
/// (`node.h`), so that is where this does the same thing -- except that a scene may not touch the
/// stack itself, so instead of opening a UI it records the push in `MenuWalkState::pending_scene` and
/// `MenuScene::after_render` turns it into an `Action`.
///
/// Legacy's `soundEditor.shouldGoUpOneLevelOnBegin = true` (`origin/main:src/deluge/gui/menu_item/edit_name.cpp`
/// `EditName::beginSession`), which makes the menu step back out of the item when the rename UI closes
/// (`SoundEditor::focusRegained`, `origin/main:src/deluge/gui/ui/sound_editor.cpp`), is
/// `MenuWalkState::go_up_on_resume` -- set by the same `after_render` arm, read by `MenuScene::on_resume`.
///
/// @note Legacy also calls `instrumentClipView.cancelAllAuditioning()` on the way
///       (`origin/main:src/deluge/gui/menu_item/edit_name.cpp` `EditName::beginSession`) when the clip is an instrument
///       clip. That is a `gui/` view's own state, which this layer may not reach; it belongs to whichever scene owns
///       the clip view.

#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/response.h"

#include <cstdint>
#include <string_view>

namespace deluge::ui::scenes::menu::nodes {

/// @brief One menu item that opens the rename editor on a named target.
///
/// Not a placeholder (`is_placeholder()` keeps its `false` default): this is the finished item, and
/// `validate_tree` should stop reporting these three nodes.
class EditNameItem final : public CustomItem {
public:
	/// @param target The `rename::TargetId` this item opens, as the plain `uint16_t` a `SceneId`
	///               carries. Spelled as a number rather than the enum so this header does not have
	///               to pull `ui/scenes/rename/` into every table that names an item.
	explicit EditNameItem(uint16_t target) : target_{target} {}

	/// @brief The page's title, the node's: the whole of what its page shows.
	std::string_view present(const MenuState& state, deluge::ui::shell::TextScratch& scratch) const {
		return node_title(state, scratch);
	}
	deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext& ctx,
	                                         MenuState& state) const override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ui_ctx, const MenuContext& ctx,
	                                 MenuState& state) const override;
	void on_focus(const MenuContext& ctx, MenuState& state) const override;

private:
	uint16_t target_;
};

/// @name The three instances, one per reachable `rename::TargetId`.
///
/// Not `constexpr` (they have a vtable), but their *addresses* are constant expressions, which is
/// all `custom()` needs -- exactly the spelling `nodes::kPending` uses.
/// @{
inline const EditNameItem kEditClipName{0};   ///< `rename::TargetId::Clip`
inline const EditNameItem kEditOutputName{1}; ///< `rename::TargetId::Output`
inline const EditNameItem kEditDrumName{2};   ///< `rename::TargetId::Drum`
/// @}

} // namespace deluge::ui::scenes::menu::nodes
