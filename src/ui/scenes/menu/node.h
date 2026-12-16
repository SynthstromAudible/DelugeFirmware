#pragma once

/// @brief The declarative menu data model: `Node`, `Binding`,
///        `ParamRef`, and the `constexpr` builders that assemble a menu tree as plain data.
///
/// @note **This header is model-free and host-testable.** None of its includes is a model header: they are the neutral
///       libraries' param ids and kinds and the UI toolkit's. Nothing here reaches into `gui/`: l10n string ids
///       are carried as plain `uint16_t` rather than `l10n::String`, so a caller resolves them
///       through whatever string table it likes. `MenuContext` and `MenuState` are forward
///       declared only -- their definitions belong to later tasks (`menu/context.h`, the interpreter's
///       own state) and are never needed to lay out a `Node` tree as data.
///
/// @note `OledFrame`, `UiEvent`, `UiContext` and `Result` are likewise forward declared rather than
///       pulled in via `ui/widgets/oled/frame.h` / `ui/shell/scene.h`: `CustomItem::draw`/`handle` only ever
///       *declare* those types here (as references, or as a return type never invoked from this
///       header), which never requires a complete type, so this header stays free of the shell's
///       and the oled toolkit's own dependency closures.
#include "host/chains/params.h"
#include "instruments/classic/params.h"
#include "midi/device_id.h" // CustomItem's learn hooks name the device a message came on
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "plugin/types/setting.h"
#include "project/device_settings.h" // RangeSpec::upper_path
#include "project/param_address.h"
#include "synth/modulation/cable.h"        // CustomItem::learn_descriptor -- returned by value
#include "synth/modulation/patch_source.h" // PatchSource, the type of the pads' sources in `source_press`
#include "ui/gfx/oled/icon.h"
#include "ui/gfx/oled/icons.h" // CustomItem::row_icon's default answer -- one `extern const Icon`
#include "ui/scenes/bind/target.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/core/frame_context.h" // CustomItem::owned_input
#include "ui/widgets/core/response.h"
#include "ui/widgets/grid/frame.h"           // CustomItem::source_blink
#include "ui/widgets/oled/column_drawings.h" // DrawColumn
#include "ui/widgets/oled/columns.h"         // ArtColumn
#include "ui/widgets/oled/meters.h"
#include "ui/widgets/oled/value_steps.h"
#include "ui/widgets/oled/values.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::ui::widgets::core {
class LedFrame;
} // namespace deluge::ui::widgets::core

namespace deluge::ui::widgets::oled {
struct OledFrame;
} // namespace deluge::ui::widgets::oled

namespace deluge::ui::shell {
struct UiEvent;
struct UiContext;
struct Result;
} // namespace deluge::ui::shell

namespace deluge::ui::scenes::menu {

/// The patch source type, as `source_press` and `source_blink` take it; this namespace holds the menu's nodes, which
/// name sources unqualified.
using deluge::synth::PatchSource;

/// @brief What a `Node` is: which builder made it, and (with `Hint`) which widget renders it.
///
/// A `Kind` exists only if at least three items in the tables use it: with all eleven roots
/// declared, `tests/integration/ui/scenes/tables_3_spec.cpp` counts the nodes of each kind across
/// `nodes::kAllRoots` and fails below three.
///
/// Four shapes have no kind, and one kind is present on exactly the threshold:
///
///   * No `Bipolar`, `MultiRange` or `Colour` kind, and no interpreter for one. Main's multi-range and colour items
///     (`origin/main:src/deluge/gui/menu_item/multi_range.h`, `origin/main:src/deluge/gui/menu_item/colour.h`) are
///     bespoke, and each is a `Kind::Custom` here because its state lives behind the `gui/` wall. (The six pad colours
///     are ordinary `Kind::Enum` nodes.)
///   * `Range` is present, with exactly three nodes: `default_tempo`, `default_swing_amount` (`IntegerRange`,
///     `defaultTempoMenu` and `defaultSwingAmountMenu` in `origin/main:src/deluge/gui/ui/menus.cpp`) and `default_key`
///     (`KeyRange`, `defaultKeyMenu`). Three is the threshold, so the kind is warranted with no nodes added to pad it
///     out: `MultiRange`'s picker is a different editor (`nodes/multi_range.h`, a `CustomItem`) and is
///     deliberately not counted here.
///   * No `Action` kind. Every main `MenuItem` whose select press *does* something rather
///     than editing a value reaches a UI this layer may not touch, so what they need is not a
///     `Kind` but a way to *name* the action for someone else to run: `MenuAction` and
///     `MenuWalkState::pending_action` (`ui/scenes/menu/action.h`). A `Kind::Action` would have had to
///     carry the same intent through a `Binding` that has nowhere to put it, and would still not
///     have performed anything. `MenuScene::enter_child` keeps no action arm.
///
/// `SyncLevel` was confirmed by the same count (the delay, sidechain, reverb-sidechain and
/// arpeggiator syncs, the song swing interval, the default swing interval and the record
/// quantization -- well past three).
enum class Kind : uint8_t {
	Submenu,
	Toggle,
	Enum,
	Int,
	Decimal,
	SyncLevel,
	/// @brief A two-ended `{lower, upper}` editor -- `menu_item::Range` and its two subclasses (`Range` in
	///        `origin/main:src/deluge/gui/menu_item/range.h`, `IntegerRange` in
	///        `origin/main:src/deluge/gui/menu_item/integer_range.h`, `KeyRange` in
	///        `origin/main:src/deluge/gui/menu_item/key_range.h`).
	///
	/// `Binding::target` is the **lower** edge's row; `Binding::range_spec` names the upper edge's row and carries
	/// the two per-item rules (how the ends spell themselves, and what happens when they would cross). Rendered by
	/// `ui::widgets::oled::show_range`.
	Range,
	Custom,
};

/// @brief How a `Submenu`'s children lay out: a vertical list, or a horizontal strip of columns.
enum class Layout : uint8_t { Vertical, Horizontal };

/// @brief The horizontal-menu meter style a node's value draws with -- an alias, not a new type
///        (`ui::widgets::oled::Hint` in `ui/widgets/oled/meters.h`). `Enum`/`Toggle` are toolkit-only slot styles
///        `columns` uses to pick a slot renderer; every other enumerator maps 1:1 onto legacy's
///        `Number::RenderingStyle`.
using Hint = deluge::ui::widgets::oled::Hint;

/// @brief An edited value's bounds and coarse step -- an alias, not a new type
///        (`ui::widgets::oled::Range` in `ui/widgets/oled/values.h`).
using IntRange = deluge::ui::widgets::oled::Range;

/// @brief Which arithmetic converts a `ParamRef`'s stored `int32_t` to and from the menu units the
///        user sees, i.e. which of legacy's `readCurrentValue`/`getFinalValue` pairs a param item
///        used (`util/value_scaling.cpp`).
///
/// Legacy encoded this in the *class* of the menu item; as plain data it is one enumerator on the
/// `Binding`. Only a `ParamRef` binding is scaled at all -- a `get`/`set` hook owns its own units --
/// so only `param()` takes one.
///
///   * `Standard` -- INT32 range <-> 0..50. `patched_param::Integer`
///     (`origin/main:src/deluge/gui/menu_item/patched_param/integer.cpp`), `menu_item::UnpatchedParam`
///     (`origin/main:src/deluge/gui/menu_item/unpatched_param.cpp`); the overwhelming majority.
///   * `HalfPrecision` -- 0..INT32_MAX <-> 0..50, for params that "aren't set up for negative inputs"
///     (`util/value_scaling.cpp`): `osc::PulseWidth` (`origin/main:src/deluge/gui/menu_item/osc/pulse_width.h`) and
///     `audio_compressor::CompParam` (`origin/main:src/deluge/gui/menu_item/audio_compressor/compressor_params.h`).
///   * `Pan` -- INT32 range <-> -25..25, and a -25..25 range rather than 0..50: `patched_param::Pan`
///     (`origin/main:src/deluge/gui/menu_item/patched_param/pan.cpp`,
///     `origin/main:src/deluge/gui/menu_item/patched_param/pan.h` `Pan::getMaxValue`) and `unpatched_param::Pan`
///     (`origin/main:src/deluge/gui/menu_item/unpatched_param/pan.cpp`,
///     `origin/main:src/deluge/gui/menu_item/unpatched_param/pan.h` `Pan::getMaxValue`).
enum class Scaling : uint8_t { Standard, HalfPrecision, Pan };

/// @brief Which param a `Binding` names for learn and the pads: its owner plugin's table and its id there; invalid (no
///        id) for a `Binding` driven entirely by `get`/`set`.
struct ParamRef {
	deluge::ui::scenes::bind::ParamTable table = deluge::ui::scenes::bind::ParamTable::SOUND;
	std::optional<deluge::plugin::ParamId> id{};
	constexpr bool valid() const { return id.has_value(); }
};

/// @brief The sound's param @p id: a `deluge::instruments::classic::param` constant.
constexpr ParamRef sound_param(deluge::plugin::ParamId id) {
	return {.table = deluge::ui::scenes::bind::ParamTable::SOUND, .id = id};
}

/// @brief The chain's param @p id: a `deluge::host::chains::param` constant.
constexpr ParamRef chain_param(deluge::plugin::ParamId id) {
	return {.table = deluge::ui::scenes::bind::ParamTable::CHAIN, .id = id};
}

/// @brief The arp param @p id: an `arp::param` constant, on whichever owner holds the arp.
constexpr ParamRef arp_param(deluge::plugin::ParamId id) {
	return {.table = deluge::ui::scenes::bind::ParamTable::ARP, .id = id};
}

/// @brief Whether @p p is one of a sound's patched params: the ones a cable reaches and a source pad patches.
constexpr bool is_patched(ParamRef p) {
	return p.table == deluge::ui::scenes::bind::ParamTable::SOUND && p.id
	       && deluge::instruments::classic::is_patched(*p.id);
}

/// @brief The byte a cable's word names patched param @p p by (`synth::CableTarget`): its runtime index
///        (`instruments::classic::flat_index`).
/// @param p A patched param (`is_patched`).
/// @return The byte.
constexpr uint8_t patched_byte(ParamRef p) {
	return static_cast<uint8_t>(deluge::instruments::classic::flat_index(*p.id));
}

/// @brief Forward declared only -- see the file-level note. Defined in `menu/context.h` (a later task).
struct MenuContext;
} // namespace deluge::ui::scenes::menu

namespace deluge::ui::shell {
struct UiEvent;
} // namespace deluge::ui::shell

namespace deluge::ui::scenes::menu {

/// @brief What a patching-source pad patches to while an item is focused -- `PatchingSourceShortcutTarget`.
enum class SourceTarget : uint8_t {
	Parameter, ///< The focused param.
	Parent,    ///< Whatever the item above answers.
	Range,     ///< A cable's range.
};

/// @brief An item's answer to SHIFT and a patching-source pad -- the three answers of
/// `MenuItem::patchingSourceShortcutPress` (`origin/main:src/deluge/gui/menu_item/menu_item.h`).
enum class SourcePress : uint8_t {
	/// Nothing happens (`nullptr`): the press stops at this item.
	Unhandled,
	/// Ask the item one level up (`NO_NAVIGATION`); past the root the menu closes.
	GoUp,
	/// Open the node the item names, one level below it.
	Open,
};

/// @brief A node's read hook. Every `get_*` hook in `nodes/` has this signature.
/// @param ctx The menu's context.
/// @return The item's value, in the item's own menu units.
using GetFn = int32_t (*)(const MenuContext&);
/// @brief A node's write hook. Every `set_*` hook in `nodes/` has this signature.
/// @param ctx   The menu's context.
/// @param value The new value, in the item's own menu units.
using SetFn = void (*)(const MenuContext&, int32_t);
/// @brief A node's value range, when it depends on the context.
/// @param ctx The menu's context.
/// @return The inclusive range.
using RangeFn = IntRange (*)(const MenuContext&);
/// @brief A node's relevance predicate -- legacy's `isRelevant`. Every predicate in `relevance.h`
///        and the `nodes/` tables has this signature.
/// @param ctx The menu's context.
/// @return Whether the item is shown and may be entered.
using RelevantFn = bool (*)(const MenuContext&);
using DynamicNamesFn = size_t (*)(const MenuContext&, std::span<std::string_view> out);

/// @brief Commit an offset edit -- `Binding::adjust`.
///
/// The port of `instrumentClipView.adjustVelocity(offset)` and its three siblings (probability,
/// iterance, fill, in both the note and note-row families): each moves every note under a
/// zoomed-out square *relative to itself* (a held square's `averageVelocity` is an average
/// for that reason), so a value `set` would flatten several notes to one and there is no absolute
/// value to write. `bindings::adjust` calls this with the turn the interpreter accumulated;
/// `read` (`get`) stays the ordinary read, so the column still shows a real value between turns.
///
/// @param ctx    What is being edited.
/// @param offset The accumulated detents since the last commit -- legacy's own `offset` argument
///               to `adjustVelocity`/`adjustProbability`/`adjustNoteIterance`/
///               `adjustNoteFillWithOffset`.
using AdjustFn = void (*)(const MenuContext&, int32_t offset);

/// @brief Which of `Binding::value_text`'s three callers is asking.
///
/// Legacy's column and its notification are not always the same string -- probability's column
/// reads `35%`/`35L` (`renderInHorizontalMenu`) where its notification reads `35%`/`35% ltch`
/// (`getNotificationValue`) -- so the hook is told which one it is filling. `Label` is the column's
/// label, for the items whose `getColumnLabel` depends on the value or the context (the reverb's
/// width, a sample's repeat mode, the mod FX knobs).
enum class ValueTextUse : uint8_t { Column, Notification, Label, Name, Title };

/// @brief What a `ValueTextFn` wrote into its caller's buffer.
struct ValueText {
	/// @brief How many bytes of the hook's `out` argument, from its start, are the text.
	size_t length = 0;
	/// @brief Fill's strike-through (`Fill::renderInHorizontalMenu` in
	///        `origin/main:src/deluge/gui/menu_item/note/fill.h`): draw the column's text with a line through it.
	///        Meaningful only for `ValueTextUse::Column` -- legacy's notification text is never struck, only the column
	///        glyph is.
	bool strikethrough = false;
	/// @brief The hook does not answer this use: the caller draws, notifies or labels as the node's
	///        kind does. Legacy items override `getNotificationValue`, `renderInHorizontalMenu` and
	///        `getColumnLabel` independently, and one hook stands in for all three.
	bool fallback = false;
};

/// @brief The `ValueText` a hook returns for a use it does not answer.
inline constexpr ValueText kValueTextFallback{.fallback = true};

/// @brief Legacy's bespoke value strings -- `Binding::value_text`.
///
/// The port of `getNotificationValue`/`renderInHorizontalMenu`'s own text arm, for the handful of
/// items whose column and notification are not a plain formatted number: `35%`/`35% ltch` for
/// probability, `3:4`/`OFF`/`CUSTOM` for iterance, `OFF`/`FILL` (struck through for `NOT_FILL`) for
/// fill. `present_columns`' column and `MenuScene::notify_column`'s banner both call
/// this in place of `format_int`/`format_decimal` when it is set.
///
/// @param ctx   What is being edited.
/// @param value The value to spell, in the node's own units (`bindings::read`'s answer).
/// @param use   Which caller is asking.
/// @param out   Where the text goes; written up to `out.size()` bytes.
/// @return The text's length and (for `ValueTextUse::Column`) whether it draws struck through.
using ValueTextFn = ValueText (*)(const MenuContext& ctx, int32_t value, ValueTextUse use, std::span<char> out);

/// @brief Legacy's `renderInHorizontalMenu` override for one value -- `Binding::column_art`.
///
/// @param ctx   What is being edited.
/// @param value The value to draw, in the node's own units.
/// @return The icon or word to draw in place of the node's ordinary column, or nothing to draw that column.
using ColumnArtFn = std::optional<deluge::ui::widgets::oled::ArtColumn> (*)(const MenuContext& ctx, int32_t value);

/// @brief A horizontal page's title on its @p page'th page (0-based, the page's own count) -- legacy's `getTitle`
///        overrides that read `paging.visiblePageNumber`. A fallback answer keeps the static title.
using PageTitleFn = ValueText (*)(const MenuContext& ctx, uint8_t page, std::span<char> out);

/// @brief A horizontal page drawn whole, in place of its columns -- legacy's `renderMenuItems` overrides -- as the
///        values its graph shows, for `views::oled::menu_page` to draw. @p focused is the focused column's index among
///        the page's own.
using PagePresentFn = deluge::ui::views::oled::MenuPage (*)(const MenuContext& ctx, int32_t focused);

/// @brief Legacy's drawing for one value that is neither a meter, a word nor an icon -- `Binding::column_draw`.
/// @param ctx   What is being edited.
/// @param value The value to draw, in the node's own units.
/// @return The drawing, or nothing to draw the node's ordinary column.
using ColumnDrawFn = std::optional<deluge::ui::widgets::oled::DrawColumn> (*)(const MenuContext& ctx, int32_t value);

/// @brief Whether a select turn on this node's horizontal column moves the value the other way -- legacy's
///        `selectEncoderAction` overrides that negate the offset on a horizontal page.
using ReverseFn = bool (*)(const MenuContext& ctx);

/// @brief A plain item's MIDI learn: bind @p event (a `UiEvent` MIDI kind) to what the item sets -- legacy's
///        `learnNoteOn`/`learnCC` overrides on items that are not bespoke (the MIDI-follow channels, the kit root
///        note). @return Whether it learned.
using LearnFn = bool (*)(const MenuContext& ctx, const deluge::ui::shell::UiEvent& event);
/// @brief A plain item's unlearn -- legacy's `unlearnAction` override. @return Whether it had anything to forget.
using UnlearnFn = bool (*)(const MenuContext& ctx);

/// @brief `Binding::notification_suffix`'s hook: write what follows the kind's own notification text into @p out.
/// @return How many bytes it wrote.
using NotificationSuffixFn = size_t (*)(const MenuContext& ctx, std::span<char> out);

/// @brief `Binding::turn`'s hook: the value a turn of @p offset detents makes from @p value, or `nullopt`.
using TurnFn = std::optional<int32_t> (*)(const MenuContext& ctx, int32_t value, int32_t offset);

/// @brief `Binding::sync_name_magnitude`'s hook: the tick magnitude a `Kind::SyncLevel` value's note length is named
///        against.
using TickMagnitudeFn = int32_t (*)(const MenuContext& ctx);

/// @brief `Binding::leaf_lines`' hook: legacy's `drawInteger` override that draws an `Int` item's whole screen below
///        its title, as the lines `widgets::oled::int_lines` draws for the value after this tick's edit.
/// @param scratch Storage the returned lines may point into; it outlives the draw.
using LeafLinesFn = deluge::ui::widgets::oled::IntLines (*)(const MenuContext& ctx, int32_t value,
                                                            std::span<char> scratch);

/// @brief A horizontal column's select-turn step -- legacy's `getNumberEditSize` overrides on a horizontal page.
struct HorizontalStep {
	/// The step a detent moves; 0 for the kind's own (a `Kind::Decimal`'s is 100, `Decimal::getNumberEditSize`
	/// (`origin/main:src/deluge/gui/menu_item/decimal.cpp`)).
	int16_t coarse = 0;
	/// The step with SELECT or SHIFT held; 0 for the kind's own (1).
	int16_t fine = 0;
	/// A turn up from below zero starts at the step's own negative first (`RetriggerPhase::selectEncoderAction`).
	bool restart_from_negative = false;
};

/// @brief Refuse an edit with legacy's own popup -- `Binding::permitted`.
///
/// The port of `note::SelectedNote::shouldEnterSubmenu()`/`selectEncoderActionIsPermitted()`
/// (`SelectedNote::shouldEnterSubmenu` in `origin/main:src/deluge/gui/menu_item/note/selected_note.h`), which pops
/// "Select Note" and refuses when no note is selected, and `note_row::SelectedNoteRow`'s twin
/// (`origin/main:src/deluge/gui/menu_item/note_row/selected_note_row.h`), which pops "Select Row" unless auditioning.
/// Both are also `MenuItem::selectEncoderActionIsPermitted()`, which `HorizontalMenu::selectEncoderAction` consults
/// *before* editing and *before* notifying (the permission check in `HorizontalMenu::selectEncoderAction`,
/// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`, ahead of the edit and the notification at its end) -- so
/// a turn with nothing selected shows the popup and changes nothing. The hook raises the notice itself, as legacy's
/// side effect does: the interpreter that calls this stages no value and raises no notification on a `false` answer.
///
/// @param ctx What is being edited.
/// @return Whether the edit may proceed.
using PermittedFn = bool (*)(const MenuContext& ctx);

struct Node;
using DynamicChildrenFn = size_t (*)(const MenuContext&, std::span<const Node*> out);

/// @brief The largest window `dynamic_children`/`dynamic_names` may fill on one call, and the
///        largest node-id the registry (`node_id.h`) will assign.
inline constexpr size_t kMaxDynamicChildren = 64;
inline constexpr size_t kMaxDynamicNames = 64;
inline constexpr size_t kMaxNodes = 1024;

/// @brief How a node reads, writes, and (for `Enum`) names its value.
///
/// Normally exactly one of `param` or `get`+`set` is set; `names`/`dynamic_names` only matter for
/// `Kind::Enum`. `names` holds l10n string ids (`uint16_t`), not `l10n::String`, so this header
/// stays free of `gui/l10n`. On a `Kind::Custom` or `Kind::Int` node, which the menu never asks for
/// names, they are the words its page draws for its values (`with_value_names`), for the menu dump
/// that the website's menu reference is built from.
///
/// @note **Precedence when both are set: `get`/`set` wins, and `param` is then a *learn* target only.** Legacy has four
///       items that are simultaneously a `Decimal` with their own read/write and a `PatchedParam` with a real parameter
///       id -- `menu_item::Transpose` (`origin/main:src/deluge/gui/menu_item/transpose.h`), which the two oscillator
///       and two FM-modulator transpose menus derive from. Their value does not live in the param (it is
///       `sampleHolder.transpose`/`cents`, or `Sound::modulatorTranspose`/`Cents`), so `bindings::read`/`write` must
///       take the hooks; but `getParamIndex()` (`Transpose::getParamIndex` in
///       `origin/main:src/deluge/gui/menu_item/transpose.h`) and `getLearningThing()` -> `setToHaveParamOnly(getP())`
///       (`Transpose::getLearningThing` in `origin/main:src/deluge/gui/menu_item/source/transpose.h`) are real, so
///       MIDI/CC learn must still bind to `LOCAL_OSC_A/B_PITCH_ADJUST` and `LOCAL_MODULATOR_0/1_PITCH_ADJUST`.
///       Declaring both on the `Binding` is how that survives: `bindings::read`/`write` test `get`/`set` first,
///       `bindings::learn_target` reads `param`, and `bindings::range` already prefers `fixed_range` over the param's
///       default.
///
/// @note **`range` vs `fixed_range`.** `range` is a function of `MenuContext` --
///       genuinely dynamic bounds (e.g. a rate whose ceiling depends on sync mode) -- optional,
///       defaulting from the `ParamRef` for a bound item. That leaves no field for the
///       common case the `int_item`/`decimal_item` builders take: a *literal* `IntRange`
///       argument. A plain function pointer cannot close over an arbitrary runtime value, so a
///       literal range cannot be smuggled through `range` without one hand-written trampoline
///       function per distinct range (impractical, and not what those builders' signatures ask
///       for). `fixed_range` is the addition that resolves this: it holds the literal bounds those
///       two builders are given, engaged only when `range == nullptr`. The interpreter reads
///       in this order: `range(ctx)` if set, else `fixed_range` if engaged, else derive from
///       `param` (model code, out of reach here).
/// @brief The half of a `Kind::Range` binding that a `Kind::Int` one has no room for.
///
/// A `Binding` names one value through its target; a range is two. Rather than grow more fields on a struct every node
/// pays for, the three range nodes point at one of these -- the same trade `Node::chain_targets`' span makes for the
/// seven chaining nodes.
///
/// The `Binding`'s own target stays the **lower** edge, so `bindings::read`/`write`/`range` and `validate_tree`'s "a
/// value node has something to read" rule keep working on a range node without a special case;
/// `bindings::read_upper`/`write_upper` reach the other end.
struct RangeSpec {
	/// @brief The upper edge's row: main's `IntegerRange::upper` / `KeyRange::upper`
	///        (`origin/main:src/deluge/gui/menu_item/integer_range.h`,
	///        `origin/main:src/deluge/gui/menu_item/key_range.h`): a DEVICE row, as the node's own target is, which
	///        shares the lower edge's bounds.
	deluge::project::DevicePath upper_path;

	/// @brief How one end spells itself -- `Range::getText`'s per-subclass half (`IntegerRange::getText` in
	///        `origin/main:src/deluge/gui/menu_item/integer_range.cpp`, `KeyRange::getText`
	///        (`origin/main:src/deluge/gui/menu_item/key_range.cpp`)). Its context is the menu's `MenuContext`.
	deluge::ui::widgets::oled::RangeFormatFn format = nullptr;

	/// @brief Which of legacy's two crossing rules this item uses (`ui/widgets/oled/values.h`'s
	///        `RangeClamp`): `Push` for `IntegerRange`, `Bound` for `KeyRange`.
	deluge::ui::widgets::oled::RangeClamp clamp = deluge::ui::widgets::oled::RangeClamp::Push;

	/// @brief Does opening the item land on the LEFT edge when the two ends differ?
	///
	/// `IntegerRange::beginSession` (`origin/main:src/deluge/gui/menu_item/integer_range.cpp`) does exactly that;
	/// `KeyRange` has no `beginSession` override at all, so it takes `Range::beginSession`'s bare
	/// `editingRangeEdge = RangeEdit::OFF` (`origin/main:src/deluge/gui/menu_item/range.cpp`). One `bool` rather than a
	/// second hook, because that is the whole of the difference.
	bool focus_left_when_split = false;
};

struct Binding {
	/// @brief What the node edits, named by a descriptor: a node with a valid target reads, ranges, lists, names and
	///        writes through `ui/scenes/bind`, and sets none of the hooks below (validate_tree reports one that does).
	deluge::ui::scenes::bind::Target target{};
	ParamRef param{};
	GetFn get = nullptr;
	SetFn set = nullptr;
	RangeFn range = nullptr;
	std::optional<IntRange> fixed_range{};
	std::span<const uint16_t> names{};
	DynamicNamesFn dynamic_names = nullptr;
	deluge::ui::widgets::oled::ValueStyle style{};
	uint8_t decimal_places = 0;

	/// @brief `Kind::Range` only: the upper edge and the two per-item rules. Null for every other
	///        kind, and `validate_tree` reports a `Kind::Range` node without one.
	const RangeSpec* range_spec = nullptr;

	/// @brief Which value scaling `param` is read and written through (`Scaling` above). Meaningful
	///        only when `param.valid()`; ignored for a `get`/`set` binding.
	Scaling scaling = Scaling::Standard;

	/// @brief Does committing this value oblige the audio engine to recompute its reverb
	///        parameters before the next render?
	///
	/// The port of `unpatched_param::UpdatingReverbParams::writeCurrentValue`
	/// (`origin/main:src/deluge/gui/menu_item/unpatched_param/updating_reverb_params.h`): an ordinary `UnpatchedParam`
	/// write, then `AudioEngine::mustUpdateReverbParamsBeforeNextRender = true`. It is a flag on the `Binding` rather
	/// than a `set` hook because a `set` hook would *replace* the param write (`bindings::write` prefers hooks), and
	/// because two legacy items share the behaviour and neither can express it any other way: `sidechain::Shape`
	/// (`origin/main:src/deluge/gui/menu_item/sidechain/shape.h`, ported as `sidechain_shape`) and
	/// `sidechain::GlobalVolume` (`origin/main:src/deluge/gui/menu_item/sidechain/volume_global.h`, the song and
	/// global-FX roots declare). Meaningful only for a `ParamRef` binding -- a `get`/`set` item that needs the
	/// flag sets it in its own hook, as the sidechain attack/release/sync ones do. A target write also repaints the pad
	/// grid, which shows what the value changes (an audio clip's reverse, whose waveform the grid draws); every target
	/// write repaints the OLED.
	bool repaints_grid = false;

	/// @brief Write by offset rather than by value (see `AdjustFn`'s own doc).
	///
	/// When set, the interpreter's edit path accumulates the select turn's detents rather than
	/// computing `read + delta`, and commits through this instead of `set`: `read` (`get`) is
	/// still the ordinary read, so the column keeps showing a real value between turns.
	/// `validate_tree` reports a node that sets this with no `get` (`Flag::AdjustWithoutGet`) --
	/// such a node would read through `param` and write through the hook, silently disagreeing
	/// about where the value lives.
	AdjustFn adjust = nullptr;

	/// @brief Legacy's bespoke value text for this node's column and notification (see
	///        `ValueTextFn`). Null for every ordinary node, which keeps
	///        `format_int`/`format_decimal`.
	ValueTextFn value_text = nullptr;

	/// @brief Legacy's icon or word for this node's column (`ColumnArtFn`'s own doc). Null for every ordinary node.
	ColumnArtFn column_art = nullptr;

	/// @brief The node's name and title when legacy's `getName()`/`getTitle()` compute them (asked with
	///        `ValueTextUse::Name`/`Title`; a fallback answer keeps the static string). Null for every other node.
	ValueTextFn name_text = nullptr;

	/// @brief Legacy's drawing for this node's column (`ColumnDrawFn`'s own doc). Null for every ordinary node.
	ColumnDrawFn column_draw = nullptr;

	/// @brief A select turn on this node's horizontal column is reversed when this answers true. Null: never.
	ReverseFn reverse_in_horizontal = nullptr;

	/// @brief Legacy's `getNotificationValue` override that appends to its base class's text. Null for every
	///        ordinary node.
	NotificationSuffixFn notification_suffix = nullptr;

	/// @brief Legacy's `selectEncoderAction` override that moves the value its own way: the value a turn of `offset`
	///        detents makes from `value`, on a page and full-screen alike, or `nullopt` for the kind's own step.
	///        Null for every ordinary node.
	TurnFn turn = nullptr;

	/// @brief Legacy's `drawPixelsForOled` override that names an `Int` value: while this answers
	///        (`ValueTextUse::Column`), the full-screen value is that text in the huge face, with no value bar. With
	///        `ValueStyle::label_in_digits` it is legacy's `drawInteger` override instead: the text takes the digits'
	///        place, in their face and band, and a continuous value keeps its bar. Null for every ordinary node.
	ValueTextFn leaf_text = nullptr;
	/// @brief Legacy's `drawInteger` override that draws the item's own screen (`LeafLinesFn`). Null for every
	///        ordinary node.
	LeafLinesFn leaf_lines = nullptr;
	/// @brief Legacy's `drawPixelsForOled` override on a `Decimal` that names some of its values (`cv::Volts`' Hz/V at
	///        0, `osc::RetriggerPhase`'s OFF below 0): while this answers (`ValueTextUse::Column`), the full screen
	///        draws the word with no cursor and the horizontal encoder moves nothing. Null for every ordinary node.
	ValueTextFn decimal_word = nullptr;
	/// @brief `osc::RetriggerPhase::selectEncoderAction` on the full screen: a turn up from below zero starts at minus
	///        the edit step. The page's twin is `HorizontalStep::restart_from_negative`.
	bool decimal_restart_from_negative = false;

	/// @brief The select-turn step on a horizontal page (`HorizontalStep`'s own doc).
	HorizontalStep horizontal_step{};
	/// @brief The place a full-screen `Kind::Decimal`'s cursor starts on -- legacy's `Decimal::getDefaultEditPos`
	///        (`origin/main:src/deluge/gui/menu_item/decimal.h`): 2 (the units of a two-place value) unless the item
	///        overrides it. A detent moves the value `10^place`.
	int8_t default_edit_pos = 2;

	/// @brief Legacy's `getNoteLengthName` override (`defaults::SwingInterval`, `sync_level::RelativeToSong`): the tick
	///        magnitude a `Kind::SyncLevel` leaf's screen and notification name its value against. Null: the song's
	///        input tick magnitude, `SyncLevel::getNoteLengthName`'s. The column label always reads the song's.
	TickMagnitudeFn sync_name_magnitude = nullptr;

	/// @brief A select turn on this node's horizontal column wraps past the ends instead of stopping
	///        (main's `osc::Type::wrapAround`, the `Enumeration::wrapAround` override answering
	///        `parent->renderingStyle() == HORIZONTAL`, `origin/main:src/deluge/gui/menu_item/osc/type.h`).
	bool wrap_in_horizontal = false;

	/// @brief Refuse an edit with legacy's own popup (see `PermittedFn`). Null for
	///        every ordinary node, which is always permitted.
	PermittedFn permitted = nullptr;

	/// @brief A DEVICE row's node: what the open menu does once the device port stored a write, given the menu value
	///        written. It is the menu's own half of a setting it lays itself out by, which no host store may reach
	///        (the horizontal-menus feature). Null for every other node.
	SetFn after_write = nullptr;

	/// @brief The patched param a cable from a source pad reaches while this node is focused, which `with_patch_chain`
	///        sets: the node's own patched param, or the matrix destination whose base the node's param is (a sound's
	///        arp rate, kept in its arp's set), as the byte a cable's word names it by (`patched_byte`). Empty on every
	///        other node.
	std::optional<uint8_t> patch_destination{};
};

/// @brief Forward declared only -- see the file-level note. Defined alongside the interpreter's own
///        per-instance state (a later task).
struct MenuState;

/// @brief Which menu a select press on this node opens *instead of* going up a level -- the port of
///        legacy's `MenuItem* MenuItem::selectButtonPress()` (`origin/main:src/deluge/gui/menu_item/menu_item.h`).
///
/// Returning `nullptr` means "ascend", which is exactly the base class's `return nullptr` arm and
/// exactly what `SoundEditor` reads as `goUpOneLevel()` (`SoundEditor::buttonAction`'s SELECT arm).
///
/// It takes the context and the interpreter's state because the answer is value-dependent for two of the ported
/// overrides: `arpeggiator::PresetMode` opens the custom octave-mode page only on `ArpPreset::CUSTOM`, and on the drum
/// twin of it when a kit row is being edited (`PresetMode::selectButtonPress` in
/// `origin/main:src/deluge/gui/menu_item/arpeggiator/preset_mode.h`); `voice::PolyphonyType` opens the voice count only
/// in `PolyphonyMode::Poly` (`PolyphonyType::selectButtonPress` in
/// `origin/main:src/deluge/gui/menu_item/voice/polyphony.h`). The hook reads the *committed* value through
/// `bindings::read`, not `MenuState`'s in-flight edit copy, because legacy's own overrides call `getValue()` after
/// `writeCurrentValue()` has already run.
///
/// Every `*_chain` hook in `nodes/` has this signature.
/// @param ctx   The menu's context.
/// @param state The interpreter's state.
/// @return The node to open, or null to go up one level.
using SelectChainFn = const Node* (*)(const MenuContext&, const MenuState&);

/// @brief What a list or option widget claims while drawn focused: the select turn and press.
inline constexpr deluge::ui::widgets::core::InputClaims kListInput{.turn = true, .select = true};

/// @brief The pad an item blinks in place of its node's own (`CustomItem::own_blink`).
struct ItemBlink {
	uint8_t x = 0;
	uint8_t y = 0;
	bool valid = false;    ///< false: no pad blinks at all
	uint8_t freq_mask = 1; ///< `setupShortcutBlink`'s frequency: the pad flashes on cycles where `(c & mask) == 0`
};

/// @brief The escape hatch (capped at `kMaxCustomNodes` across the whole tree) for a bespoke item that
///        doesn't fit any `Kind`: the multi-range editor, patch cables, the file selector, and the
///        handful of others.
struct CustomItem {
	virtual ~CustomItem() = default;
	/// @brief Draw the item and claim the UI-state input it owns, returning what it observed for
	///        `MenuScene::after_render`. An item whose body still writes `state.tick.render_resp` itself returns
	///        that field, so the scene's store of the returned value changes nothing for it.
	virtual deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame&, const MenuContext&,
	                                                 MenuState&) const = 0;
	virtual deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent&, const deluge::ui::shell::UiContext&,
	                                         const MenuContext&, MenuState&) const = 0;
	/// @brief The widget-owned inputs `draw` claims while this item is focused, which `MenuScene::owns` answers
	///        with before the render runs. Must match the claims `draw` makes; the shell audits the two.
	/// @return None by default: `handle` sees every input.
	virtual deluge::ui::widgets::core::InputClaims owned_input(const MenuContext&, const MenuState&) const {
		return {};
	}

	/// @brief Declare the button LEDs this item lights while it is the focused screen, over the page buttons' own
	///        (`MenuScene::leds`): the legacy items that light LEDs in `beginSession` and put them out in `endSession`.
	///        Not asked for a horizontal page's column, where legacy's `beginSession` lights nothing. Every tick
	///        redeclares the frame, so leaving the screen puts them out with no hook.
	virtual void leds(deluge::ui::widgets::core::LedFrame& /*f*/, const MenuContext& /*ctx*/,
	                  const MenuState& /*state*/) const {}

	/// @brief The source a range-specific item's range rule is about: its own `source_id_` in `main`'s
	///        `checkPermissionToBeginSessionForRangeSpecificParam(sound, source_id_, ...)`, which can differ from the
	///        menu's (the SAMPLE RECORDER page's REC 2 under oscillator 1's context).
	/// @return Negative for the menu's own source.
	virtual int8_t range_source() const { return -1; }

	/// @par The focus hooks: three names, two questions
	///
	/// **`on_focus`, `on_focus_backward` and `FocusCause` look like three spellings of one
	/// thing, and a contributor has to learn all of them. They are not one thing** What each answers, and when it
	/// fires:
	///
	/// * **Which direction did focus arrive from?** -- answered by *two virtuals*: `on_focus`
	///   (forward) and `on_focus_backward` (returning from a page this item itself opened). Exactly
	///   one of the two fires per focus transition; `MenuScene::ascend` runs the backward one
	///   *instead of* the forward one.
	/// * **Was there a select press on this node's own row?** -- answered by *one discriminator*,
	///   `FocusCause`, scoped per item by `on_focus_is_press()`. It is consulted before
	///   `on_focus`, and decides whether it runs at all.
	///
	/// **Why they are not one mechanism**, in each direction:
	///
	/// * Direction is *two virtuals* rather than one virtual plus a cause because the two arms share
	///   no code in legacy either: `beginSession(navigatedBackwardFrom)` is a body with two disjoint
	///   halves, and every override that has both writes them separately. Two hooks let an item
	///   implement only the arm it has, and the do-nothing default is the right answer for the rest.
	///   One hook plus a cause would make every such item open with a branch on an argument.
	/// * The press question is *a discriminator* rather than a third virtual because no item wants a
	///   **different body** for a shortcut jump or a restore -- it wants the body it already has
	///   **suppressed**. A virtual would force every press-shaped item to write an empty second
	///   override, and the empty one is exactly what a later contributor would fill in by mistake.
	///
	/// Rule of thumb: override a hook when the item **does something different**; consult the cause
	/// when the scene must decide whether the item should act **at all**.

	/// @brief Called when this item becomes the focused node (`ValueSession::enter_leaf`, on `open()`, descending into
	///        a child, and restoring saved state into a leaf) -- mirroring legacy's `MenuItem::beginSession`
	///        (`origin/main:src/deluge/gui/menu_item/menu_item.h`), which every stateful bespoke item overrides to
	///        (re-)initialise itself before its first render of a visit.
	///
	/// Do-nothing default: most items have no state to initialise (`draw`'s own arguments are enough). Fires once per
	/// focus transition, not once per render -- `render_oled`'s `Kind::Custom` arm calls only `draw`, every tick;
	/// this is the one hook a `CustomItem` gets for "I just became the screen", the same distinction `beginSession`
	/// draws from `drawPixelsForOled` in legacy. Examples: `battery::Level::beginSession` resets its charging-heuristic
	/// baseline (`Level::beginSession` in `origin/main:src/deluge/gui/menu_item/battery/level.h`, and see
	/// `nodes::BatteryLevelItem::on_focus`); `midi::Command::beginSession` (twelve items) and
	/// `midi::Devices::beginSession` (which seeds the initially-selected device) are the same case.
	virtual void on_focus(const MenuContext&, MenuState&) const {}

	/// @brief Does a select press on this item's row in a list open what the item opens (`on_focus`) over the list,
	///        never entering the item? Legacy's `shouldEnterSubmenu() == false` on an item whose `selectButtonPress`
	///        opens a UI and answers `NO_NAVIGATION` (#5425's `ResetParamValues`): the list stays focused under it,
	///        and nothing ascends when it closes.
	[[nodiscard]] virtual bool opens_from_list() const { return false; }

	/// @brief Called when this item becomes the focused node again because a page it opened was
	///        left -- legacy's `beginSession(navigatedBackwardFrom != nullptr)` arm.
	///
	/// `on_focus` above is the **forward** arm only: `MenuScene::ascend` runs this instead of it, so
	/// the two never both fire for one transition. That is legacy's own shape --
	/// `SoundEditor::goUpOneLevel` ends in `beginScreen(oldItem)` with a non-null `oldItem`
	/// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), where every other entry passes `nullptr`
	/// -- expressed as two hooks rather than one hook and a discriminator, because
	/// the two arms of every legacy override that has both share no code at all.
	///
	/// Do-nothing default, and that is the *right* answer for almost every item: an item whose legacy backward arm
	/// restores a cursor gets it for free, because the cursor lives in `MenuState::list[depth]` and `ascend`
	/// deliberately leaves that alone. `PatchCablesItem` (legacy's `currentValue = savedVal`,
	/// `origin/main:src/deluge/gui/menu_item/patch_cables.cpp` `PatchCables::beginSession`) and `SourceSelectionItem`
	/// (legacy's "walk back to the source `s`", `SourceSelection::beginSession`
	/// (`origin/main:src/deluge/gui/menu_item/source_selection.cpp`)) are both exactly that case and both stay on the
	/// default; each says so at its own `on_focus`.
	///
	/// **This hook exists because "leave `MenuState` alone" is not always the backward arm.** Skipping `Kind::Custom`
	/// on the way back would be sound only while every chain-source custom item's backward behaviour is "keep what
	/// `MenuState` already holds", and it is not: `gate::Selection`'s backward arm is
	/// `setValue(soundEditor.currentSourceIndex)` (`Selection::beginSession` in
	/// `origin/main:src/deluge/gui/menu_item/gate/selection.h`) and its `selectButtonPress` does **not** write
	/// `currentSourceIndex` on the minimum-off-time row, so legacy puts the cursor back on the last *output* the user
	/// chose and "keep the cursor" puts it back on MINIMUM OFF TIME. See `nodes::GateSelectionItem::on_focus_backward`.
	virtual void on_focus_backward(const MenuContext&, MenuState&) const {}

	/// @brief The focused item's value read again from the model -- legacy's `MenuItem::readValueAgain` /
	///        `readCurrentValue`, which no `beginSession` is part of.
	///
	/// `ValueSession::read_again` raises the redraw itself. Do-nothing default, which is what legacy does for an item
	/// with no override or one that only redraws: the cursor, the list, the edit edge and the walk state stay where the
	/// user left them, and nothing is loaded, written or opened. Override it only where legacy's
	/// `readCurrentValue` takes the value from the model, and then write the value alone, never what `on_focus`
	/// initialises.
	virtual void on_reread(const MenuContext&, MenuState&) const {}

	/// @brief Commit whatever this item has been editing -- `MenuItem::writeCurrentValue`, for a
	///        bespoke item whose value does not live in a `Binding`.
	///
	/// The mirror of `on_focus`: `ValueSession::commit`'s `Kind::Custom` arm calls it, which is
	/// reached from `after_render` when the item set `MenuTick::value_changed` during its render.
	/// That indirection is the point -- a `CustomItem::draw` may not write the model
	/// (`menu_scene.h`: "never mutates the model from `render_oled`"), so an item that edits a value
	/// records the change and this hook performs it, exactly where every other kind's write happens.
	///
	/// Do-nothing default: only the three patch-cable-strength pages have a value with no `Binding`
	/// behind it (`nodes/patch_cables.h`).
	///
	/// @return false where the write was refused: the session reads the stored value back and raises no value
	///         notification for it.
	virtual bool commit(const MenuContext& /*ctx*/, MenuState& /*state*/) const { return true; }
	/// @brief Write what the item staged during this tick's draw that is not its value (the cable strength page's
	///        polarity, `MenuWalkState::pending_polarity`; the DX7 pages' patch and program, `pending_dx_patch` and
	///        `pending_dx_program`; the range picker's edit and default range, `pending_range_edit` and
	///        `pending_default_range`), and clear it. `after_render` calls it once a tick on the
	///        item that was on screen, before any other arm (an exit or a retarget returns early): a draw never writes
	///        the model.
	/// @return Whether a write request was issued (traced as `MenuScene::DrainBand::ItemPending`).
	virtual bool commit_pending(const MenuContext& /*ctx*/, MenuState& /*state*/) const { return false; }

	/// @brief The icon this item's row draws in its **parent's** list -- legacy's
	///        `MenuItem::renderSubmenuItemTypeForOled` (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`), which
	///        `Submenu::drawSubmenuItemsForOled` calls once per visible row
	///        (`Submenu::drawSubmenuItemsForOled` in `origin/main:src/deluge/gui/menu_item/submenu.cpp`).
	///
	/// **The submenu arrow is the default because it is legacy's default**: the base
	/// `MenuItem::renderSubmenuItemTypeForOled` blits `submenuArrowIcon` unconditionally, and only **four** overrides
	/// in the tree replace it -- `Toggle` and `Selection::isToggle()` with a checkbox
	/// (`Toggle::renderSubmenuItemTypeForOled` in `origin/main:src/deluge/gui/menu_item/toggle.h`,
	/// `Selection::renderSubmenuItemTypeForOled` (`origin/main:src/deluge/gui/menu_item/selection.h`); bodies at
	/// `Toggle::renderSubmenuItemTypeForOled` (`origin/main:src/deluge/gui/menu_item/toggle.cpp`),
	/// `Selection::renderSubmenuItemTypeForOled` (`origin/main:src/deluge/gui/menu_item/selection.cpp`)), and
	/// `midi::device_definition::Linked` and `HideUnlabeled` with a checkbox of their own
	/// (`origin/main:src/deluge/gui/menu_item/midi/device_definition/linked.h`,
	/// `origin/main:src/deluge/gui/menu_item/midi/device_definition/hide_unlabeled.h`). A bespoke item whose legacy
	/// class overrides none of those therefore draws the arrow, whatever it is.
	///
	/// Counted, not asserted: `grep -rn renderSubmenuItemTypeForOled src/deluge/` is seven hits -- the base declaration
	/// (`origin/main:src/deluge/gui/menu_item/menu_item.h`) and its definition
	/// (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`), the `Submenu` call site
	/// (`Submenu::drawSubmenuItemsForOled` in `origin/main:src/deluge/gui/menu_item/submenu.cpp`), and the four
	/// overrides above.
	///
	/// The free function `row_icon` (`menu/present.cpp`) asks this hook for every `Kind::Custom` node,
	/// so a bespoke node draws the same row icon its legacy class does.
	///
	/// @param ctx The menu context, for an item whose icon is value-dependent (the checkbox arms
	///            above are: `MidiDeviceLinkedItem` reads whether a definition file is linked).
	/// @return The icon, or `nullptr` for a row that draws none. Returning `nullptr` also gives the label the full row
	///         width, exactly as legacy's `endX` does (`Submenu::drawSubmenuItemsForOled` in
	///         `origin/main:src/deluge/gui/menu_item/submenu.cpp`:
	///         `OLED_MAIN_WIDTH_PIXELS - getSubmenuItemTypeRenderLength()`), so it is not merely "the icon is hidden".
	virtual const deluge::ui::gfx::oled::Icon* row_icon(const MenuContext&) const {
		return &deluge::ui::gfx::oled::icons::submenuArrow;
	}

	/// @brief The text legacy's `renderSubmenuItemTypeForOled` draws two rows under this item's row, or empty for none:
	///        `midi::device_definition::Linked` writes the linked file's name there
	///        (`ui::widgets::oled::ListRow::below`).
	/// @param ctx The menu context.
	/// @param out Where the text is written.
	/// @return The text, in @p out; empty for none.
	virtual std::string_view row_note(const MenuContext& /*ctx*/, std::span<char> /*out*/) const { return {}; }

	/// @brief Is this a stand-in for an item that is not implemented yet, rather than the real thing?
	///
	/// The tables name every legacy bespoke item so the tree's *shape* is complete, even where the
	/// item's implementation is not written. Such a node points at a shared placeholder (`nodes::kPending`) that draws
	/// the item's title and consumes nothing.
	///
	/// A null `custom` would be worse -- nothing would render, and `validate.h`'s `NullCustom` rule
	/// exists precisely to catch that -- but a placeholder is still not a finished item, so
	/// `validate_tree` reports one (`Issue::Kind::PlaceholderCustom`).
	///
	/// @note **No node in the shipped tree answers true** (`validate.h`'s
	///       `kPendingCustomNodes` is 0), and no option suppresses the rule. This hook and `nodes::kPending` stay: they
	///       are what a *future* table declaring a shape before its item exists reaches for, and the rule now reports
	///       such a node with nothing able to turn it off.
	virtual bool is_placeholder() const { return false; }

	/// @brief Does this item's `on_focus` stand in for a **press** rather than for `beginSession`?
	///
	/// `on_focus` is `beginSession`, and `MenuScene` runs it on every focus transition -- a descent
	/// from the parent list, a `SceneId` deep link, the shortcut-pad jump, and `restore_state`
	/// rebuilding a saved path. Legacy runs `beginSession` on all of those too
	/// (`SoundEditor::focusRegained` -> `beginScreen`, `origin/main:src/deluge/gui/ui/sound_editor.cpp`), so
	/// for an item that *initialises* itself there the port matches and this stays false.
	///
	/// **It must be true for an item whose `on_focus` is really `selectButtonPress`.** Legacy has items whose entire
	/// body is a press handler and which `SoundEditor` therefore never navigates into (`shouldEnterSubmenu() == false`,
	/// the `else` of that test in `SoundEditor::buttonAction`, `origin/main:src/deluge/gui/ui/sound_editor.cpp`); the
	/// port has no equivalent of that flag, so it descends for one tick and acts from `on_focus` (`nodes/actions.h`).
	/// That works for a press on this item's own row and is wrong for every other way in: a restore, a deep link **or a
	/// shortcut-pad jump** would run the press with no press on that row behind it -- the jump is a press, but on a
	/// grid pad. Legacy guards the same case explicitly -- `Toggle::selectButtonPress` returns without toggling when
	/// the item is already the current one (`Toggle::selectButtonPress` in
	/// `origin/main:src/deluge/gui/menu_item/toggle.h`), which is precisely "we got here without a press on our row".
	/// With this true, `ValueSession::enter_leaf` runs `on_focus` only for `FocusCause::RowPress`, whose two values are
	/// named for exactly this question.
	///
	/// @note The line is **"does it act without a press"**, not "does it do anything". The items
	///       that open a scene -- `EditNameItem`, `ContextMenuItem`, the nine in `nodes/sample.h` --
	///       keep this false on purpose: their legacy classes do their work in `beginSession` and
	///       legacy re-fires them on a re-entry too, which is the behaviour
	///       `MenuScene::restore_state` argues at its own site and `rename_scene_spec.cpp` pins.
	///       Opening a scene the user can back out of is not the same as writing the model or
	///       firing a one-shot verb.
	virtual bool on_focus_is_press() const { return false; }

	/// @name MIDI-learn hooks -- the port of `MenuItem`'s own learn overrides.
	///
	/// Legacy declares these on `MenuItem` itself (`origin/main:src/deluge/gui/menu_item/menu_item.h`:
	/// `allowsLearnMode`, `shouldBlinkLearnLed`, `learnNoteOn`, `learnProgramChange`, `learnCC`,
	/// `unlearnAction`), all with do-nothing/false defaults, and `SoundEditor` calls them on
	/// `getCurrentMenuItem()` without asking what class it is. The port puts them on `CustomItem` for bespoke items
	/// (the twelve `nodes::MidiCommandItem`s) and on `Node::learn`/`Node::unlearn` for plain ones.
	///
	/// Each answers whether it learned (or forgot) anything; whether the message was used is `MenuLearn::offer`'s
	/// answer, which uses every learn message while learning whatever the item did. Every default here is "learned
	/// nothing", so no other `CustomItem` changes.
	///
	/// @note A MIDI message reaches these in the menu's learn mode, through `MenuLearn::offer`; see
	///       `gui/ui/shell_host_ui.h`'s `@par MIDI learn` for the route.
	/// @{

	/// @brief Bind a note-on to whatever this item learns.
	/// @param ctx     The menu's context, whose ports take the learn.
	/// @param device  The device it arrived on.
	/// @param channel Its channel, or the MPE zone the port mapped it to.
	/// @param note    Its note number.
	/// @return Whether it learned.
	virtual bool learn_note_on(const MenuContext& /*ctx*/, deluge::midi::DeviceId /*device*/, int32_t /*channel*/,
	                           int32_t /*note*/) const {
		return false;
	}

	/// @brief Bind a CC to whatever this item learns.
	/// @param ctx     The menu's context, whose ports take the learn.
	/// @param device  The device it arrived on.
	/// @param channel Its channel, or the MPE zone the port mapped it to.
	/// @param cc      The controller number.
	/// @param value   The controller value.
	/// @return Whether it learned.
	virtual bool learn_cc(const MenuContext& /*ctx*/, deluge::midi::DeviceId /*device*/, int32_t /*channel*/,
	                      int32_t /*cc*/, int32_t /*value*/) const {
		return false;
	}

	/// @brief Bind a program change to whatever this item learns.
	/// @param ctx     The menu's context, whose ports take the learn.
	/// @param device  The device it arrived on.
	/// @param channel Its channel.
	/// @param program The program number.
	/// @return Whether it learned: false for a refusal.
	virtual bool learn_program_change(const MenuContext& /*ctx*/, deluge::midi::DeviceId /*device*/,
	                                  int32_t /*channel*/, int32_t /*program*/) const {
		return false;
	}

	/// @brief Forget what this item learned -- `MenuItem::unlearnAction`.
	/// @param ctx The menu's context, whose ports take the unlearn.
	/// @return Whether it has anything to forget.
	virtual bool unlearn(const MenuContext& /*ctx*/) const { return false; }

	/// @brief Does this item want the LEARN LED blinking while it is focused?
	///        `MenuItem::shouldBlinkLearnLed`, which `SoundEditor::buttonAction` and `SoundEditor::updatePadLightsFor`
	///        read (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	virtual bool wants_learn_blink() const { return false; }

	/// @brief The patched param whose shortcut pad blinks while this item is focused and has no pad of its own --
	///        `MenuItem::getIndexOfPatchedParamToBlink` (`SoundEditor::updatePadLightsFor` in
	///        `origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	/// @return The param, or 255 for none.
	virtual uint8_t patched_param_to_blink(const MenuContext& /*ctx*/, const MenuState& /*state*/) const { return 255; }

	/// @brief The pad this item blinks itself, every other cycle and with no source pads, in place of whatever its node
	///        would blink -- an item that sets the blink up in its own `readValueAgain`, as `DxParam` does with
	///        `soundEditor.setupShortcutBlink(x, y, 1)`.
	/// @return The pad (`ItemBlink::valid` false for none), or nothing to leave the blink to the node.
	virtual std::optional<ItemBlink> own_blink(const MenuContext& /*ctx*/, const MenuState& /*state*/) const {
		return std::nullopt;
	}

	/// @brief A Shift + main-pad press on this item's page, asked before the pad is a shortcut at all -- an item with a
	///        pad layout of its own, as `DxParam::potentialShortcutPadAction` is.
	/// @return True when the press is the item's: the menu takes it and goes nowhere.
	virtual bool shortcut_pad(const MenuContext& /*ctx*/, MenuState& /*state*/, uint8_t /*x*/, uint8_t /*y*/) const {
		return false;
	}

	/// @brief How the patching-source pad for @p source blinks while this item is focused --
	///        `MenuItem::shouldBlinkPatchingSourceShortcut` (`SoundEditor::updateSourceBlinks` in
	///        `origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	/// @param colour Set to the flash colour when it is not the default.
	/// @return The frequency mask (0 every cycle, 3 every fourth), or 255 for no blink.
	/// @brief SHIFT and the patching-source pad for @p source while this item is focused --
	///        `MenuItem::patchingSourceShortcutPress` (`SoundEditor::potentialShortcutPadAction` in
	///        `origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	/// @param previous_held Another patching-source pad is held (`isOtherModSourcePadPressed`).
	/// @param open          Set to the node to open when the answer is `SourcePress::Open`.
	virtual SourcePress source_press(const MenuContext& /*ctx*/, MenuState& /*state*/, PatchSource /*source*/,
	                                 bool /*previous_held*/, const Node*& /*open*/) const {
		return SourcePress::Unhandled;
	}

	/// @brief What a patching-source pad patches to while this item is focused --
	///        `MenuItem::getPatchingSourceShortcutTarget` (`origin/main:src/deluge/gui/menu_item/menu_item.h`). Read by
	///        the SHIFT overlay's source column.
	/// @param previous_held Another patching-source pad is held.
	virtual SourceTarget source_target(bool /*previous_held*/) const { return SourceTarget::Parameter; }

	/// @brief How long this item's shortcut blink waits after the item opens or its list cursor moves -- the throttle
	///        in `PatchCables::blinkShortcutsSoon` (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp`), so
	///        scrolling a list is not a storm of flashes.
	/// @return Milliseconds; 0 for none.
	virtual uint16_t blink_delay_ms() const { return 0; }

	/// @brief Is this item a patch cable's strength -- `getParamKind() == Kind::PatchCable`? Such an item never
	///        arms the second shortcut layer, and on it a second press of the active source takes the source's second
	///        layer.
	virtual bool is_patch_cable() const { return false; }

	virtual uint8_t source_blink(const MenuContext& /*ctx*/, const MenuState& /*state*/, PatchSource /*source*/,
	                             deluge::ui::widgets::grid::FlashColour& /*colour*/) const {
		return 255;
	}

	/// @brief Does the legacy item derive from `Value`, whose select turn uses a held Select press up
	///        (`Value::selectEncoderAction`, `origin/main:src/deluge/gui/menu_item/value.h`)? A list item derived from
	///        `MenuItem` or `Submenu` moves its cursor without using the press up.
	virtual bool is_value() const { return false; }

	/// @brief Which automatable parameter a CC would bind to on this item -- `getLearningThing()`
	///        for a bespoke item whose answer is not a `Binding::param`.
	///
	/// The *other* learn path (see `MenuScene::learn_target`'s note): `bindings::learn_target` reads
	/// `Node::bind.param`, which is enough for every `PatchedParam`/`UnpatchedParam` node, but the three
	/// patch-cable-strength pages have no `ParamRef` at all -- their descriptor is assembled at read time from
	/// `MenuState`'s `patching_param` / `patch_source` / `patch_range_source` (`Regular::getLearningThing` in
	/// `origin/main:src/deluge/gui/menu_item/patch_cable_strength/regular.cpp`, `Range::getLearningThing` in
	/// `origin/main:src/deluge/gui/menu_item/patch_cable_strength/range.cpp`). Hence the two arguments: unlike every
	/// other hook here, the answer is a function of where the user navigated, not of the item alone.
	///
	/// A null descriptor (the default) means "this item has nothing to learn", which is what
	/// `MenuScene::learn_target` falls back from to `bindings::learn_target`.
	virtual deluge::synth::CableTarget learn_descriptor(const MenuContext&, const MenuState&) const { return {}; }
	/// @}

	/// @name Automation
	/// @{
	/// @brief Whether shift + select on this item deletes its param's automation, as on legacy's `Automation` items
	/// (`Automation::selectButtonPress` in `origin/main:src/deluge/gui/menu_item/automation/automation.cpp`).
	virtual bool is_automation_item() const { return false; }
	/// @brief The address of the param whose automation shift + select deletes; nullopt where the menu edits none.
	virtual std::optional<deluge::project::ParamAddress> automation_address(const MenuContext& /*ctx*/,
	                                                                        const MenuState& /*state*/) const {
		return std::nullopt;
	}
	/// @}
};

/// @brief One menu item or submenu, as plain data.
///
/// `children` is only ever populated by `submenu()` -- a `dynamic_children`/`dynamic_names` node
/// has no *static* children, so `assign_node_ids` (which walks `children` and `chain_targets`)
/// never reaches, and can never address by id, whatever those hooks produce at render time (spec
/// E §4's dynamic submenus are resolved then, not ahead of time).
struct Node {
	uint16_t name = 0;
	uint16_t title = 0;
	Kind kind = Kind::Submenu;
	Hint hint = Hint::None;
	Layout layout = Layout::Vertical;
	Binding bind{};
	std::span<const Node* const> children{};
	RelevantFn relevant = nullptr;
	/// @brief On a target node, `relevant` answers alone instead of narrowing where the descriptor applies: for a
	///        legacy `isRelevant` that asks only what the editor edits, where the target's owner may not hold the
	///        setting (`with_own_relevance`).
	bool relevance_replaces_target = false;
	DynamicChildrenFn dynamic_children = nullptr;
	const CustomItem* custom = nullptr;

	/// @brief The select-press chain hook (`SelectChainFn`), or null for "a select press ascends".
	SelectChainFn select_chain = nullptr;

	/// @brief Every node `select_chain` is allowed to return, as static data.
	///
	/// **Why a span beside the hook, rather than the hook alone.** `select_chain` is a function of a
	/// live `MenuContext`, so nothing that walks the tree ahead of time can call it -- and the tree
	/// *is* walked ahead of time, three times: `assign_node_ids` numbers it, `validate_tree` checks
	/// it, and the menu dump prints it. Legacy has four pages that no submenu literal names at
	/// all and that a chain is the *only* way to reach (`arpOctaveModeToNoteModeMenu` and its three
	/// relatives, `origin/main:src/deluge/gui/ui/menus.cpp`), plus three more under the settings root (`cvSubmenu`,
	/// `gateModeMenu`, `gateOffTimeMenu`). Without a static spelling of "these are the possible
	/// answers" every one of those would be an unnumbered, unvalidated, undumped node -- so
	/// `SceneId::arg` could not name a chained page and `MenuScene::on_enter` could not restore one.
	///
	/// Set it and `select_chain` together (`with_select_chain`); `validate_tree` reports
	/// `Flag::ChainTargetsMismatch` if only one of the two is present. Listing a node here that the
	/// hook never returns is harmless but pointless -- it makes the page reachable and numbered
	/// while nothing can navigate to it.
	std::span<const Node* const> chain_targets{};

	uint8_t slots = 1;

	/// @brief Is this item "only relevant to some note ranges"? The port of `MenuItem::isRangeDependent()`
	/// (`origin/main:src/deluge/gui/menu_item/menu_item.h`).
	///
	/// The legacy items that override it to true are `sample::Transpose`
	/// (`origin/main:src/deluge/gui/menu_item/sample/transpose.h`) and `LoopPoint`
	/// (`origin/main:src/deluge/gui/menu_item/sample/loop_point.h`) and the picker itself
	/// (`origin/main:src/deluge/gui/menu_item/multi_range.h` `MultiRange::isRangeDependent`, not set on
	/// `nodes::multi_range`, whose own answers are spelled where they are read). It decides whether the selected range
	/// survives a horizontal page's session (`menu::begin_submenu_range`) and whether the root highlights the range's
	/// notes (`rangeDependentMenuOpen`). Every item that sets it also sets `range_specific`.
	bool range_dependent = false;

	/// @brief Does this item's permission check go through the range rule? The port of the overrides of
	///        `checkPermissionToBeginSession` that end in
	///        `SoundEditor::checkPermissionToBeginSessionForRangeSpecificParam`
	///        (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
	///
	/// This, not "has a `bind.param`", is what makes the menu's permission rule fire
	/// (`menu::permission_for`), and what allocates a source's first range on open. The distinction matters: an
	/// ordinary patched param such as LPF frequency lives on the `Sound` and is editable on a multisampled synth
	/// without picking a range first, while a range-specific item's value lives in the range itself and has nowhere
	/// to go until one is chosen.
	///
	/// Four legacy classes route through the rule: the two that set `range_dependent` and `FileSelector` and
	/// `osc::AudioRecorder`, which do not override `isRangeDependent()`.
	bool range_specific = false;

	/// @brief Does this item open itself directly from a horizontal page, bypassing the normal
	///        range-picker gate and column-press notification? Main's
	///        `MenuItem::allowToBeginSessionFromHorizontalMenu()` (default false,
	///        `origin/main:src/deluge/gui/menu_item/menu_item.h`).
	///
	/// Six legacy classes override it to true: five scene openers -- `FileSelector`
	/// (`origin/main:src/deluge/gui/menu_item/file_selector.h`), `osc::AudioRecorder`
	/// (`origin/main:src/deluge/gui/menu_item/osc/audio_recorder.h`), `sample::Start` / `sample::End`
	/// (`origin/main:src/deluge/gui/menu_item/sample/start.h`, `origin/main:src/deluge/gui/menu_item/sample/end.h`) and
	/// `audio_clip::SampleMarkerEditor` (`origin/main:src/deluge/gui/menu_item/audio_clip/sample_marker_editor.h`), the
	/// nodes `nodes/sample.h` builds from `FileBrowserItem`/`MarkerItem`/`AudioRecorderItem` -- and
	/// `PatchCableStrength` (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.h`), whose two fixed columns
	/// are `nodes::vibrato` and `nodes::sidechain_volume` (`nodes::fixed_cable_column`).
	///
	/// Two legacy call sites read it, both on a `Layout::Horizontal` page's *button* paths, and
	/// answer two different questions with it:
	///
	///   - `HorizontalMenu::handleInstrumentButtonPress`'s new-focus tail
	///     (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`):
	///     `MUST_SELECT_RANGE && !allowToBeginSessionFromHorizontalMenu()` opens the range picker. When this is true
	///     the picker is skipped entirely -- the column is simply focused and notified, exactly as
	///     `Permission::Yes`/`No` are -- because the item is about to open *itself*, not the value the picker would
	///     have been for.
	///   - `HorizontalMenu::handleItemAction`'s already-focused press: a plain value
	///     column (this bit false, not a submenu) has its own `selectButtonPress()` called and
	///     stays; a submenu OR a column with this bit true is instead entered -- permission,
	///     `MUST_SELECT_RANGE` (unconditionally here; the bit does not suppress *this* range check,
	///     only the new-focus one above), then `enterSubmenu`.
	///
	/// A select press reads it too: `Submenu::selectButtonPress`'s horizontal forward
	/// (`origin/main:src/deluge/gui/menu_item/submenu.cpp`, #4854) returns the focused column itself when this is true,
	/// and the select arm enters it the general way, which is `MenuScene::after_render_navigation`'s `column_press` arm
	/// calling `enter_child`.
	bool allow_session_from_horizontal = false;

	/// @brief Does a select press or an already-focused button press flip this column's value in place and stay, rather
	///        than chaining or ascending? The port of `Selection::isToggle()`
	///        (`origin/main:src/deluge/gui/menu_item/selection.h`, default false) for the subclasses that override it
	///        to true.
	///
	/// `Selection::selectButtonPress()` (`origin/main:src/deluge/gui/menu_item/selection.h`) has the same shape as
	/// `Toggle:: selectButtonPress` (`origin/main:src/deluge/gui/menu_item/toggle.h`): when the page, not the item, is
	/// current, it calls `toggleValue()` (a no-op unless `isToggle()`) and returns `NO_NAVIGATION`. Six legacy classes
	/// override `isToggle()` to true: `arpeggiator::Mode` (`origin/main:src/deluge/gui/menu_item/arpeggiator/mode.h`),
	/// `arpeggiator::IncludeInKitArp` (`origin/main:src/deluge/gui/menu_item/arpeggiator/include_in_kit_arp.h`) and
	/// `runtime_feature::SettingToggle` (`origin/main:src/deluge/gui/menu_item/runtime_feature/setting.h`, its
	/// `isToggle()` override) sit only on vertical pages in the shipped tree and are never reached as a horizontal
	/// column; the three that do are `delay::PingPong` (`origin/main:src/deluge/gui/menu_item/delay/ping_pong.h`,
	/// ported `delay_ping_pong`, on `delay`/`global_delay`), `randomizer::RandomizerLock`
	/// (`origin/main:src/deluge/gui/menu_item/randomizer/randomizer_lock.h`, ported `randomizer_lock`, on `randomizer`)
	/// and `sample::PitchSpeed` (`origin/main:src/deluge/gui/menu_item/sample/pitch_speed.h`, ported
	/// `sample<i>_pitch_speed`, on `source<i>`/ `audio_clip_sample`) -- all three `Kind::Enum`, which is why this
	/// cannot simply be folded into `Kind::Toggle`'s own existing check: the flip itself is identical (write the bound
	/// value's logical negation), but the `Kind` these three carry is `Enum`, for their two-option text (an off/on
	/// choice list), not `Toggle`'s dedicated switch glyph.
	///
	/// Consulted in exactly the same two places `Kind::Toggle` already was: the `column_press` arm
	/// (a select press) and `handle()`'s already-focused button press, both alongside `column->kind
	/// == Kind::Toggle` rather than replacing it -- a `Kind::Toggle` node does not also set this.
	bool selection_is_toggle = false;

	/// @brief Does a press on this item's row in a list flip it in place and stay on the list? The port of
	///        `shouldEnterSubmenu() == false` on a toggle `Selection`: `arpeggiator::Mode`,
	///        `arpeggiator::IncludeInKitArp` and `randomizer::RandomizerLock`.
	///
	/// `SoundEditor::buttonAction`'s SELECT arm never enters such an item: it calls its `selectButtonPress`, which
	/// flips it (`Selection::toggleValue` (`origin/main:src/deluge/gui/menu_item/selection.h`)) and answers
	/// `NO_NAVIGATION`. Every `Kind::Toggle` behaves so without this flag (`Toggle::shouldEnterSubmenu`);
	/// `delay::PingPong` and `sample::PitchSpeed` are toggles too but keep the default, so their rows open their page.
	/// Set beside `selection_is_toggle`, never instead of it.
	bool flips_in_list = false;

	/// @brief Does a select press on this horizontal column stay on the page when its `select_chain` answers null?
	///
	/// `Selection::selectButtonPress` from a page answers `NO_NAVIGATION` whatever the selection is, so a choice
	/// column with no chain stays (`stays_on_page`). A chained one follows its own override: `osc::Type` and
	/// `arpeggiator::PresetMode` return null when they have nowhere to go (the page goes up), while
	/// `voice::PolyphonyType` falls back to `Selection::selectButtonPress()` (the page stays), which this flag says.
	bool chain_falls_back_to_selection = false;

	/// @brief Legacy's `MenuItem::usesAffectEntire()` (`origin/main:src/deluge/gui/menu_item/menu_item.h`) for an item
	///        whose binding does not say so: AFFECT ENTIRE held on it in a kit row's menu is the hold mode that writes
	///        every drum, not the clip's own toggle. A PATCHED or unpatched param answers true without it
	///        (`node_uses_affect_entire`).
	bool uses_affect_entire = false;

	/// @brief The column is the item's full option list across the page under a rule, as its leaf screen draws it:
	///        legacy's four-slot `Selection`s whose `renderInHorizontalMenu` is `drawPixelsForOled`.
	bool option_list_column = false;

	/// @brief The column label is the short form of the name (`gui/l10n/short_label.h`): legacy's `getColumnLabel`
	///        overrides on the arpeggiator, randomizer and modulator items.
	bool short_column_label = false;
	/// @brief A column shows each option's short form: legacy's `getOptions(OptType::SHORT)` overrides.
	bool short_options = false;
	/// @brief The column label's string, when legacy's `getColumnLabel` names one other than the node's name; 0 for
	///        the name.
	uint16_t column_name = 0;
	/// @brief On a horizontal page, irrelevant columns keep their place and draw a dash: legacy's
	///        `HorizontalMenu::Layout::FIXED` (`HorizontalMenu::preparePaging` in
	///        `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`, `HorizontalMenu::renderMenuItems`). A
	///        vertical list still drops them.
	bool fixed_columns = false;
	/// @brief A horizontal page whose children are member pages, listed as one run of columns: main's
	///        `HorizontalMenuGroup` (`origin/main:src/deluge/gui/menu_item/horizontal_menu_group.h`). Each member's
	///        first column starts a page, and the page title is the focused column's member's.
	bool is_group = false;
	/// @brief The column draws its label: false where legacy's `showColumnLabel()` is.
	bool show_column_label = true;
	/// @brief An edit on the column raises the value notification: false where legacy's `showNotification()` is.
	bool show_notification = true;
	/// @brief LEARN enters learn mode on this item: legacy's `allowsLearnMode()` overrides on items with no param to
	///        learn (the MIDI commands and MIDI-follow channels). An item with a learn target allows it anyway.
	bool allows_learn_mode = false;
	/// @brief The item's own MIDI learn, for a plain item; null for none. A `CustomItem` learns through its members.
	LearnFn learn = nullptr;
	/// @brief The item's own unlearn, beside `learn`; null for none.
	UnlearnFn unlearn = nullptr;

	/// @brief The number that fills the `*` placeholder in this node's name and title: legacy's
	///        `FormattedTitle` argument (`origin/main:src/deluge/gui/menu_item/formatted_title.h`).
	///
	/// 0 for none, which leaves the text as looked up; `kTitleArgSourceIndex` for the menu
	/// context's `source_index` plus one, the output a CV or gate selector chose. See `node_text`
	/// (`present.h`) for the substitution.
	uint8_t title_arg = 0;
	/// @brief The page's title by visible page (`PageTitleFn`'s own doc). Null: the static title on every page.
	PageTitleFn page_title = nullptr;
	/// @brief The page drawn whole in place of its columns (`PagePresentFn`'s own doc). Null: the columns draw.
	PagePresentFn page_present = nullptr;
	/// @brief How many of the page's first columns `page_present`'s drawing stands in place of: with the focus past
	/// them the columns
	///        draw, as `EnvelopeMenu`'s settings page does after its graph.
	uint8_t page_draw_columns = 255;
};

/// @brief `Node::title_arg`'s value for "the context's `source_index` plus one".
inline constexpr uint8_t kTitleArgSourceIndex = 0xFF;

/// @brief `n` with `title_arg` set to @p arg -- a post-hoc modifier, like `with_range_dependent`,
///        for the nodes whose legacy item is a `FormattedTitle`.
constexpr Node with_title_arg(Node n, uint8_t arg) {
	n.title_arg = arg;
	return n;
}

/// @brief `n` with `range_dependent` and `range_specific` set -- a `constexpr` post-hoc modifier rather than a
///        trailing argument on all nine builders.
///
/// Only a handful of nodes in the whole tree are range-dependent (the ones named on `Node::range_dependent`), so
/// paying for the flag in every builder signature would be the wrong trade: `with_range_dependent(param(...))` reads
/// as the exception it is, and no existing call site or `static_assert` changes.
constexpr Node with_range_dependent(Node n) {
	n.range_dependent = true;
	n.range_specific = true;
	return n;
}

/// @brief `n` with `range_specific` set alone: an item whose permission check goes through the range rule but which
///        is not range-dependent (`Node::range_specific`).
constexpr Node with_range_specific(Node n) {
	n.range_specific = true;
	return n;
}

/// @brief `n` with `allow_session_from_horizontal` set -- the counterpart of an override of main's
///        `MenuItem::allowToBeginSessionFromHorizontalMenu() { return true; }`
///        (`origin/main:src/deluge/gui/menu_item/menu_item.h`), a post-hoc
///        modifier for the same reason `with_range_dependent` is one: a handful of nodes in the whole
///        tree set it, so the other builders keep their signatures.
constexpr Node with_allow_session_from_horizontal(Node n) {
	n.allow_session_from_horizontal = true;
	return n;
}

/// @brief `n` with `selection_is_toggle` set -- the port of `Selection::isToggle() { return true;
///        }`, a post-hoc modifier for the same reason `with_range_dependent` is one: five nodes
///        in the whole tree set it.
constexpr Node with_selection_is_toggle(Node n) {
	n.selection_is_toggle = true;
	return n;
}

/// @brief `n` with `flips_in_list` set (`Node::flips_in_list`).
constexpr Node with_flips_in_list(Node n) {
	n.flips_in_list = true;
	return n;
}

/// @brief `n` with `chain_falls_back_to_selection` set (`Node::chain_falls_back_to_selection`).
constexpr Node with_chain_falls_back_to_selection(Node n) {
	n.chain_falls_back_to_selection = true;
	return n;
}

/// @brief Whether a press on @p n's row in a list flips it in place rather than entering it: a `Toggle`, or a toggle
///        `Selection` that never enters (`Node::flips_in_list`).
constexpr bool flips_in_place(const Node& n) {
	return n.kind == Kind::Toggle || n.flips_in_list;
}

/// @brief Whether a select press on @p n's horizontal column, its chain (if any) answering null, stays on the page:
///        every `Kind::Enum` is a `Selection`, whose `selectButtonPress` from a page answers `NO_NAVIGATION`.
constexpr bool stays_on_page(const Node& n) {
	return n.kind == Kind::Enum && (n.select_chain == nullptr || n.chain_falls_back_to_selection);
}

/// @brief `n` with @p rel as its whole relevance (`relevance_replaces_target`).
constexpr Node with_own_relevance(Node n, RelevantFn rel) {
	n.relevant = rel;
	n.relevance_replaces_target = true;
	return n;
}

/// @brief `n` with `uses_affect_entire` set.
constexpr Node with_affect_entire(Node n) {
	n.uses_affect_entire = true;
	return n;
}

/// @brief Legacy's `usesAffectEntire()` for one item: every `patched_param::Integer` and `UnpatchedParam` (the
///        Patched and UnpatchedSound bindings, the learn-only ones of the transposes included, and the
///        UnpatchedGlobal bindings whose param is what they edit), and the items marked with `with_affect_entire`.
///        The audio clip's transpose only learns its global param: its legacy item is no `UnpatchedParam`.
constexpr bool node_uses_affect_entire(const Node& n) {
	using deluge::ui::scenes::bind::ParamTable;
	const bool edits_its_param =
	    n.bind.get == nullptr
	    && (!n.bind.target.valid() || n.bind.target.kind == deluge::ui::scenes::bind::Target::Kind::PARAM);
	return n.uses_affect_entire
	       || (n.bind.param.valid()
	           && (n.bind.param.table == ParamTable::SOUND || n.bind.param.table == ParamTable::ARP))
	       || (n.bind.param.valid() && n.bind.param.table == ParamTable::CHAIN && edits_its_param);
}

/// @brief `n` with `option_list_column` set.
constexpr Node with_option_list_column(Node n) {
	n.option_list_column = true;
	return n;
}

/// @brief `n` with `short_column_label` set.
constexpr Node with_short_column_label(Node n) {
	n.short_column_label = true;
	return n;
}

/// @brief `n` with `short_options` set.
constexpr Node with_short_options(Node n) {
	n.short_options = true;
	return n;
}

/// @brief `n` with its column labelled @p name (`Node::column_name`).
constexpr Node with_column_name(Node n, uint16_t name) {
	n.column_name = name;
	return n;
}

/// @brief `n` with its irrelevant columns kept in place (`Node::fixed_columns`).
constexpr Node with_fixed_columns(Node n) {
	n.fixed_columns = true;
	return n;
}

/// @brief `n` with its column drawn without a label (`Node::show_column_label`).
constexpr Node without_column_label(Node n) {
	n.show_column_label = false;
	return n;
}

/// @brief `n` with no value notification on a column edit (`Node::show_notification`).
constexpr Node without_notification(Node n) {
	n.show_notification = false;
	return n;
}

/// @brief `n` with `allows_learn_mode` set.
constexpr Node with_learn_mode(Node n) {
	n.allows_learn_mode = true;
	return n;
}

/// @brief `n` learning MIDI through @p learn and forgetting it through @p unlearn, with learn mode allowed.
constexpr Node with_learn(Node n, LearnFn learn, UnlearnFn unlearn = nullptr) {
	n.allows_learn_mode = true;
	n.learn = learn;
	n.unlearn = unlearn;
	return n;
}

/// @brief `n` drawn whole, as @p fn presents it, in place of its columns (`Node::page_present`).
constexpr Node with_page_present(Node n, PagePresentFn fn, uint8_t columns = 255) {
	n.page_present = fn;
	n.page_draw_columns = columns;
	return n;
}

/// @brief `n` with its title on each page computed by @p fn (`Node::page_title`).
constexpr Node with_page_title(Node n, PageTitleFn fn) {
	n.page_title = fn;
	return n;
}

/// @brief `n` with its name and title computed by @p fn (`Binding::name_text`).
constexpr Node with_name_text(Node n, ValueTextFn fn) {
	n.bind.name_text = fn;
	return n;
}

/// @brief `n` with its column drawn by @p draw (`Binding::column_draw`).
constexpr Node with_column_draw(Node n, ColumnDrawFn draw) {
	n.bind.column_draw = draw;
	return n;
}

/// @brief A `ReverseFn` answering true: the turn is always reversed on a horizontal page.
inline bool reverse_always(const MenuContext&) {
	return true;
}

/// @brief `n` with its horizontal select step @p step (`Binding::horizontal_step`).
constexpr Node with_horizontal_step(Node n, HorizontalStep step) {
	n.bind.horizontal_step = step;
	return n;
}

/// @brief `n` whose full-screen cursor starts on place @p pos (`Binding::default_edit_pos`).
constexpr Node with_default_edit_pos(Node n, int8_t pos) {
	n.bind.default_edit_pos = pos;
	return n;
}

/// @brief `n` naming some of its full-screen decimal values with @p word (`Binding::decimal_word`).
constexpr Node with_decimal_word(Node n, ValueTextFn word) {
	n.bind.decimal_word = word;
	return n;
}

/// @brief `n` whose full-screen turn up from below zero restarts at minus the step
///        (`Binding::decimal_restart_from_negative`).
constexpr Node with_decimal_restart_from_negative(Node n) {
	n.bind.decimal_restart_from_negative = true;
	return n;
}

/// @brief `n` wrapping past its ends on a horizontal page (`Binding::wrap_in_horizontal`).
constexpr Node with_wrap_in_horizontal(Node n) {
	n.bind.wrap_in_horizontal = true;
	return n;
}

/// @brief `n` with its horizontal select turn reversed when @p reverse answers true (`Binding::reverse_in_horizontal`).
constexpr Node with_reverse_in_horizontal(Node n, ReverseFn reverse) {
	n.bind.reverse_in_horizontal = reverse;
	return n;
}

/// @brief `n` with @p suffix after its notification text (`Binding::notification_suffix`).
constexpr Node with_notification_suffix(Node n, NotificationSuffixFn suffix) {
	n.bind.notification_suffix = suffix;
	return n;
}

/// @brief `n` naming its sync levels against @p magnitude's answer (`Binding::sync_name_magnitude`).
constexpr Node with_sync_name_magnitude(Node n, TickMagnitudeFn magnitude) {
	n.bind.sync_name_magnitude = magnitude;
	return n;
}

/// @brief `n` turning its value with @p turn while it answers (`Binding::turn`).
constexpr Node with_turn(Node n, TurnFn turn) {
	n.bind.turn = turn;
	return n;
}

/// @brief `n` naming its full-screen value with @p text while it answers (`Binding::leaf_text`).
constexpr Node with_leaf_text(Node n, ValueTextFn text) {
	n.bind.leaf_text = text;
	return n;
}

/// @brief `n`, a DEVICE row's node, applying a stored write to the open menu with @p apply (`Binding::after_write`).
constexpr Node with_after_write(Node n, SetFn apply) {
	n.bind.after_write = apply;
	return n;
}

/// @brief `n` drawing its full-screen value as @p lines (`Binding::leaf_lines`).
constexpr Node with_leaf_lines(Node n, LeafLinesFn lines) {
	n.bind.leaf_lines = lines;
	return n;
}

/// @brief `n` with its column drawn by @p art (`Binding::column_art`).
constexpr Node with_column_art(Node n, ColumnArtFn art) {
	n.bind.column_art = art;
	return n;
}

/// @brief `n` with a select-press chain: @p fn decides, @p targets is every node @p fn may name.
///
/// A post-hoc modifier for the same reason `with_range_dependent` is one -- seven nodes in the
/// whole tree chain, so the other nine builders keep their signatures. Both arguments are required
/// because the walkers need @p targets and the interpreter needs @p fn; see `Node::chain_targets`.
constexpr Node with_select_chain(Node n, SelectChainFn fn, std::span<const Node* const> targets) {
	n.select_chain = fn;
	n.chain_targets = targets;
	return n;
}

/// @brief `n` with `bind.adjust` set -- a post-hoc modifier for the same reason
///        `with_range_dependent` is one: only the eight offset-writing note leaves (spec
///        E-note-family §5.2) set this, so the value-node builders keep their signatures.
constexpr Node with_adjust(Node n, AdjustFn fn) {
	n.bind.adjust = fn;
	return n;
}

/// @brief @p n shown with @p places decimal places (a `Kind::Decimal` node).
constexpr Node with_decimal_places(Node n, uint8_t places) {
	n.bind.decimal_places = places;
	return n;
}

/// @brief `n` with `bind.value_text` set -- a post-hoc modifier for the same reason
///        `with_range_dependent` is one: only the note family's bespoke-text leaves
///        set this.
constexpr Node with_value_text(Node n, ValueTextFn fn) {
	n.bind.value_text = fn;
	return n;
}

/// @brief `n` with the words its page draws for its values: a custom page's list or a number spelled as words.
///
/// The menu reads neither on a `Kind::Custom` or `Kind::Int` node; the menu dump lists them as the node's values.
constexpr Node with_value_names(Node n, std::span<const uint16_t> names) {
	n.bind.names = names;
	return n;
}

/// @brief `n` with a hook that gives the words its page draws for its values, where they are not l10n strings.
constexpr Node with_value_names(Node n, DynamicNamesFn names) {
	n.bind.dynamic_names = names;
	return n;
}

/// @brief `n` with `bind.permitted` set -- a post-hoc modifier for the same reason
///        `with_range_dependent` is one: only the two "Select Note"/"Select Row" guards (spec
///        §5.3) set this.
constexpr Node with_permitted(Node n, PermittedFn fn) {
	n.bind.permitted = fn;
	return n;
}

// ---------------------------------------------------------------------------------------------
// Builders. All `constexpr`; `title` defaults to `name` (0 means "use name").

/// @brief The id @p p's param has in its owner's engine's table: a sound's (patched or unpatched) in the Deluge
///        instrument's, a global effectable's in its own.
constexpr deluge::plugin::ParamId param_id_of(ParamRef p) {
	return p.id.value_or(deluge::plugin::ParamId{});
}

/// @brief The table @ref param_id_of names @p p's param in.
constexpr deluge::ui::scenes::bind::ParamTable param_table_of(ParamRef p) {
	return p.table;
}

/// @brief Where a param node shows, beyond where its owner holds the param: conditions over the owner's setting rows,
///        alternatives of which one must hold, and a target it shows only where that applies (a condition another
///        owner holds).
struct ParamShows {
	std::span<const deluge::plugin::SettingCondition> when{};
	std::span<const std::span<const deluge::plugin::SettingCondition>> any{};
	const deluge::ui::scenes::bind::Target* with{nullptr};
};

/// @brief A node that edits a param by its descriptor and address: its value, range and display come from the PARAM
///        target, its writes go to the menu's write sink, and it shows where @p shows says. Its `ParamRef` stays for
///        learn.
/// @param scaling Which value scaling the `ParamRef` names for learn (`Scaling`); the target's display is the
///                descriptor's, which equals it.
constexpr Node param(uint16_t name, ParamRef p, Hint h, ParamShows shows, uint16_t title = 0,
                     Scaling scaling = Scaling::Standard) {
	Node n{};
	n.name = name;
	n.title = title != 0 ? title : name;
	n.kind = Kind::Int;
	n.hint = h;
	n.bind.param = p;
	n.bind.scaling = scaling;
	n.bind.target = deluge::ui::scenes::bind::Target{.kind = deluge::ui::scenes::bind::Target::Kind::PARAM,
	                                                 .param = param_id_of(p),
	                                                 .param_table = param_table_of(p),
	                                                 .applies_when = shows.when,
	                                                 .applies_any = shows.any,
	                                                 .shown_with = shows.with};
	return n;
}

/// @param scaling Which value scaling this param uses (`Scaling`). The default matches legacy's
///                `patched_param::Integer` / `menu_item::UnpatchedParam`; the two exceptions
///                (`Scaling::HalfPrecision` for pulse width and the compressor params,
///                `Scaling::Pan` for the two pan params) name themselves at the call site.
/// A param node shows wherever its owner holds the param, and edits it by target. It takes no relevance hook: where it
/// shows beyond that is a `ParamShows`.
constexpr Node param(uint16_t name, ParamRef p, Hint h = Hint::Knob, std::nullptr_t /*no_hook*/ = nullptr,
                     uint16_t title = 0, Scaling scaling = Scaling::Standard) {
	return param(name, p, h, ParamShows{}, title, scaling);
}

/// @brief A node that edits a setting named by its descriptor: its value, range, choices and relevance come from the
///        target, and its writes go to the menu's write sink.
/// @param name   The node's name and title.
/// @param kind   How the value is shown: Enum, Toggle, Int, Decimal or SyncLevel.
/// @param target What it edits.
/// @param h      The horizontal-menu meter style.
/// @return The node.
constexpr Node setting_item(uint16_t name, Kind kind, deluge::ui::scenes::bind::Target target, Hint h = Hint::None) {
	Node n{};
	n.name = name;
	n.title = name;
	n.kind = kind;
	n.hint = h;
	n.bind.target = target;
	return n;
}

constexpr Node int_item(uint16_t name, GetFn get, SetFn set, IntRange r, Hint h = Hint::None,
                        RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = name;
	n.kind = Kind::Int;
	n.hint = h;
	n.bind.get = get;
	n.bind.set = set;
	n.bind.fixed_range = r;
	n.relevant = rel;
	return n;
}

constexpr Node decimal_item(uint16_t name, GetFn get, SetFn set, IntRange r, uint8_t places, RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = name;
	n.kind = Kind::Decimal;
	n.bind.get = get;
	n.bind.set = set;
	n.bind.fixed_range = r;
	n.bind.decimal_places = places;
	n.relevant = rel;
	return n;
}

constexpr Node toggle_item(uint16_t name, GetFn get, SetFn set, RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = name;
	n.kind = Kind::Toggle;
	n.bind.get = get;
	n.bind.set = set;
	n.relevant = rel;
	return n;
}

constexpr Node enumeration(uint16_t name, std::span<const uint16_t> names, GetFn get, SetFn set,
                           RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = name;
	n.kind = Kind::Enum;
	n.bind.names = names;
	n.bind.get = get;
	n.bind.set = set;
	n.relevant = rel;
	return n;
}

constexpr Node dynamic_enumeration(uint16_t name, DynamicNamesFn names, GetFn get, SetFn set,
                                   RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = name;
	n.kind = Kind::Enum;
	n.bind.dynamic_names = names;
	n.bind.get = get;
	n.bind.set = set;
	n.relevant = rel;
	return n;
}

constexpr Node submenu(uint16_t name, std::span<const Node* const> children, Layout layout = Layout::Vertical,
                       RelevantFn rel = nullptr, uint16_t title = 0) {
	Node n{};
	n.name = name;
	n.title = title != 0 ? title : name;
	n.kind = Kind::Submenu;
	n.layout = layout;
	n.children = children;
	n.relevant = rel;
	return n;
}

/// @brief A menu group (`Node::is_group`) over @p members, each a horizontal page.
/// @param name    The group's name; its title is always a member's.
/// @param members The member pages, in paging order.
constexpr Node group(uint16_t name, std::span<const Node* const> members) {
	Node n = submenu(name, members, Layout::Horizontal);
	n.is_group = true;
	return n;
}

constexpr Node dynamic_submenu(uint16_t name, DynamicChildrenFn children, RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = name;
	n.kind = Kind::Submenu;
	n.dynamic_children = children;
	n.relevant = rel;
	return n;
}

/// @brief A `Kind::SyncLevel` leaf -- legacy's `menu_item::SyncLevel`
/// (`origin/main:src/deluge/gui/menu_item/sync_level.h`).
///
/// The value is legacy's own menu-option index, `SyncLevel::syncTypeAndLevelToMenuOption`
/// (`origin/main:src/deluge/gui/menu_item/sync_level.cpp`), so a hook pair is always what reads and writes it -- no
/// `ParamRef` spelling exists for a `{syncType, syncLevel}` pair.
///
/// @param r The option range. Normally `{0, kMaxCombinedSync, 1}` (`SyncLevel::size` in
///          `origin/main:src/deluge/gui/menu_item/sync_level.h` over `NUM_SYNC_VALUES` in
///          `origin/main:src/deluge/model/sync.h`), but `sidechain::Sync` overrides `size()` to 10
///          (`origin/main:src/deluge/gui/menu_item/sidechain/sync.h`), so the bounds are an argument rather than baked
///          in -- and baking them in would drag `origin/main:src/deluge/model/sync.h` into this deliberately
///          model-light header.
constexpr Node sync_level_item(uint16_t name, uint16_t title, GetFn get, SetFn set, IntRange r,
                               RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = title != 0 ? title : name;
	n.kind = Kind::SyncLevel;
	n.bind.get = get;
	n.bind.set = set;
	n.bind.fixed_range = r;
	n.relevant = rel;
	return n;
}

/// @brief A `Kind::Range` leaf -- `menu_item::Range` (`origin/main:src/deluge/gui/menu_item/range.h`).
///
/// @param name  The node's name.
/// @param title Its title; 0 for its name.
/// @param lower The lower edge's row, which is also what `bindings::read`/`write` see, and whose range both ends live
///              inside (`RangeSpec`).
/// @param spec  The upper edge's row and the two per-item rules. Required: a null one is a `validate_tree` issue, not a
///              defaulted-to-something.
/// @param rel   When the node is listed; null for always.
/// @return The node.
constexpr Node range_item(uint16_t name, uint16_t title, deluge::ui::scenes::bind::Target lower, const RangeSpec* spec,
                          RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = title != 0 ? title : name;
	n.kind = Kind::Range;
	n.bind.target = lower;
	n.bind.range_spec = spec;
	n.relevant = rel;
	return n;
}

constexpr Node custom(uint16_t name, const CustomItem* item, RelevantFn rel = nullptr) {
	Node n{};
	n.name = name;
	n.title = name;
	n.kind = Kind::Custom;
	n.custom = item;
	n.relevant = rel;
	return n;
}

} // namespace deluge::ui::scenes::menu
