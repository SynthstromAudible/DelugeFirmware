#pragma once

/// @file
/// @brief The five menu items whose select press runs a root-UI action, as `CustomItem`s over the
///        action seam (`ui/scenes/menu/action.h`).
///
// clang-format off
/// | node | legacy global | legacy class | emits |
/// |---|---|---|---|
/// | `perform_editor` | `performEditorMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `performance_session_view::EditingMode` (`origin/main:src/deluge/gui/menu_item/performance_session_view/editing_mode.h`) | `OpenPerformanceView` + mode |
/// | `start_stem_export` | `startStemExportMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `stem_export::Start` (`origin/main:src/deluge/gui/menu_item/stem_export/start.h`) | `StartStemExport` |
/// | `set_clip_length` | `setClipLengthMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `audio_clip::SetClipLengthEqualToSampleLength` (`origin/main:src/deluge/gui/menu_item/audio_clip/set_clip_length_equal_to_sample_length.h`) | `SetClipLengthToSampleLength` |
/// | `song_midi_learn` | `midiLearnMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `song::MidiLearn` (`origin/main:src/deluge/gui/menu_item/song/midi_learn.h`) | `OpenSongMidiLearn` |
/// | `configure_song_macros` | `configureSongMacrosMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `song::ConfigureMacros` (`origin/main:src/deluge/gui/menu_item/song/configure_macros.h`) | `OpenSongMacros` |
// clang-format on
///
/// ## Two shapes, because legacy has two
///
/// **`ActionItem` -- the four that are pure verbs.** All four legacy classes override `shouldEnterSubmenu()` to `false`
/// (`Start::shouldEnterSubmenu` in `origin/main:src/deluge/gui/menu_item/stem_export/start.h`,
/// `SetClipLengthEqualToSampleLength::shouldEnterSubmenu`
/// (`origin/main:src/deluge/gui/menu_item/audio_clip/set_clip_length_equal_to_sample_length.h`),
/// `MidiLearn::shouldEnterSubmenu` (`origin/main:src/deluge/gui/menu_item/song/midi_learn.h`),
/// `ConfigureMacros::shouldEnterSubmenu` (`origin/main:src/deluge/gui/menu_item/song/configure_macros.h`)), which is
/// what makes `SoundEditor` call `newItem->selectButtonPress()` *without* navigating into them
/// (`SoundEditor::buttonAction` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`). The port has no equivalent of
/// that flag: `MenuScene::after_render`'s `entered` arm always `enter_child`s. So the port descends for one tick,
/// `on_focus` (= `beginSession`, `node.h`) files the request, and `after_render` drains it and ascends straight back
/// out -- which is what the five `ResetItem`s (`nodes/settings.h`) already do for the same legacy shape, except that
/// they ascend by way of `go_up_on_resume` after a pushed scene closes and these have no scene to push. From the user's
/// side the two are the same gesture: press, the parent list is still there.
///
/// **`PerformEditorItem` -- the one that is a value *and* a verb.** `EditingMode` is a `Selection` with three options
/// (`EditingMode::getOptions` in `origin/main:src/deluge/gui/menu_item/performance_session_view/editing_mode.h`) whose
/// `selectButtonPress` acts on the *chosen* one, so it is a page the user enters, turns, and presses. It draws with
/// `show_enum`, the same widget `Kind::Enum` uses, and files the request from its own render when the select lands.
///
/// @note **The DISABLED arm is legacy's `return nullptr`, and is ported as such.**
///       `EditingMode::selectButtonPress` returns `nullptr` on `DISABLED` -- "go up a level"
///       (`node.h`'s `SelectChainFn`) -- and `NO_NAVIGATION` on the other two, i.e. stay put while
///       the performance view is opened over the menu. `PerformEditorItem::render` reproduces both:
///       on `DISABLED` it leaves `MenuTick::render_resp.entered` set, so `after_render`'s leaf arm
///       ascends; on `VALUE`/`PARAM` it files the request and *clears* `entered`, so nothing
///       navigates. Clearing it is the only way a `CustomItem` can say "I consumed this press",
///       because `show_enum` sets the flag before the item sees it.
///
/// ## Divergences, named rather than absorbed
///
///   * **`soundEditor.exitCompletely()`** (`Start::selectButtonPress` in
///     `origin/main:src/deluge/gui/menu_item/stem_export/start.h`) closes the whole menu before the export starts.
///     `MenuAction::StartStemExport`'s dispatcher performs it, and it has to be the dispatcher rather than this item:
///     the scene cannot pop itself out from under a request it has not yet handed over. The port's own ascend is a
///     no-op once the dispatcher pops the scene. **Performed in equivalent form rather than verbatim** --
///     `closePortedMenu` (`gui/ui/shell_action_dispatch.cpp`) empties the guest's scene stack, because under the guest
///     the open UI is `ShellHostUI` and the literal call would walk `closeUI` off the front of the navigation stack.
///     Argued in full at that helper.
///   * (**`isRelevant() == (getRootUI() == &sessionView)`** on `song::MidiLearn`
///     (`origin/main:src/deluge/gui/menu_item/song/midi_learn.h`) and `song::ConfigureMacros`
///     (`origin/main:src/deluge/gui/menu_item/song/configure_macros.h`) is not a divergence.
///     `MenuContext::is_song_view` alone would be one, because it is `context_for`'s `session_or_arranger_root`
///     argument, i.e. `!rootUIIsClipMinderScreen()`, which is true in the arranger and the song automation view as
///     well; `SoundEditor::setup` opens one song root for all three. `context_for` therefore also takes the narrower
///     `session_view_root` too and reports it as `MenuContext::is_session_view`, and both nodes carry
///     `relevance::is_session_view`. The two bools are a deliberately coarse encoding of that three-way fact: nothing
///     tells the arranger from the automation view, because no legacy `isRelevant` does.)
///   * **`ConfigureMacros`/`MidiLearn` open legacy `ContextMenu` subclasses that are not
///     ported.** The intent names the action, not a `context_menu::DescriptorId`; when those two
///     menus are ported the dispatcher is where the two spellings meet.

#include "gui/l10n/strings.h"
#include "ui/scenes/menu/action.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/response.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace deluge::ui::scenes::menu::nodes {

/// @brief A menu item whose entire body is "file one `MenuAction` and get out of the way".
///
/// One class, four instances -- the `ResetItem` shape (`nodes/settings.h`), which is the same
/// legacy shape (a `MenuItem` that is only a `selectButtonPress`).
class ActionItem final : public CustomItem {
public:
	/// @param action What this item requests. Stored as the enum, not as a `uint16_t`: unlike
	///               `ResetItem`'s descriptor id and `EditNameItem`'s target id, this is not a
	///               `SceneId::arg` in disguise, and `menu/action.h` is inside this layer.
	explicit ActionItem(MenuAction action) : action_{action} {}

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

	/// @brief Which action this item files. Exposed so a spec can assert the item-to-action mapping
	///        by identity rather than by re-deriving it.
	MenuAction action() const { return action_; }

	/// @brief Yes -- `on_focus` here IS `selectButtonPress` (see the class note above), so it must
	///        not run for a focus with no press behind it (`node.h`'s `CustomItem::on_focus_is_press`).
	///
	/// This closes the exposure through the `SceneId::arg` deep link and `restore_state`:
	/// at depth >= 1 the action drain ascends inside the same `after_render`, so a save can never
	/// capture one of these as the parked leaf -- but a menu opened *on* the item, or restored onto
	/// it, re-filed `StartStemExport` / `SetClipLengthToSampleLength` / the two song verbs with the
	/// user having pressed nothing. `PerformEditorItem` does **not** need this: it files from
	/// `render`, on a press it observes itself, which is the same discriminator `after_render`'s
	/// ascend arm already uses to tell the two apart.
	bool on_focus_is_press() const override { return true; }

private:
	MenuAction action_;
};

/// `EditingMode::getOptions`, in its own order -- the order IS the `bind::PerformanceEditing` numbering, which is what
/// makes the page's cursor the value.
inline constexpr uint16_t kPerformEditingModeNames[] = {
    sid(deluge::l10n::String::STRING_FOR_DISABLED),
    sid(deluge::l10n::String::STRING_FOR_PERFORM_EDIT_VALUE),
    sid(deluge::l10n::String::STRING_FOR_PERFORM_EDIT_PARAM),
};

/// @brief `performance_session_view::EditingMode` -- pick an editing mode, and enter the performance
///        view in it.
class PerformEditorItem final : public CustomItem {
public:
	/// @brief True: the legacy item is a `Value` (`CustomItem::is_value`).
	bool is_value() const override { return true; }
	void on_focus(const MenuContext& ctx, MenuState& state) const override;
	void on_reread(const MenuContext& ctx, MenuState& state) const override;
	/// @brief The page: its node's title, the three performance-edit modes and the cursor.
	deluge::ui::views::oled::MenuEnum present(const MenuState& state, OptionWords& words) const;
	deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext& ctx,
	                                         MenuState& state) const override;
	deluge::ui::widgets::core::InputClaims owned_input(const MenuContext& /*ctx*/,
	                                                   const MenuState& /*state*/) const override {
		return kListInput;
	}
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ui_ctx, const MenuContext& ctx,
	                                 MenuState& state) const override;

	/// @brief The option names the page lists, in the order of the `bind::PerformanceEditing` numbering: the cursor is
	///        the mode.
	static std::array<std::string_view, 3> option_names();
};

/// @name The five instances. `inline const`, like every other real `CustomItem` here.
/// @{
inline const ActionItem kStartStemExportItem{MenuAction::StartStemExport};
inline const ActionItem kSetClipLengthItem{MenuAction::SetClipLengthToSampleLength};
inline const ActionItem kSongMidiLearnItem{MenuAction::OpenSongMidiLearn};
inline const ActionItem kConfigureSongMacrosItem{MenuAction::OpenSongMacros};
inline const PerformEditorItem kPerformEditorItem{};
/// @}

} // namespace deluge::ui::scenes::menu::nodes
