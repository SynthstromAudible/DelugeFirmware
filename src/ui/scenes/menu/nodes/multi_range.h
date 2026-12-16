#pragma once

/// @brief `MultiRangeItem` -- the note-range picker, and the one node it backs.
///
/// Mirrors main's `deluge::gui::menu_item::MultiRange` (`origin/main:src/deluge/gui/menu_item/multi_range.h`): the page
/// main's `SoundEditor` substitutes for a range-dependent item when the source has more than one `MultiRange` and none
/// is selected yet (`SoundEditor::setup` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`:
/// `multiRangeMenu.menuItemHeadingTo = horizontal_menu_child; newItem = &multiRangeMenu;`).
///
/// ## How it is reached
///
/// Not from any submenu -- exactly as in legacy, where no menu literal names `multiRangeMenu`.
/// `MenuScene::enter_child` descends into `nodes::multi_range` whenever `permission_for` answers
/// `Permission::MustSelectRange`, having first recorded the item it was heading to in
/// `MenuWalkState::pending_after_range`. `multi_range_chain` -- this page's `Node::select_chain` -- then
/// returns that item, which is precisely `MultiRange::selectButtonPress`'s `return menuItemHeadingTo`
/// (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`).
///
/// `Node::chain_targets` is therefore `nodes::kRangeSpecificNodes`: the only nodes that can ever
/// set `pending_after_range` are the ones `permission_for`'s range rule fires on, i.e. exactly the
/// nodes carrying `Node::range_specific` (`nodes/nodes.h`, ten of them). That span is also what
/// makes this page *reachable* for `assign_node_ids` / `validate_tree` / the menu dump, which
/// walk `children` and `chain_targets` -- see `nodes.h`, where the page joins `kAllRoots` for the
/// same reason `root_cv` did.
///
/// ## Neither range flag is set on this node
///
/// Legacy never runs its own permission check against the picker -- `SoundEditor::setup` substitutes it *after* the
/// check, on the item being opened. Setting `Node::range_specific` here would make `permission_for(multi_range, ctx)`
/// answer `MustSelectRange` and `enter_child` descend into the picker from the picker, forever, so
/// `nodes::kRangeSpecificArray` holds ten nodes, not eleven. Legacy's `MultiRange::isRangeDependent()` does return
/// true (`origin/main:src/deluge/gui/menu_item/multi_range.h`); the two places that read it name the picker
/// themselves (`menu::begin_submenu_range`, `gui::ui::rangeDependentMenuOpen`).
///
/// ## Editing a range edge
///
/// A horizontal turn picks an edge (`MenuState::edit_edge`, legacy's `soundEditor.editingRangeEdge`), the select
/// encoder moves it a note at a time (staged in the draw and written after it as one ranges write, by
/// `MultiRangeItem::commit_pending`), and BACK cancels it before it would go up; the edited half of the row is
/// inverted and no row is selected. All of it is read in the draw, where the turns and BACK arrive.
/// Opening the picker turns the edge off (`MultiRange::beginSession` ends in `Range::beginSession`).
///
/// ## Inserting and deleting a range
///
/// Shift + a select turn splits the range at its midpoint, after it for a turn up and before it for a turn down
/// (`plan_range_insert`), and the cursor follows the new range; Shift+SAVE deletes it (`range_delete_press`, reached
/// through `MenuScene::delete_range_press` from the guest's SAVE arm), the range below taking the gap. Both go to the
/// sound writes as their own verbs, which kill the voices and keep the other ranges' samples, as legacy's bodies do.
/// Every select turn waits out a popup, as `selectEncoderAction` does.
///
/// ## A note under the picker
///
/// A note played while the picker is open selects the range that holds it (`range_note_press`, legacy's
/// `noteOnToChangeRange`), reached from the root views through `util/sound_menu_open.h` and
/// `MenuScene::select_range_for_note`.

#include "gui/l10n/strings.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/nodes/sound_osc.h" // the ten `range_specific` nodes this page chains to

#include "instruments/classic/sound_state.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/value_steps.h"
#include "ui/widgets/oled/values.h" // RangeEdge

#include "ui/shell/profile.h" // ui::shell::TextScratch

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace deluge::ui::scenes::menu::nodes {

/// @brief The most ranges the picker lists, and the longest row label it draws.
inline constexpr size_t kMaxRangeRows = 64;
inline constexpr size_t kRangeRowChars = 24;

/// @brief The picker's page (`views::oled::MenuList`): the title's fallback digits and one labelled row per range,
///        kept by `MultiRangeItem::draw` for as long as the view call.
struct RangeRows {
	deluge::ui::shell::TextScratch title{};
	char labels[kMaxRangeRows][kRangeRowChars]{};
	deluge::ui::shell::TextScratch digits[kMaxRangeRows]{};
	deluge::ui::widgets::oled::ListRow rows[kMaxRangeRows]{};
};

/// @brief The note-range picker. One row per `MultiRange` on the addressed `Source`, labelled with
///        the note span it covers (`MultiRange::getText`, `origin/main:src/deluge/gui/menu_item/multi_range.cpp`).
class MultiRangeItem final : public CustomItem {
public:
	/// @brief True: the legacy item is a `Value` (`CustomItem::is_value`).
	bool is_value() const override { return true; }
	/// @brief The page: its node's title and one row per range over the source's ranges with this tick's staged edit
	///        applied (`MultiRange::drawPixelsForOled`), the edited edge's half of the cursor's row inverted.
	/// @param panel_width The frame's width, where the right edge's inversion ends.
	deluge::ui::views::oled::MenuList present(const MenuContext& ctx, const MenuState& state, RangeRows& rows,
	                                          int16_t panel_width) const;
	deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext& ctx,
	                                         MenuState& state) const override;
	/// @brief Write the edit and the default range the render staged (`pending_range_edit`, `pending_default_range`),
	///        in that order: an edge step as the whole ranges, an insert through `insert_range` ("RANGE INSERTED" on
	///        success; the cursor and window put back on a refusal).
	bool commit_pending(const MenuContext& ctx, MenuState& state) const override;
	/// @brief The list's turn and select, the horizontal encoder (`MultiRange::horizontalEncoderAction`, every turn),
	///        and BACK while an edge is edited (`SoundEditor::buttonAction` cancels the edge before going up).
	deluge::ui::widgets::core::InputClaims owned_input(const MenuContext& ctx, const MenuState& state) const override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ui_ctx, const MenuContext& ctx,
	                                 MenuState& state) const override;
	void on_focus(const MenuContext& ctx, MenuState& state) const override;
	/// @brief The same as `on_focus`: legacy's `MultiRange::beginSession` has one body for both directions, so coming
	///        back from the chained item turns the edge off, puts the range on the window's last row and writes the
	///        range memory.
	void on_focus_backward(const MenuContext& ctx, MenuState& state) const override { on_focus(ctx, state); }
};

/// @brief The single instance -- `multiRangeMenu` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`).
inline const MultiRangeItem kMultiRangeItem{};

/// @brief One picker row's label -- `MultiRange::getText` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`) with
///        `mayShowJustOne = false`, which is what `MultiRange::drawPixelsForOled` passes.
///
/// The lower end is "BOTTOM" for range 0 and the previous range's `topNote + 1` otherwise, padded
/// out to column 7; the upper end is "- top" for the last range and "- " plus this range's
/// `topNote` otherwise. **Byte-for-byte** what legacy writes into its own buffer, padding included
/// -- which is what lets `tables_1_spec` compare the two directly instead of comparing a
/// normalisation of them.
///
/// Exported rather than kept file-local for exactly that reason: it is the one piece of this page
/// with a legacy counterpart a spec can call.
///
/// @param ctx     What is being edited; the addressed source's recorded ranges supply the note numbers.
/// @param index   Which range's row.
/// @param buf     Caller-owned storage the label is written into.
/// @param cap     `buf`'s size.
/// @param scratch Digit storage for the "BOTTOM" lookup (`ui/shell/profile.h`'s text path).
/// @return A view over @p buf.
std::string_view range_row_label(const MenuContext& ctx, int32_t index, char* buf, size_t cap,
                                 deluge::ui::shell::TextScratch& scratch);

/// @brief The same label over @p tops, the ranges' top notes in order, with @p sharps the device's preference.
std::string_view range_row_label(std::span<const int16_t> tops, bool sharps, int32_t index, char* buf, size_t cap,
                                 deluge::ui::shell::TextScratch& scratch);

/// @brief The source's ranges' top notes as the picker shows them this tick: the record's, with @p state's staged
///        edit applied, every range (the picker lists the first `kMaxRangeRows`, but a row's label reads the next
///        range's top). Every reader of the picker's ranges in the render reads these.
std::vector<int16_t> shown_top_notes(const MenuContext& ctx, const MenuState& state);

/// @brief `MultiRange::mayEditRangeEdge` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`): the left edge of any
///        range but the first, the right edge of any but the last.
/// @param ctx   What is being edited.
/// @param index The range whose edge.
/// @param edge  Which edge; `Off` is never editable.
bool may_edit_range_edge(const MenuContext& ctx, int32_t index, deluge::ui::widgets::oled::RangeEdge edge);

/// @brief `Range::horizontalEncoderAction` (`origin/main:src/deluge/gui/menu_item/range.cpp`): the edge a horizontal
/// turn leaves edited.
///
/// A left turn takes the left edge where it may, else turns the right one off; a right turn the mirror; a turn
/// towards the edge already edited turns it off.
/// @param ctx     What is being edited.
/// @param index   The picker's range.
/// @param current The edge edited now.
/// @param offset  The turn; only its sign counts.
/// @return The edge edited after the turn.
deluge::ui::widgets::oled::RangeEdge next_range_edge(const MenuContext& ctx, int32_t index,
                                                     deluge::ui::widgets::oled::RangeEdge current, int32_t offset);

/// @brief `MultiRange::selectEncoderAction`'s edge arm (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`): move
/// the edited edge one note.
///
/// The left edge is the range below's `topNote`, the right edge this range's; each moves by one and stops one note
/// short of its neighbours, at 0 and 127 for the left edge and 1 and 126 for the right.
/// @param ranges The source's ranges, rewritten in place.
/// @param index  The picker's range.
/// @param edge   The edge edited; `Off` changes nothing.
/// @param offset The turn; only its sign counts (raising for 0 too, as legacy's `offset >= 0`).
void step_range_edge(std::vector<synth::SourceRange>& ranges, int32_t index, deluge::ui::widgets::oled::RangeEdge edge,
                     int32_t offset);

/// @brief Where a range insert puts the new range: `MultiRange::selectEncoderAction`'s Shift arm.
struct RangeInsert {
	int32_t at;                          ///< the new range's index, where the cursor goes
	int16_t top_note;                    ///< the new range's top note
	std::optional<int16_t> previous_top; ///< the range below's new top note, when the new one goes after it
};

/// @brief `MultiRange::selectEncoderAction`'s Shift arm (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`): split
///        @p index's range at the midpoint of its bottom and top, after it for a turn up and before it for a turn down.
///
/// The bottom is the range below's top plus one (the first range's: its top minus one, at most 0); the top is the
/// range's own (the last range's: its bottom plus one, at least 127). A range whose bottom and top meet cannot split.
/// @param ranges The source's ranges.
/// @param index  The picker's range.
/// @param offset The turn; only its sign counts.
/// @return The insert, or nullopt for "RANGE CONTAINS ONE NOTE".
std::optional<RangeInsert> plan_range_insert(std::span<const synth::SourceRange> ranges, int32_t index, int32_t offset);

/// @brief What a range delete leaves: `MultiRange::deletePress`.
struct RangeDelete {
	int32_t cursor; ///< where the picker's cursor goes: the range below, or 0
	std::optional<int16_t>
	    lower_top; ///< the range below's new top note: 32767 under a deleted top range, else the mean
};

/// @brief `MultiRange::deletePress` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`): what deleting @p index's
/// range does to the one below.
/// @return The delete, or nullopt for "LAST RANGE CAN'T DELETE".
std::optional<RangeDelete> plan_range_delete(std::span<const synth::SourceRange> ranges, int32_t index);

/// @brief `MultiRange::deletePress` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`) on the picker: nothing
///        while an edge is edited or a popup is up; "LAST RANGE CAN'T DELETE" for the last; else the range is deleted,
///        the cursor goes to the one below, and "RANGE DELETED" shows.
/// @param ctx   What is being edited.
/// @param state The menu's state, whose picker list and range choice follow.
void range_delete_press(const MenuContext& ctx, MenuState& state);

/// @brief The range @p note falls in: `SourceResources::getRangeIndex`, the first whose top note is at or above it,
/// else the last.
int32_t range_for_note(std::span<const synth::SourceRange> ranges, int32_t note);

/// @brief `MultiRange::noteOnToChangeRange` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`) on the picker:
///        with no edge edited, the cursor moves to the range @p note falls in, and the range is selected.
/// @return Whether the picker took the note.
bool range_note_press(MenuContext& ctx, MenuState& state, int32_t note);

/// @brief `MultiRange::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`): whatever the picker
///        was substituted for.
///
/// Null when nothing is pending, which `MenuScene` reads as "ascend" -- the same answer a leaf with
/// no chain gives, and the only thing it could mean with no item to head to.
const Node* multi_range_chain(const MenuContext& ctx, const MenuState& state);

/// @brief Every node `multi_range_chain` may return: the ten `Node::range_specific` nodes, which
///        are the only ones `permission_for` can answer `MustSelectRange` for.
///
/// Spelled out here rather than reusing `nodes::kRangeSpecificNodes` (`nodes/nodes.h`) because that
/// header includes this one; the two are asserted equal in `tables_1_spec`, so they cannot drift.
inline constexpr const Node* kMultiRangeChainArray[] = {
    &sample0_recorder,  &sample1_recorder, &file0_selector, &file1_selector, &source0_transpose,
    &source1_transpose, &sample0_start,    &sample0_end,    &sample1_start,  &sample1_end,
};
inline constexpr std::span<const Node* const> kMultiRangeChain{kMultiRangeChainArray};

/// @brief The picker's node -- title `STRING_FOR_NOTE_RANGE`
///        (`origin/main:src/deluge/gui/menu_item/multi_range.h` `MultiRange::getTitle`).
inline constexpr Node multi_range = with_select_chain(
    custom(sid(deluge::l10n::String::STRING_FOR_NOTE_RANGE), &kMultiRangeItem), &multi_range_chain, kMultiRangeChain);

/// @brief `multi_range` as a one-element root span, the shape `kAllRoots` and the specs want.
inline constexpr const Node* kMultiRangeRootArray[] = {&multi_range};
inline constexpr std::span<const Node* const> kMultiRangeRoots{kMultiRangeRootArray};

} // namespace deluge::ui::scenes::menu::nodes
