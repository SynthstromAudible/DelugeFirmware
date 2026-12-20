#pragma once

/// @file
/// @brief `ContextMenuItem` -- the one `CustomItem` behind every menu item whose select press opens
///        `context_menu::ContextMenuScene`.
///
// clang-format off
/// | node | legacy item | legacy context menu | `DescriptorId` |
/// |---|---|---|---|
/// | `kResetParamValues` | #5425's `menu_item::ResetParamValues` (upstream PR 5425 at 9bdd98940) | `context_menu::reset_param_values` | `ResetParamValues` |
/// | `reset_flash` .. `reset_all` | `reset_settings::Reset` (`origin/main:src/deluge/gui/menu_item/reset_settings/reset.h`) | `context_menu::resetSettings` | `ResetFlash` .. `ResetAll` |
/// | `audio_source_selector` | `audio_clip::AudioSourceSelector` (`origin/main:src/deluge/gui/menu_item/audio_clip/audio_source_selector.h`) | `context_menu::audioInputSelector` | `AudioSource` |
// clang-format on
///
/// Both legacy classes are the same three statements -- point the context menu at what it acts on,
/// `setupAndCheckAvailability()`, `openUI()` -- and both return `NO_NAVIGATION`. `CustomItem::on_focus`
/// IS `beginSession` (`node.h`), so that is where this does the same thing, except that a scene may
/// not touch the `Shell` stack itself: it records the push in `MenuWalkState::pending_scene` and
/// `MenuScene::after_render` turns it into an `Action`. `EditNameItem` (`nodes/edit_name.h`) has the
/// identical shape for `rename::RenameScene`.
///
/// @note **One class serves the five reset items and the `audio_source_selector` item.** The sixth
///       descriptor (`audio_source_selector`) is declared in `roots.h`, which `nodes/settings.h` includes
///       rather than the other way round, so the class lives where both can see it. One class and
///       six instances beats two identical classes in two headers.
///
/// @note Spelled with a plain `uint16_t` rather than `context_menu::DescriptorId`, for the same
///       reason `EditNameItem::target_` is a `uint16_t` rather than a `rename::TargetId`: a
///       `SceneId::arg` carries a `uint16_t`, and this header should not have to pull
///       `ui/scenes/context_menu/` into every table that names an item. The numbering is pinned by
///       `static_assert` in the one translation unit that sees both (`context_menu_items.cpp`).

#include "gui/l10n/strings.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/response.h"

import std.compat;

namespace deluge::ui::scenes::menu::nodes {

/// @brief One menu item that opens a context menu on a named descriptor.
class ContextMenuItem final : public CustomItem {
public:
	/// @param descriptor_id The `context_menu::DescriptorId` this item opens, as the plain
	///                      `uint16_t` a `SceneId` carries.
	/// @param from_list     Whether a press on its row opens the context menu over the list (`opens_from_list`),
	///                      rather than entering the item first, as legacy's Reset Settings items do.
	constexpr explicit ContextMenuItem(uint16_t descriptor_id, bool from_list = false) noexcept
	    : descriptor_id_{descriptor_id}, from_list_{from_list} {}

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
	[[nodiscard]] bool opens_from_list() const override { return from_list_; }

	/// @brief Which descriptor this item opens. Exposed so a spec can assert the item-to-descriptor
	///        mapping by identity rather than re-deriving it.
	uint16_t descriptor_id() const { return descriptor_id_; }

private:
	uint16_t descriptor_id_;
	bool from_list_;
};

/// @name The six instances, one per `context_menu::DescriptorId`.
///
/// `inline const`, not `constexpr` (they have a vtable); only their addresses need to be constant
/// expressions, which is all `custom()` needs.
/// @{
inline const ContextMenuItem kResetFlashItem{0};             ///< `DescriptorId::ResetFlash`
inline const ContextMenuItem kResetCommunityFeaturesItem{1}; ///< `DescriptorId::ResetCommunityFeatures`
inline const ContextMenuItem kResetMidiFollowItem{2};        ///< `DescriptorId::ResetMidiFollow`
inline const ContextMenuItem kResetMidiDevicesItem{3};       ///< `DescriptorId::ResetMidiDevices`
inline const ContextMenuItem kResetAllItem{4};               ///< `DescriptorId::ResetAll`
inline const ContextMenuItem kAudioSourceItem{5};            ///< `DescriptorId::AudioSource`
/// `DescriptorId::ResetParamValues`, opened over the Actions list (#5425's `shouldEnterSubmenu() == false`)
inline constinit const ContextMenuItem kResetParamValuesItem{20, true};

/// `AudioInputSelector::getOptions` (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`), in its own
/// order: the audio source page's nine options, which `context_menu_scene.cpp`'s descriptor lists and the menu dump
/// names.
inline constexpr uint16_t kAudioSourceOptions[] = {
    sid(deluge::l10n::String::STRING_FOR_DISABLED),       sid(deluge::l10n::String::STRING_FOR_LEFT_INPUT),
    sid(deluge::l10n::String::STRING_FOR_RIGHT_INPUT),    sid(deluge::l10n::String::STRING_FOR_STEREO_INPUT),
    sid(deluge::l10n::String::STRING_FOR_BALANCED_INPUT), sid(deluge::l10n::String::STRING_FOR_USB_INPUT),
    sid(deluge::l10n::String::STRING_FOR_MIX_PRE_FX),     sid(deluge::l10n::String::STRING_FOR_MIX_POST_FX),
    sid(deluge::l10n::String::STRING_FOR_TRACK),
};
/// @}

} // namespace deluge::ui::scenes::menu::nodes
