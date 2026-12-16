#pragma once

/// @file
/// @brief The last two bespoke items: the two that edit a clip's **`Output`** rather than its sound.
///
// clang-format off
/// | node | legacy global | legacy class | what it is |
/// |---|---|---|---|
/// | `midi_device_linked` | `midiDeviceLinkedMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `midi::device_definition::Linked` (`origin/main:src/deluge/gui/menu_item/midi/device_definition/linked.h`) | a **toggle**: on opens the definition browser, off clears the linked file |
/// | `specific_output_selector` | `specificOutputSelectorMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`) | `audio_clip::SpecificSourceOutputSelector` (`origin/main:src/deluge/gui/menu_item/audio_clip/specific_output_source_selector.h`) | an **output picker**: which track an audio track records from |
// clang-format on
///
/// Grouped in one file because they are one subject: both read and write the track the context
/// addresses, and neither touches a sound, a source or a range at all. That is also
/// why neither belongs in `nodes/sample.h` -- those nine are the file/sample family, parameterised
/// by which oscillator they are about.
///
/// @note **`specific_output_selector` is not a browser.** It is the one item in this pair that draws a page of its own
/// and edits a
///       value on it: `SpecificSourceOutputSelector` overrides `drawPixelsForOled` and
///       `selectEncoderAction` and walks the song's output list, skipping every output the audio
///       track cannot record from (`AudioOutput::canRecordFrom`,
///       `processing/audio_output.h`, which excludes itself, MIDI and CV).
///
/// @note **`midi_device_linked` is a `Toggle`.** `midi::device_definition::Linked` derives from `menu_item::Toggle`
///       (`origin/main:src/deluge/gui/menu_item/midi/device_definition/linked.h`): its value is "is a definition file
///       linked" (`readCurrentValue`, i.e. `!deviceDefinitionFileName.empty()`) and its `writeCurrentValue`
///       has **two** arms -- turning it *on* opens `loadMidiDeviceDefinitionUI`, turning it *off* clears the
///       file name. Porting only the browser half would have shipped an item that can link a definition and
///       never unlink one, so both arms are here.
///
/// ## Two shapes, again, and they are the two `nodes/actions.h` already names
///
/// **`MidiDeviceLinkedItem` is the "legacy never enters this item" shape.** `Toggle` overrides
/// `shouldEnterSubmenu()` to `false` (`origin/main:src/deluge/gui/menu_item/toggle.h`), so a select press on the row
/// runs `Toggle::selectButtonPress` -> `toggleValue()` and leaves the user on
/// the parent list. The port has no equivalent of that flag (`nodes/actions.h`): it descends for one
/// tick, `on_focus` -- which **is** `beginSession` (`node.h`) -- does the toggle, and the item leaves
/// again. On the *link* arm that is `MenuWalkState::pending_scene` plus `go_up_on_resume`, exactly as
/// `nodes/sample.h`'s items; on the *unlink* arm there is no scene to push, so `render` reports
/// `entered` and `MenuScene::after_render`'s leaf arm ascends -- which is what `ResetItem` and the
/// four `ActionItem`s already do for the same legacy shape.
///
/// **`SpecificOutputItem` is the "a page the user enters, turns and presses" shape.**
/// `SpecificSourceOutputSelector::shouldEnterSubmenu()` really is `true`
/// (`origin/main:src/deluge/gui/menu_item/audio_clip/specific_output_source_selector.h`), so legacy navigates into it
/// and the user turns the select encoder there. Its cursor lives in `MenuState::list[depth]` for
/// `SourceSelectionItem`'s reason (`nodes/patch_cables.h`) -- the item is `const` and shared -- and the model write it
/// implies goes through `CustomItem::commit`, because a render may not write the model (`menu_scene.h`).
///
/// ## Divergences, stated here rather than absorbed
///
///   * **The parent row draws the checkbox but not the file name.** `Linked` overrides `renderSubmenuItemTypeForOled`
///     (`origin/main:src/deluge/gui/menu_item/midi/device_definition/linked.h`) to draw a checked/unchecked box on its
///     row in the parent list and, when checked, the linked file's base name under it. The `CustomItem::row_icon` hook
///     (`ui/scenes/menu/node.h`) carries the box and `MidiDeviceLinkedItem::row_icon` below answers it, so the row
///     shows the item's state. The node stays `Kind::Custom`, because the committed menu-dump JSON carries the node's
///     type.
///     **The second text row is still owed**: `ui::widgets::oled::ListRow` carries one label and one icon
///     (`ui/widgets/oled/list.h`), and a second line of text under a row is a `list` change rather than an item's.
///   * **`on_focus` toggles, so a *restore* toggles too.** `MenuScene::restore_state` re-runs `enter_leaf` on the leaf
///     a saved menu was parked on, which reaches `on_focus` (`menu_scene.cpp`'s note there, which argues that this is
///     right for an item that opens a scene). Legacy's `Toggle::beginSession` does **not** toggle -- only
///     `selectButtonPress` does, and it has a guard for exactly the other way in
///     (`origin/main:src/deluge/gui/menu_item/toggle.h`: opened by grid shortcut -> go up, do not toggle). The port
///     cannot tell the two apart: `retarget` and `descend_to` both end with this node focused. The same hazard is
///     already shipped by the four `ActionItem`s and by `EditNameItem`; it is worse here only because the unlink arm
///     changes model state, so it is written down rather than left to be discovered. `ascend()` deliberately does *not*
///     re-run `on_focus` for `Kind::Custom` (`menu_scene.cpp`), so backing out of the browser does not re-toggle --
///     that is the path a user actually takes.
///   * **`renderUIsForOled()`** (`SpecificSourceOutputSelector::beginSession` and
///     `SpecificSourceOutputSelector::selectEncoderAction` in
///     `origin/main:src/deluge/gui/menu_item/audio_clip/specific_output_source_selector.h`) has no port: the shell
///     renders every tick, and `after_render`'s own repaint arm covers the frames a navigation or a commit invalidates.
///   * **The long-name side-scroller** (the `else` arm of main's `SpecificSourceOutputSelector::drawPixelsForOled`) is
///     not ported, for `ui::widgets::oled::output_name`'s reason (`ui/widgets/oled/misc.h`): `OLED::setupSideScroller`
///     registers a scroller composited after the renderer has returned, and `ui::widgets::oled::scroll_text` is the
///     widget that would replace it. A name too wide for the panel is left-aligned and clipped, which is what legacy
///     draws on the first frame anyway.

#include "ui/gfx/oled/icon.h"
#include "ui/scenes/menu/node.h"
#include "ui/shell/profile.h"

#include "serialization/value.h"
#include "ui/views/oled/menu_output_source.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/response.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::menu {
struct MenuContext;
} // namespace deluge::ui::scenes::menu

namespace deluge::ui::scenes::menu::nodes {

/// @brief `midi::device_definition::Linked` -- link or unlink a MIDI device definition file.
class MidiDeviceLinkedItem final : public CustomItem {
public:
	/// @param browser_arg The `browser::BrowserId` this item's *link* arm opens, as the plain
	///                    `uint16_t` a `SceneId` carries. Spelled as a number rather than the enum
	///                    so this header does not pull `ui/scenes/browser/browser_scene.h` into every
	///                    table that names the item -- the trade `MarkerItem::marker_`
	///                    (`nodes/sample.h`) makes, and pinned by `static_assert` in the `.cpp`.
	explicit MidiDeviceLinkedItem(uint16_t browser_arg) : browser_arg_{browser_arg} {}

	/// @brief True: the legacy item is a `Toggle`, a `Value` (`CustomItem::is_value`).
	bool is_value() const override { return true; }

	/// @brief Which browser the link arm opens. Exposed so a spec can assert the wiring by identity
	///        rather than only by driving it.
	uint16_t browser_arg() const { return browser_arg_; }

	/// @brief `Linked::readCurrentValue` (`origin/main:src/deluge/gui/menu_item/midi/device_definition/linked.h`): is a
	///        definition file linked to whatever @p ctx names?
	///
	/// False for a context whose output is not a `MIDIInstrument` -- legacy's unguarded cast is
	/// safe only because `isRelevant` has already refused, which is
	/// `relevance::is_midi_out` on the node.
	/// @brief The MIDI track's stored definition path, as `readCurrentValue` reads it; nullopt off a MIDI track.
	static std::optional<serialization::Value> definition_file(const MenuContext& ctx);
	static bool linked(const MenuContext& ctx);

	/// @brief Yes -- `on_focus` here is `Toggle::selectButtonPress` -> `toggleValue()`
	///        (`origin/main:src/deluge/gui/menu_item/toggle.h`), not `beginSession`.
	///
	/// Without this, a focus with no press behind it -- `MenuScene::restore_state` rebuilding a saved path onto this
	/// leaf (which `SceneStack::replace_root` produces whenever the browser this item opened is sitting above the
	/// menu), or a `SceneId` deep link -- ran the toggle, and on the linked arm **cleared the user's definition file
	/// with no user action**. Legacy guards exactly this case and no other: `Toggle::selectButtonPress` returns without
	/// toggling when `soundEditor.getCurrentMenuItem() == this` (`origin/main:src/deluge/gui/menu_item/toggle.h`), i.e.
	/// when the item was reached without a press on its row. `ValueSession::enter_leaf`'s `FocusCause` is the port of
	/// that test.
	bool on_focus_is_press() const override { return true; }

	/// @brief `Linked::renderSubmenuItemTypeForOled`'s icon half
	///        (`origin/main:src/deluge/gui/menu_item/midi/device_definition/linked.h`): a checked box when a definition
	///        file is linked, an unchecked one when not.
	///
	/// Not the arrow `CustomItem::row_icon` defaults to (`node.h`), because this item's legacy class
	/// is one of the three that override the base blit. The text half is `row_note`.
	const deluge::ui::gfx::oled::Icon* row_icon(const MenuContext& ctx) const override;

	/// @brief `Linked::renderSubmenuItemTypeForOled`'s text half: under a checked box, the linked file's name, the path
	///        after its last `/`.
	std::string_view row_note(const MenuContext& ctx, std::span<char> out) const override;

	/// @brief The page's title, the node's: the whole of what the unlink arm's one frame shows.
	std::string_view present(const MenuState& state, deluge::ui::shell::TextScratch& scratch) const;

	deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext& ctx,
	                                         MenuState& state) const override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ui_ctx, const MenuContext& ctx,
	                                 MenuState& state) const override;
	void on_focus(const MenuContext& ctx, MenuState& state) const override;

private:
	uint16_t browser_arg_;
};

/// @brief The record-source page's words (`views::oled::MenuOutputSource`): the title's fallback digits and the track's
///        name, kept by `SpecificOutputItem::draw` for as long as the view call.
struct OutputText {
	deluge::ui::shell::TextScratch title{};
	std::string name;
};

/// @brief `audio_clip::SpecificSourceOutputSelector` -- which track this audio track records from.
class SpecificOutputItem final : public CustomItem {
public:
	/// @brief The page: its node's title, and the track at the cursor -- its type and its name -- when the audio track
	///        can record from it, else "No track".
	deluge::ui::views::oled::MenuOutputSource present(const MenuContext& ctx, const MenuState& state,
	                                                  OutputText& text) const;
	deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext& ctx,
	                                         MenuState& state) const override;
	deluge::ui::widgets::core::InputClaims owned_input(const MenuContext& /*ctx*/,
	                                                   const MenuState& /*state*/) const override {
		return kListInput;
	}
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ui_ctx, const MenuContext& ctx,
	                                 MenuState& state) const override;
	void on_focus(const MenuContext& ctx, MenuState& state) const override;
	bool commit(const MenuContext& ctx, MenuState& state) const override;
};

/// @name The two instances -- one each, because each has exactly one node.
///
/// `inline const`, not `constexpr` (they have a vtable); only their addresses need to be constant
/// expressions, which is all `custom()` needs.
/// @{
/// `browser::BrowserId::MidiDeviceDefinition`, `static_assert`ed in `output_items.cpp`.
inline const MidiDeviceLinkedItem kMidiDeviceLinked{1};
inline const SpecificOutputItem kSpecificOutputSelector{};
/// @}

} // namespace deluge::ui::scenes::menu::nodes
