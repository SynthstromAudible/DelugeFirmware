#pragma once

/// @brief The patch-cable pages: the mod-matrix list, the two source pickers, and the three cable-strength editors --
///        mirroring main's `origin/main:src/deluge/gui/menu_item/patch_cables.h`,
///        `origin/main:src/deluge/gui/menu_item/patch_cable_strength.h` and the four singletons under
///        `origin/main:src/deluge/gui/menu_item/source_selection/` and
///        `origin/main:src/deluge/gui/menu_item/patch_cable_strength/`.
///
/// Six legacy globals become six `CustomItem`s and four new `Node`s:
///
/// | legacy global (`origin/main:src/deluge/gui/ui/menus.cpp`) | port |
/// |---|---|
/// | `patchCablesMenu` | `nodes::patch_cables` -> `kPatchCablesItem` |
/// | `source_selection::regularMenu` (`origin/main:src/deluge/gui/menu_item/source_selection/regular.cpp`) |
/// `nodes::source_selection_regular` | | `patch_cable_strength::regularMenu` | `nodes::patch_cable_strength_regular` |
/// | `source_selection::rangeMenu` | `nodes::source_selection_range` |
/// | `patch_cable_strength::rangeMenu` | `nodes::patch_cable_strength_range` |
/// | `vibratoMenu`, `sidechainVolumeShortcutMenu` | `nodes::vibrato`, `nodes::sidechain_volume` |
///
/// ## The chain
///
/// Every one of these pages is reached through `MenuItem::selectButtonPress()`, i.e. through
/// `Node::select_chain` + `Node::chain_targets`. The whole graph:
///
/// ```
///   53 PatchedParam nodes --(`PatchedParam::selectButtonPress` in
///   `origin/main:src/deluge/gui/menu_item/patched_param.cpp`)--> source_selection_regular source_selection_regular
///   --(`Regular::selectButtonPress` in `origin/main:src/deluge/gui/menu_item/source_selection/regular.cpp`)-->
///   patch_cable_strength_regular patch_cable_strength_regular --(`PatchCableStrength::selectButtonPress` in
///   `origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`)--> source_selection_range source_selection_range
///   --(source_selection/range.cpp)--> patch_cable_strength_range patch_cable_strength_range
///   --(`PatchCableStrength::selectButtonPress` in `origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`)-->
///   source_selection_range   <-- a 2-cycle patch_cables --(origin/main:src/deluge/gui/menu_item/patch_cables.cpp)-->
///   patch_cable_strength_{regular,range} vibrato, sidechain_volume --(`PatchCableStrength::selectButtonPress` in
///   `origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`)--> source_selection_range
/// ```
///
/// @note **The last-but-two edge closes a genuine cycle**, and it is legacy's, not an artefact of the port: from the
///       range-strength page a select press goes back to the range source picker, whose own select press returns to the
///       strength page. It is the first cyclic chain in the tree, so the menu dump grew the `"ref"` stub its own
///       `fail_on_chain_cycle` comment had been asking for (`tests/integration/scenarios/menu_dump.cpp`).
///       `assign_node_ids` and `validate.cpp` already survived a cycle (both stop at a node they have seen).
///
/// ## Shared state
///
/// Legacy keeps `soundEditor.patchingParamSelected` plus a `PatchSource s` member on each of the two
/// `source_selection` singletons. The port keeps all three on `MenuState`
/// (`menu_scene.h`: `patching_param`, `patch_source`, `patch_range_source`) because they are
/// navigation state shared by four pages, and because a `CustomItem` is a `const` singleton with
/// nowhere to put them.
///
/// ## Source-pad blinking
///
/// Legacy's `PatchCables::blinkShortcuts` / `blinkShortcutsSoon` / `timerCallback`
/// (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp`) and the three `shouldBlinkPatchingSourceShortcut`
/// overrides drive grid-pad blinking from `uiTimerManager` and `soundEditor.setupShortcutBlink`. The port has no
/// per-item timer: `MenuScene::render_grid` owns the one blink cycle (`menu/shortcut_blink.h`'s `kShortcutBlinkMs`),
/// and each item here answers into it through `CustomItem::patched_param_to_blink`, `source_blink` and `blink_delay_ms`
/// (read by `menu/shortcut_blink.cpp` and `pads.cpp`).
///
/// ## What is ported
///
/// The whole of `renderOLED`: the routing diagram and the BI/UNI box are `ui::widgets::oled::routing_chain` and
/// `ui::widgets::oled::segmented_switch`, the number is `ui::widgets::oled::show_cable_strength`
/// (`ui/widgets/oled/routing.h`), transcribed coordinate for coordinate and pinned byte-for-byte against legacy in
/// `tests/unit/ui/widgets/routing_spec.cpp`. The scenes layer may not call an `OledFrame` primitive
/// (`scripts/check_layer_rules.py`'s `scenes-no-frame-primitives`), so the drawing lives in the toolkit and this page
/// composes it. The number's digits are the exact value, where legacy's build truncates.
///
/// The polarity gestures and LEDs: `buttonAction`'s MIDI/CV pair is `PatchCableStrengthItem::handle`,
/// `updatePolarityUI`'s LEDs are `PatchCableStrengthItem::leds`, and `selectEncoderAction`'s held-Select turn is in
/// `render`, which uses the press up through `MenuTick::use_up_select`. `horizontalEncoderAction`'s
/// `delayHorizontalScrollUntil` escape and X_ENC guard are `MenuScene::route_horizontal_turn`.
///
/// `Regular::checkPermissionToBeginSession`'s POST_FX -> POST_REVERB_SEND -> LOCAL_VOLUME fallback walk
/// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength/regular.cpp`) is in `PatchCableStrengthItem::on_focus`.
/// `Fixed::patchingSourceShortcutPress` and friends -- patching-source *pad* presses, which arrive as grid input -- are
/// `source_press` below.

#include "instruments/classic/params.h"
#include "project/param_address.h"
#include "synth/modulation/cable.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/detail.h"

#include "instruments/classic/cable_codec.h"
#include "instruments/classic/cables.h"
#include "plugin/types/param_mapping.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/menu.h"
#include "ui/views/oled/menu_cables.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/values.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::menu::nodes {

// ---------------------------------------------------------------------------------------------
// The items.

/// @brief The MOD MATRIX list -- `menu_item::PatchCables` (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp`).
///
/// One row per existing patch cable, "src [src2] value dest", and a select press that opens that
/// cable's strength page. With no cables at all a select press goes up a level, exactly as
/// `selectButtonPress`'s own "there were no items" arm does
/// (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp` `PatchCables::selectButtonPress`).
class PatchCablesItem final : public CustomItem {
public:
	/// @brief The words the cable list's rows point at: one "src [src2] value dest" per cable, and the title.
	struct Rows {
		char text[instruments::classic::kMaxCables][32];
		deluge::ui::widgets::oled::ListRow rows[instruments::classic::kMaxCables];
		deluge::ui::shell::TextScratch title;
	};
	/// @brief `PatchCables::renderOptions` (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp`): one row per cable
	///        the sound holds, in its order, and the page's title. Reads the model; writes only @p text.
	deluge::ui::views::oled::MenuList present(const MenuContext& ctx, const MenuState& state, Rows& text) const;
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
	void on_reread(const MenuContext& ctx, MenuState& state) const override;
	/// `PatchCables::blinkShortcutsSoon` (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp`): 500 ms on an OLED
	/// panel.
	uint16_t blink_delay_ms() const override { return 500; }
	/// The cable under the cursor's destination, as `PatchCables::blinkShortcuts` blinks it
	/// (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp`).
	uint8_t patched_param_to_blink(const MenuContext& ctx, const MenuState& state) const override;
	/// Its source every cycle, and the source whose depth it modulates every fourth.
	uint8_t source_blink(const MenuContext& ctx, const MenuState& state, PatchSource source,
	                     deluge::ui::widgets::grid::FlashColour& colour) const override;
};

/// @brief One of the two source pickers -- `source_selection::Regular` / `source_selection::Range`.
///
/// The shared base is `menu_item::SourceSelection` (`origin/main:src/deluge/gui/menu_item/source_selection.cpp`); the
/// two subclasses differ only in which destination descriptor they build and which `MenuState` field their choice lands
/// in, so one parameterised class covers both (the `MidiCommandItem` shape).
class SourceSelectionItem final : public CustomItem {
public:
	/// @brief True: the legacy item is a `Value` (`CustomItem::is_value`).
	bool is_value() const override { return true; }
	enum class Which : uint8_t {
		/// `source_selection::regularMenu`: picks the cable's own source. Destination is the bare param
		/// (`Regular::getDestinationDescriptor` in
		/// `origin/main:src/deluge/gui/menu_item/source_selection/regular.cpp`).
		Regular,
		/// `source_selection::rangeMenu`: picks the source modulating that cable's depth. Destination is param + the
		/// regular source (`Range::getDestinationDescriptor` in
		/// `origin/main:src/deluge/gui/menu_item/source_selection/range.cpp`).
		Range,
	};
	explicit constexpr SourceSelectionItem(Which which) : which_{which} {}

	/// @brief The most sources a picker lists: every `PatchSource` before `NONE`.
	static constexpr size_t kMaxSources = static_cast<size_t>(PatchSource::None);
	/// @brief The words the source picker's rows point at.
	struct Rows {
		deluge::ui::widgets::oled::ListRow rows[kMaxSources];
		deluge::ui::shell::TextScratch names[kMaxSources];
		deluge::ui::shell::TextScratch title;
	};
	/// @brief `SourceSelection::drawPixelsForOled`'s rows: the names of @p sources (the allowed ones, in the picker's
	///        order) and the page's title.
	deluge::ui::views::oled::MenuList present(const MenuState& state, std::span<const PatchSource> sources,
	                                          Rows& text) const;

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

	constexpr Which which() const { return which_; }

	/// `source_selection::Range::getPatchingSourceShortcutTarget`
	/// (`origin/main:src/deluge/gui/menu_item/source_selection/range.h`): the item above.
	SourceTarget source_target(bool /*previous_held*/) const override {
		return which_ == Which::Range ? SourceTarget::Parent : SourceTarget::Parameter;
	}

	/// `source_selection::Regular::patchingSourceShortcutPress`
	/// (`origin/main:src/deluge/gui/menu_item/source_selection/regular.cpp`): the source's strength page, or PARAMETER
	/// NOT APPLICABLE for a source the destination refuses; `Range`'s asks the item above.
	deluge::ui::scenes::menu::SourcePress source_press(const MenuContext& ctx, MenuState& state, PatchSource source,
	                                                   bool previous_held, const Node*& open) const override;

	/// `SourceSelection::getIndexOfPatchedParamToBlink` / `shouldBlinkPatchingSourceShortcut`
	/// (`origin/main:src/deluge/gui/menu_item/source_selection.cpp`): the param, and every source patched to the
	/// destination.
	uint8_t patched_param_to_blink(const MenuContext& ctx, const MenuState& state) const override;
	uint8_t source_blink(const MenuContext& ctx, const MenuState& state, PatchSource source,
	                     deluge::ui::widgets::grid::FlashColour& colour) const override;

private:
	Which which_;
};

/// @brief One of the three cable-strength editors -- `patch_cable_strength::Regular` / `::Range` /
///        `::Fixed`.
///
/// `Fixed` is a `Regular` whose destination param and source are baked in rather than navigated to (`Fixed::Fixed` in
/// `origin/main:src/deluge/gui/menu_item/patch_cable_strength/fixed.h`): its `checkPermissionToBeginSession`
/// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength/fixed.cpp`) writes both into the shared state and then
/// defers to `PatchCableStrength::checkPermissionToBeginSession`, which is exactly what `on_focus` does here.
class PatchCableStrengthItem final : public CustomItem {
public:
	/// @brief True: the legacy item is a `Value` (`CustomItem::is_value`).
	bool is_value() const override { return true; }
	enum class Which : uint8_t { Regular, Range, Fixed };

	/// @param which        Which of the three legacy classes this instance is.
	/// @param param        `Fixed::p` -- the destination param. Ignored unless @p which is `Fixed`.
	/// @param source       `Fixed::s` -- the cable's source. Ignored unless @p which is `Fixed`.
	explicit constexpr PatchCableStrengthItem(Which which, uint8_t param = 0,
	                                          PatchSource source = PatchSource::NotAvailable) noexcept
	    : which_{which}, param_{param}, source_{source} {}

	/// @brief `PatchCableStrength::renderOLED`'s data: the diagram's stages, the polarity (staged in
	///        `walk.patch_polarity`, or the source's default for one with none), and the strength and cursor after this
	///        tick's turn. Reads the model; writes nothing.
	/// @param tick What this tick's input moved, for the cursor's blink.
	deluge::ui::views::oled::MenuCableStrength present(const MenuContext& ctx, const MenuState& state,
	                                                   deluge::ui::widgets::oled::DecimalTick tick) const;
	deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame& f, const MenuContext& ctx,
	                                         MenuState& state) const override;
	deluge::ui::widgets::core::InputClaims owned_input(const MenuContext& /*ctx*/,
	                                                   const MenuState& /*state*/) const override {
		return deluge::ui::widgets::core::InputClaims{.turn = true, .horizontal = true, .select = true};
	}
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ui_ctx, const MenuContext& ctx,
	                                 MenuState& state) const override;
	void on_focus(const MenuContext& ctx, MenuState& state) const override;
	void on_reread(const MenuContext& ctx, MenuState& state) const override;
	bool commit(const MenuContext& ctx, MenuState& state) const override;
	void leds(deluge::ui::widgets::core::LedFrame& f, const MenuContext& ctx, const MenuState& state) const override;

	/// `Regular::getLearningThing()` / `Range::getLearningThing()`
	/// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength/regular.cpp`,
	/// `origin/main:src/deluge/gui/menu_item/patch_cable_strength/range.cpp`) -- `MenuItemWithCCLearning`'s answer,
	/// which is a function of the navigation state rather than of this item (see `CustomItem::learn_descriptor`).
	deluge::synth::CableTarget learn_descriptor(const MenuContext& ctx, const MenuState& state) const override;

	constexpr Which which() const { return which_; }
	/// @brief `Fixed::s` / `Fixed::p`: the cable a `Fixed` page edits. Meaningless for `Regular` and `Range`.
	constexpr PatchSource fixed_source() const { return source_; }
	constexpr uint8_t fixed_param() const { return param_; }

	/// The three classes' `patchingSourceShortcutPress`
	/// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength/regular.cpp`,
	/// `origin/main:src/deluge/gui/menu_item/patch_cable_strength/range.cpp`,
	/// `origin/main:src/deluge/gui/menu_item/patch_cable_strength/fixed.cpp`): another held source pad opens the range
	/// page for the pressed source (`Fixed` always opens it); otherwise the item above answers.
	deluge::ui::scenes::menu::SourcePress source_press(const MenuContext& ctx, MenuState& state, PatchSource source,
	                                                   bool previous_held, const Node*& open) const override;
	bool is_patch_cable() const override { return true; }
	/// `patch_cable_strength::Regular::getPatchingSourceShortcutTarget`
	/// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength/regular.h`): a range with another source pad held,
	/// else the item above; `Range` the item above; `Fixed` always a range.
	SourceTarget source_target(bool previous_held) const override {
		if (which_ == Which::Fixed || (which_ == Which::Regular && previous_held)) {
			return SourceTarget::Range;
		}
		return SourceTarget::Parent;
	}

	/// `PatchCableStrength::getIndexOfPatchedParamToBlink`
	/// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`, the volume triple folded to POST_FX) and the
	/// three classes' `shouldBlinkPatchingSourceShortcut`
	/// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength/regular.cpp`,
	/// `origin/main:src/deluge/gui/menu_item/patch_cable_strength/range.cpp`,
	/// `origin/main:src/deluge/gui/menu_item/patch_cable_strength/fixed.cpp`).
	uint8_t patched_param_to_blink(const MenuContext& ctx, const MenuState& state) const override;
	uint8_t source_blink(const MenuContext& ctx, const MenuState& state, PatchSource source,
	                     deluge::ui::widgets::grid::FlashColour& colour) const override;

	/// @brief Set the polarity the page shows to @p polarity (`polarity_in_the_ui_`), which a cable the page makes
	///        later takes. Restarts the cursor's blink dark, as `updatePolarityUI`'s re-render does. Writes no model
	///        and stages no write: a SELECT-held turn also sets `pending_polarity`, the buttons write at once instead.
	void stage_polarity(MenuState& state, instruments::classic::Polarity polarity) const;
	/// @brief `setPatchCablePolarity` (main's `PatchCableStrength::buttonAction`): write @p polarity to the page's
	/// cable
	///        where it exists, as a `polarity_only` request; a no-op while no cable exists.
	/// @return Whether a request was issued.
	bool write_polarity(const MenuContext& ctx, const MenuState& state, instruments::classic::Polarity polarity) const;
	/// @brief The polarity a SELECT-held turn staged in this tick's draw (`MenuWalkState::pending_polarity`), written
	///        and cleared.
	bool commit_pending(const MenuContext& ctx, MenuState& state) const override;

	/// `PatchCableStrength : Automation` (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.h`): shift +
	/// select deletes the cable's automation.
	bool is_automation_item() const override { return true; }
	/// The address of the cable this page edits.
	std::optional<deluge::project::ParamAddress> automation_address(const MenuContext& ctx,
	                                                                const MenuState& state) const override;

private:
	Which which_;
	uint8_t param_;
	PatchSource source_;
};

/// @name The instances. `inline const`, like every other `CustomItem` singleton in this directory.
/// @{
inline const PatchCablesItem kPatchCablesItem{}; ///< `patchCablesMenu`
inline const SourceSelectionItem kSourceSelectionRegularItem{SourceSelectionItem::Which::Regular}; ///< `regularMenu`
inline const SourceSelectionItem kSourceSelectionRangeItem{SourceSelectionItem::Which::Range};     ///< `rangeMenu`
inline const PatchCableStrengthItem kPatchCableStrengthRegularItem{PatchCableStrengthItem::Which::Regular};
inline const PatchCableStrengthItem kPatchCableStrengthRangeItem{PatchCableStrengthItem::Which::Range};
/// `vibratoMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`): LOCAL_PITCH_ADJUST from LFO_GLOBAL_1.
inline const PatchCableStrengthItem kVibratoItem{
    PatchCableStrengthItem::Which::Fixed,
    deluge::instruments::classic::cable_target_of(deluge::instruments::classic::param::kPitch).param_index(),
    PatchSource::LfoGlobal1};
/// @brief `PatchCableStrength`'s value text on a fixed cable's column: the notification (`getNotificationValue`,
///        `origin/main:src/deluge/gui/menu_item/patch_cable_strength.h`) and the column
///        (`Decimal::renderInHorizontalMenu`, `origin/main:src/deluge/gui/menu_item/decimal.cpp`, rendering style
///        NUMBER), both the value over 100 to two places; the column keeps three characters of a value at or below
///        -10.00.
ValueText cable_strength_text(const MenuContext& ctx, int32_t value, ValueTextUse use, std::span<char> out);
/// @brief `sidechain::VolumeShortcut`'s: the notification only. Its column is the ducking meter
///        (`getRenderingStyle() == SIDECHAIN_DUCKING`, `origin/main:src/deluge/gui/menu_item/sidechain/volume.h`),
///        which the node's `Hint::Ducking` draws.
ValueText ducking_strength_text(const MenuContext& ctx, int32_t value, ValueTextUse use, std::span<char> out);

/// `sidechainVolumeShortcutMenu` (`origin/main:src/deluge/gui/ui/menus.cpp`): GLOBAL_VOLUME_POST_REVERB_SEND from
/// SIDECHAIN. The reverb copies this cable, so its Edit raises the reverb's recompute.
inline const PatchCableStrengthItem kSidechainVolumeItem{
    PatchCableStrengthItem::Which::Fixed,
    deluge::instruments::classic::cable_target_of(deluge::instruments::classic::param::kVolumePostReverbSend)
        .param_index(),
    PatchSource::Sidechain};
/// @}

/// @brief The menu-unit strength of the cable `kVibratoItem` edits (LfoGlobal1 -> LOCAL_PITCH_ADJUST):
///        `PatchCableStrength::readCurrentValue` (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`), 0
///        where there is no cable.
int32_t vibrato_strength(const MenuContext& ctx);
/// @brief The same for `kSidechainVolumeItem`'s cable (Sidechain -> GLOBAL_VOLUME_POST_REVERB_SEND).
int32_t ducking_strength(const MenuContext& ctx);

/// @brief @p n as a fixed cable's column on a horizontal page: it reads @p get, ranges over +/-50.00
///        (`getMinValue`/`getMaxValue`, `origin/main:src/deluge/gui/menu_item/patch_cable_strength.h`), steps 1.00 a
///        detent and 0.01 with SELECT or SHIFT held (`Decimal::getNumberEditSize`,
///        `origin/main:src/deluge/gui/menu_item/decimal.cpp`), and a select press on it opens its own strength page
///        (`allowToBeginSessionFromHorizontalMenu`, `origin/main:src/deluge/gui/menu_item/patch_cable_strength.h`). The
///        column's edit is written by the item's `commit`, as on the page.
/// @param n   The cable's custom node.
/// @param get Its strength getter.
/// @return @p n as a column.
constexpr Node fixed_cable_column(Node n, GetFn get) {
	n.bind.get = get;
	n.bind.fixed_range = IntRange{-plugin::kCableMenuMax, plugin::kCableMenuMax, 1};
	n.bind.horizontal_step = HorizontalStep{.coarse = 100, .fine = 1};
	return with_allow_session_from_horizontal(n);
}

// ---------------------------------------------------------------------------------------------
// The nodes.
//
// `extern const Node` defined in `nodes/patch_cables.cpp`, not `inline constexpr` like every other node in
// this directory, for one reason: the chain graph above is cyclic, and a `constexpr` initialiser
// cannot name an array holding the address of a node whose own initialiser names it back. An
// `extern` declaration makes every address an address constant, which is all `with_select_chain`'s
// spans need, and constant initialisation still happens (the builders are all `constexpr`).

/// `source_selection::regularMenu`, title `STRING_FOR_MODULATE_WITH` (`Regular::getTitle` in
/// `origin/main:src/deluge/gui/menu_item/source_selection/regular.h`).
extern const Node source_selection_regular;
/// `patch_cable_strength::regularMenu`. Legacy draws no title on this page (`renderOLED` replaces
/// `drawPixelsForOled` wholesale); the port gives it the title of the picker that leads into it.
extern const Node patch_cable_strength_regular;
/// `source_selection::rangeMenu`, title `STRING_FOR_MODULATE_DEPTH` (`Range::getTitle` in
/// `origin/main:src/deluge/gui/menu_item/source_selection/range.h`).
extern const Node source_selection_range;
/// `patch_cable_strength::rangeMenu`. Same titling note as its regular twin.
extern const Node patch_cable_strength_range;

// ---------------------------------------------------------------------------------------------
// The chain hooks and their target spans.

/// @brief `PatchedParam::selectButtonPress`'s non-shift arm (`origin/main:src/deluge/gui/menu_item/patched_param.cpp`).
///
/// Always the source picker. The `soundEditor.patchingParamSelected = this->getP()` half of that
/// function happens in `SourceSelectionItem::on_focus` instead -- a `SelectChainFn` is handed a
/// **`const MenuState&`** and cannot write it (see `MenuWalkState::patching_param`).
///
/// The shift-held arm (`Automation::selectButtonPress`, automation delete) is the interpreter's
/// (`MenuScene::after_render`), which sees shift; this hook answers the unshifted press.
const Node* patched_param_chain(const MenuContext& ctx, const MenuState& state);

/// @brief `source_selection::Regular::selectButtonPress`
/// (`origin/main:src/deluge/gui/menu_item/source_selection/regular.cpp`).
const Node* source_selection_regular_chain(const MenuContext& ctx, const MenuState& state);
/// @brief `source_selection::Range::selectButtonPress`
/// (`origin/main:src/deluge/gui/menu_item/source_selection/range.cpp`).
const Node* source_selection_range_chain(const MenuContext& ctx, const MenuState& state);
/// @brief `PatchCableStrength::selectButtonPress`'s non-shift arm
///        (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`) -- always the range source picker. Shared
///        by all three strength pages, `Fixed` included.
const Node* patch_cable_strength_chain(const MenuContext& ctx, const MenuState& state);
/// @brief `PatchCables::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp`): the
///        selected cable's own strength page -- the range one when the cable's destination is itself a cable.
const Node* patch_cables_chain(const MenuContext& ctx, const MenuState& state);

/// @name Chain-target spans (`Node::chain_targets`).
/// @{
inline constexpr const Node* kPatchedParamChainArray[] = {&source_selection_regular};
inline constexpr std::span<const Node* const> kPatchedParamChain{kPatchedParamChainArray};

inline constexpr const Node* kSourceSelectionRegularChainArray[] = {&patch_cable_strength_regular};
inline constexpr std::span<const Node* const> kSourceSelectionRegularChain{kSourceSelectionRegularChainArray};

inline constexpr const Node* kSourceSelectionRangeChainArray[] = {&patch_cable_strength_range};
inline constexpr std::span<const Node* const> kSourceSelectionRangeChain{kSourceSelectionRangeChainArray};

inline constexpr const Node* kPatchCableStrengthChainArray[] = {&source_selection_range};
inline constexpr std::span<const Node* const> kPatchCableStrengthChain{kPatchCableStrengthChainArray};

inline constexpr const Node* kPatchCablesChainArray[] = {&patch_cable_strength_regular, &patch_cable_strength_range};
inline constexpr std::span<const Node* const> kPatchCablesChain{kPatchCablesChainArray};
/// @}

/// @brief The request that sets the cable @p learn names (its bottom-level source to its destination) on the sound
///        @p ctx edits to @p menu_value, the strength page's own value; a cable it makes takes @p polarity.
/// @return The request, or nullopt where @p ctx edits no sound.
std::optional<deluge::ui::scenes::bind::WriteRequest> cable_request(const MenuContext& ctx,
                                                                    deluge::synth::CableTarget learn,
                                                                    int32_t menu_value,
                                                                    instruments::classic::Polarity polarity);

/// @brief @p n with the chain every `PatchedParam`-derived legacy item has.
///
/// Applied at the 28 declaration sites whose `bind.param` is a sound's patched param (`is_patched`; the macros
/// in `sound_osc.h` / `sound_env.h` / `sound_lfo.h` expand several of them), 52 nodes; with the arp rate (the overload
/// below) **exactly 53 nodes** -- the same set as the legacy items that derive from `menu_item::PatchedParam`, verified
/// by `dynamic_cast` over a lockstep walk. `tables_2_spec` pins both halves of that equality, so a patched `param(...)`
/// added without this wrapper fails there rather than silently losing its select press.
/// @param n The patched-param node.
/// @return @p n with the patch-cable select chain attached, patching to its param.
constexpr Node with_patch_chain(Node n) {
	n.bind.patch_destination = patched_byte(n.bind.param);
	return with_select_chain(n, &patched_param_chain, kPatchedParamChain);
}

/// @brief @p n, whose param is the base of the matrix destination @p destination held in another store, with the chain
///        a patched param's item has, patching to @p destination.
/// @param n           The node.
/// @param destination The patched param a cable from a source pad reaches.
/// @return @p n with the patch-cable select chain attached.
constexpr Node with_patch_chain(Node n, deluge::plugin::ParamId destination) {
	n.bind.patch_destination = static_cast<uint8_t>(deluge::instruments::classic::flat_index(destination));
	return with_select_chain(n, &patched_param_chain, kPatchedParamChain);
}

} // namespace deluge::ui::scenes::menu::nodes
