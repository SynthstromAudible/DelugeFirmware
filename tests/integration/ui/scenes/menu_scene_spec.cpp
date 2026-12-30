/// @file
/// @brief `MenuScene` -- the menu interpreter -- driven through a real `Shell` over
///        `uitest::FakeSurfaceSet`, with the model-backed `MenuContext` the song fixture resolves.
///
/// The tree under test is declared here rather than taken from the real tables: this file's
/// subject is the interpreter, not the data. It is
/// deliberately shaped like the settings root -- a vertical submenu holding one horizontal
/// submenu, an `Int`, a `Decimal`, an `Enum`, a `Toggle` and one `range_dependent` param -- so
/// every per-kind leaf helper and both layouts are exercised by one root.
///
/// @note The spec may include `gui/` (for `l10n::String` ids); the library may not. Same rule
///       `bindings_spec.cpp` runs under.

#include "app/hosts.h"
#include "app/ui_host.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/language.h"
#include "gui/l10n/strings.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/setting_edit.h"
#include "model/project_bridge/param_ids.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/param.h"
#include "modulation/sync.h" // NUM_SYNC_VALUES
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "ports/host_ports.h"
#include "ports/menu_view_of.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/source_resources.h"
#include "project/device_settings.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "serialization/release_version.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"
#include "support/printers/color_printer.h"
#include "support/printers/pad_flash_printer.h"
#include "support/shortcut_layout.h"
#include "support/song_fixture.h"
#include "ui/controls/sink.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/chains.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/groups.h"
#include "ui/scenes/menu/nodes/multi_range.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/note.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_arp.h"
#include "ui/scenes/menu/nodes/sound_env.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_fx.h"
#include "ui/scenes/menu/nodes/sound_lfo.h"
#include "ui/scenes/menu/nodes/sound_master.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/nodes/sound_randomizer.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/menu/nodes/sound_voice.h"
#include "ui/scenes/menu/present.h"
#include "ui/scenes/menu/shortcut_blink.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/oled/meters.h"
#include "ui/widgets/oled/value_steps.h"
#include "unit/ui/widgets/support/frames.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "support/current_song.h"
#include "support/menu_context.h"

import deluge.serialization.display_version;

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.oled.icons;

using deluge::ui::gfx::Color;

using namespace deluge::ui::scenes;
using deluge::l10n::String;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::ButtonSet;
using deluge::ui::shell::Result;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;

// The real global `batteryMV` that `battery_level`'s `CustomItem` reads (`deluge/deluge.cpp`) -- declared bare and at
// global scope, exactly as `nodes/settings.cpp` and `origin/main:src/deluge/gui/ui/sound_editor.cpp`'s
// `extern uint16_t batteryMV` both do (a declaration inside this file's own anonymous namespace below would name a
// different, unlinked variable).
extern uint16_t batteryMV;

namespace {

/// What a host test build's UI shows: the release version, and the fixed identity every host build but the emulator
/// reports (commit "test", clean).
const deluge::serialization::DisplayVersion kTestFirmwareVersion =
    deluge::serialization::display_version(deluge::serialization::kReleaseVersion, deluge::serialization::kPrerelease,
	                                       deluge::serialization::kIsRelease, "test", false);

namespace nodes = deluge::ui::scenes::menu::nodes;

/// @brief Per-example reset of the two process-global things a menu touches.
///
/// The language is pinned to English (the default, as the real app's `OLED()` also selects it),
/// so an example reads English whatever another selected. And the notice queue is global and survives a `Rig`, so a
/// notification one example raised would otherwise be drained by the *next* example's first tick
/// and put an overlay scene on its stack.
void select_language() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
	deluge::base::notify::Notice discard;
	while (deluge::base::notify::notices().pop(discard)) {}
}

/// @brief An `l10n::String` as the plain `uint16_t` a `Node` carries (`node.h`: no `gui/l10n` in
///        the library, so a string id crosses as a number).
constexpr uint16_t sid(String s) {
	return static_cast<uint16_t>(s);
}

// ---------------------------------------------------------------------------------------------
// The tree under test. `get`/`set` leaves rather than `ParamRef` ones wherever the spec wants to
// read the committed value back without standing up a model stack; the two `param()` nodes are
// there because the horizontal page and the permission rule both need a real bound param.

int32_t g_int = 3;
int32_t g_decimal = 1234;
int32_t g_enum = 1;
bool g_toggle = false;

int32_t get_int(const MenuContext&) {
	return g_int;
}
void set_int(const MenuContext&, int32_t v) {
	g_int = v;
}
int32_t get_decimal(const MenuContext&) {
	return g_decimal;
}
void set_decimal(const MenuContext&, int32_t v) {
	g_decimal = v;
}
int32_t get_enum(const MenuContext&) {
	return g_enum;
}
void set_enum(const MenuContext&, int32_t v) {
	g_enum = v;
}
int32_t get_toggle(const MenuContext&) {
	return g_toggle ? 1 : 0;
}
void set_toggle(const MenuContext&, int32_t v) {
	g_toggle = v != 0;
}
int32_t g_sync = 0;
int32_t get_sync(const MenuContext&) {
	return g_sync;
}
void set_sync(const MenuContext&, int32_t v) {
	g_sync = v;
}

/// The two `get`/`set`-backed columns of the horizontal page, so the spec can force exact values
/// into the `Enum` and `Decimal` slot renderers (and, through the latter, into `format_decimal`).
int32_t g_lpf_mode = 1;
int32_t g_morph = 1234;

int32_t get_lpf_mode(const MenuContext&) {
	return g_lpf_mode;
}
void set_lpf_mode(const MenuContext&, int32_t v) {
	g_lpf_mode = v;
}
int32_t get_morph(const MenuContext&) {
	return g_morph;
}
void set_morph(const MenuContext&, int32_t v) {
	g_morph = v;
}

constexpr uint16_t kEnumNames[] = {sid(String::STRING_FOR_DISABLED), sid(String::STRING_FOR_ENABLED),
                                   sid(String::STRING_FOR_OFF)};

constexpr Node lpf_freq = menu::param(sid(String::STRING_FOR_LPF_FREQUENCY),
                                      deluge::ui::scenes::menu::sound_param(deluge::plugin::ParamId{
                                          static_cast<uint32_t>(deluge::modulation::params::LOCAL_LPF_FREQ)}),
                                      deluge::ui::widgets::oled::Hint::Lpf);
constexpr Node lpf_res = menu::param(sid(String::STRING_FOR_RESONANCE),
                                     deluge::ui::scenes::menu::sound_param(deluge::plugin::ParamId{
                                         static_cast<uint32_t>(deluge::modulation::params::LOCAL_LPF_RESONANCE)}),
                                     deluge::ui::widgets::oled::Hint::Bar);
/// The horizontal page's other two columns: an `Enum` and a `Decimal`, so the page exercises all
/// three slot renderers `columns` can be handed -- `meter_column` (FREQ/RES), `text_column` from a
/// name (MODE) and `text_column` from `format_decimal` (MORPH).
constexpr Node lpf_mode = menu::enumeration(sid(String::STRING_FOR_MODE), kEnumNames, get_lpf_mode, set_lpf_mode);
constexpr Node lpf_morph = menu::decimal_item(sid(String::STRING_FOR_MORPH), get_morph, set_morph,
                                              deluge::ui::widgets::oled::Range{-9999, 9999, 1}, 2);
constexpr const Node* lpf_children[] = {&lpf_freq, &lpf_res, &lpf_mode, &lpf_morph};
constexpr Node lpf_page = menu::submenu(sid(String::STRING_FOR_LPF), lpf_children, menu::Layout::Horizontal);

constexpr Node int_leaf =
    menu::int_item(sid(String::STRING_FOR_VOLUME_LEVEL), get_int, set_int, deluge::ui::widgets::oled::Range{0, 50, 1});
constexpr Node decimal_leaf = menu::decimal_item(sid(String::STRING_FOR_TEMPO), get_decimal, set_decimal,
                                                 deluge::ui::widgets::oled::Range{0, 9999, 1}, 2);
constexpr Node enum_leaf = menu::enumeration(sid(String::STRING_FOR_MODE), kEnumNames, get_enum, set_enum);
constexpr Node toggle_leaf = menu::toggle_item(sid(String::STRING_FOR_MONOPHONIC), get_toggle, set_toggle);
/// Two toggle `Selection`s: one that flips on its list row (`arpeggiator::Mode`'s shape) and one that opens its page
/// (`delay::PingPong`'s), each over its own value.
int32_t g_flip_enum = 0;
int32_t g_page_enum = 0;
int32_t get_flip_enum(const MenuContext&) {
	return g_flip_enum;
}
void set_flip_enum(const MenuContext&, int32_t v) {
	g_flip_enum = v;
}
int32_t get_page_enum(const MenuContext&) {
	return g_page_enum;
}
void set_page_enum(const MenuContext&, int32_t v) {
	g_page_enum = v;
}
constexpr uint16_t kOffOnNames[] = {sid(String::STRING_FOR_DISABLED), sid(String::STRING_FOR_ENABLED)};
constexpr Node flip_enum = menu::with_flips_in_list(menu::with_selection_is_toggle(
    menu::enumeration(sid(String::STRING_FOR_ENABLED), kOffOnNames, get_flip_enum, set_flip_enum)));
constexpr Node page_enum = menu::with_selection_is_toggle(
    menu::enumeration(sid(String::STRING_FOR_PINGPONG), kOffOnNames, get_page_enum, set_page_enum));
constexpr const Node* kFlipListChildren[] = {&flip_enum, &page_enum};
constexpr Node flip_list = menu::submenu(sid(String::STRING_FOR_ARPEGGIATOR), kFlipListChildren);
/// A `Kind::SyncLevel` leaf, so the interpreter's one arm for it is exercised
/// through a real tree rather than only through `validate.cpp`'s tables. Reuses
/// `nodes::kSyncLevelRange` rather than spelling `NUM_SYNC_VALUES` again.
constexpr Node sync_leaf = menu::sync_level_item(sid(String::STRING_FOR_SYNC), sid(String::STRING_FOR_DELAY_SYNC),
                                                 get_sync, set_sync, nodes::kSyncLevelRange);
/// The range-dependent item the `MustSelectRange` arm fires on.
constexpr Node transpose_leaf = menu::with_range_dependent(menu::param(
    sid(String::STRING_FOR_TRANSPOSE), deluge::ui::scenes::menu::sound_param(deluge::plugin::ParamId{
                                           static_cast<uint32_t>(deluge::modulation::params::LOCAL_LPF_FREQ)})));

/// @brief A `CustomItem` that reports whether/how many times it saw `Back`, and either consumes it
///        (returning `Pop`) or lets it fall through -- the two halves of the Back-precedence claim.
///
/// Not added to `settings_children`: these are opened directly via `menu_scene().open(...)`
/// (`Rig::open` already gave the tree a real `MenuContext` to reuse), so nothing here can move an
/// existing recorded golden.
struct CountingCustom final : menu::CustomItem {
	mutable int handled = 0;
	mutable int focused = 0;
	bool consumes;
	explicit CountingCustom(bool consumes_back) : consumes(consumes_back) {}
	deluge::ui::widgets::core::Response draw(deluge::ui::widgets::oled::OledFrame&, const MenuContext&,
	                                         menu::MenuState&) const override {
		return {};
	}
	Result handle(const UiEvent& e, const UiContext&, const MenuContext&, menu::MenuState&) const override {
		if (e.kind == UiEvent::Kind::Button && e.button == ButtonId::Back && e.on) {
			handled++;
			if (!consumes) {
				return Result::unhandled();
			}
			Result r{.handled = true};
			(void)r.actions.try_push_back({.kind = deluge::ui::shell::Action::Kind::Pop});
			return r;
		}
		return Result::unhandled();
	}
	// `on_focus`: counts focus transitions, so the spec can prove it fires once per
	// `open()`/descent, not once per `render_oled` tick.
	void on_focus(const MenuContext&, menu::MenuState&) const override { focused++; }
};
CountingCustom g_custom_consumes{true};
CountingCustom g_custom_passes_through{false};
constexpr Node custom_consumes_leaf = menu::custom(sid(String::STRING_FOR_OK), &g_custom_consumes);
constexpr Node custom_passes_through_leaf = menu::custom(sid(String::STRING_FOR_OK), &g_custom_passes_through);

// ---------------------------------------------------------------------------------------------
// The `select_chain` leaves. Both are appended to `settings_children` *last* (see the note there),
// so no recorded golden moves.

/// The second hop of the chain: the page `chain_target_leaf` itself opens, so a spec can prove the interpreter follows
/// a chain *from* a page it arrived at by chaining (main's `OctaveModeToNoteMode` -> `arpNoteModeFromOctaveModeMenu`,
/// `origin/main:src/deluge/gui/menu_item/arpeggiator/octave_mode.h`).
constexpr Node chain_target_hop2 =
    menu::int_item(sid(String::STRING_FOR_MORPH), get_int, set_int, deluge::ui::widgets::oled::Range{0, 50, 1});
constexpr const Node* chain_target_leaf_targets[] = {&chain_target_hop2};
const Node* chain_target_leaf_chain(const MenuContext&, const menu::MenuState&) {
	return &chain_target_hop2;
}

/// The page a select press on `chain_source_leaf` opens -- deliberately NOT a child of anything,
/// the shape legacy's `arpOctaveModeToNoteModeMenu` and `cvSubmenu` have
/// (`origin/main:src/deluge/gui/ui/menus.cpp`): reachable through `Node::chain_targets` and nothing else.
constexpr Node chain_target_leaf = menu::with_select_chain(
    menu::int_item(sid(String::STRING_FOR_RESONANCE), get_int, set_int, deluge::ui::widgets::oled::Range{0, 50, 1}),
    chain_target_leaf_chain, chain_target_leaf_targets);

/// Value-dependent, like `arp_preset`: only an odd value chains, everything else ascends. The two
/// branches are what make the interpreter's `select_chain != nullptr ? ... : nullptr` arm testable
/// in both directions rather than only the interesting one.
constexpr const Node* chain_source_targets[] = {&chain_target_leaf};
const Node* chain_source_chain(const MenuContext&, const menu::MenuState&) {
	return (g_int % 2) != 0 ? &chain_target_leaf : nullptr;
}
constexpr Node chain_source_leaf = menu::with_select_chain(
    menu::int_item(sid(String::STRING_FOR_PAN), get_int, set_int, deluge::ui::widgets::oled::Range{0, 50, 1}),
    chain_source_chain, chain_source_targets);

/// A three-deep chain, so `save_state`/`restore_state` can be round-tripped at depth three. Appended *last* so the
/// visible window at cursor 0 -- and therefore the recorded root goldens -- is unchanged.
constexpr Node deep_leaf =
    menu::int_item(sid(String::STRING_FOR_PAN), get_int, set_int, deluge::ui::widgets::oled::Range{0, 50, 1});
constexpr const Node* deep_inner_children[] = {&deep_leaf};
constexpr Node deep_inner = menu::submenu(sid(String::STRING_FOR_LPF), deep_inner_children);
constexpr const Node* deep_outer_children[] = {&deep_inner};
constexpr Node deep_outer = menu::submenu(sid(String::STRING_FOR_FILTERS), deep_outer_children);

// `sync_leaf` is appended last, like `deep_outer` before it, so the visible window at cursor 0 --
// and therefore the recorded root goldens -- is unchanged (`present_list` draws no scrollbar,
// so even the total count moving from 7 to 8 does not move a pixel there). `chain_source_leaf`
// follows it, for the same reason and with the same effect.
constexpr const Node* settings_children[] = {&lpf_page,   &int_leaf,    &decimal_leaf,
                                             &enum_leaf,  &toggle_leaf, &transpose_leaf,
                                             &deep_outer, &sync_leaf,   &chain_source_leaf};
constexpr Node settings_root = menu::submenu(sid(String::STRING_FOR_SETTINGS), settings_children);

/// The synthetic tree above **and** the real sound root: the shortcut examples below press real
/// pads on the real `Root::Sound` table, and a jump
/// target has to have been given a node id or `handle()` refuses to offer the jump at all.
constexpr const Node* kRoots[] = {&settings_root,      &nodes::sound_root, &nodes::filters_group, &nodes::source_group,
                                  &nodes::voice_group, &nodes::env_group,  &nodes::lfo_group,     &nodes::reverb_group,
                                  &nodes::arp_group,   &flip_list,         &nodes::default_tempo};

/// @brief Two real cells of `paramShortcutsForSounds`, and the second-layer cell that shares one of
///        their pads (`paramShortcutsForSoundsSecondLayer` in `origin/main:src/deluge/gui/ui/menus.cpp`).
/// @{
constexpr uint8_t kLpfFreqX = 8, kLpfFreqY = 7; ///< `&lpfFreqMenu`
constexpr uint8_t kEnv1RelX = 8, kEnv1RelY = 0; ///< `&env1ReleaseMenu`, second layer `&env3ReleaseMenu`
constexpr uint8_t kHpfFreqX = 9, kHpfFreqY = 7; ///< `&hpfFreqMenu`
/// @}

// ---------------------------------------------------------------------------------------------

/// @brief A 128x64 single-panel board, so the same scene can be recorded at the other shipped
///        panel geometry. The 48/64 split comes from `BoardProfile::style_by_index`, not
///        from a switch inside the scene.
constexpr DelugeDisplayDesc kDisplays64[] = {{128, 64, 0}};

DelugeBoard board_64() {
	DelugeBoard b = deluge::ui::shell::kDelugeBoard;
	b.display_height = 64;
	b.display_count = 1;
	b.displays = kDisplays64;
	return b;
}

const BoardProfile& profile_64() {
	static const BoardProfile p = [] {
		static constexpr const deluge::ui::widgets::core::Style* kStyles[] = {
		    &deluge::ui::widgets::core::kDelugeStyle64};
		BoardProfile q = deluge_profile();
		q.style_by_index = kStyles;
		return q;
	}();
	return p;
}

/// Board encoder indices (`kDelugeEncoders`, `ui/shell/profiles/deluge.cpp`): 3 = Select,
/// 4 = GoldUpper, 5 = GoldLower.
constexpr uint8_t kSelectEncoder = 3;
constexpr uint8_t kGoldUpper = 4;
/// Matrix coordinates (`kMatrix`, `ui/shell/profiles/deluge.cpp`).
constexpr uint8_t kSelectEncButtonX = 4, kSelectEncButtonY = 3;
constexpr uint8_t kBackX = 7, kBackY = 1;
constexpr uint8_t kLearnX = 7, kLearnY = 0;
constexpr uint8_t kShiftX = 8, kShiftY = 0;
/// The four instrument-button columns, and the two page-switch buttons -- all six of
/// `HorizontalMenu::buttonAction`'s (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
constexpr uint8_t kSynthX = 5, kSynthY = 0;
constexpr uint8_t kKitX = 5, kKitY = 1;
constexpr uint8_t kMidiX = 5, kMidiY = 2;
constexpr uint8_t kCvX = 5, kCvY = 3;
constexpr uint8_t kCrossScreenX = 6, kCrossScreenY = 2;
constexpr uint8_t kScaleX = 6, kScaleY = 0;

/// @brief A `Shell` over `FakeSurfaceSet` with the application's own scene registry installed.
struct Rig {
	spec::SongFixture song = spec::make_synth_song();
	const BoardProfile& profile;
	deluge::ui::shell::SceneRegistry reg = scene_registry();
	uitest::FakeSurfaceSet fake;
	Shell shell{fake, profile, reg, deluge::ui::shell::Services{}, ShellConfig{}};

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// @brief Tear the stack down, so every scene's `on_exit` always runs.
	///
	/// `MenuScene` is a process singleton (`ui/shell/scene.h`'s `SceneState` cache): an example that
	/// left it -- or anything pushed above it -- on the stack would make the NEXT example's
	/// `on_enter` see stale state instead of a fresh one, exactly the cross-contamination
	/// `support/recorder_scene_fixtures.h`'s `~Rig` was written to stop (a leaked recorder there makes the next
	/// `on_enter` refuse outright and fails every later example). Popping
	/// unconditionally means every example starts from the same place whatever the one before it did.
	~Rig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(SceneKind::Null);
		}
		menu_scene().reset_process_state(); // each example starts with the rows a boot has
	}

	explicit Rig(const DelugeBoard& board = deluge::ui::shell::kDelugeBoard, const BoardProfile& p = deluge_profile())
	    : profile(p), fake(board, p) {}

	/// @brief Resolve a `MenuContext` from the fixture's synth clip and open @p root on it.
	MenuContext open(const Node& root) {
		const MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                                     /*kit_global_fx=*/false);
		(void)menu::assign_node_ids(kRoots);
		menu_scene().open(root, ctx);
		shell.init(SceneId{SceneKind::FirstApp, menu::node_id(root)});
		return ctx;
	}

	/// @brief One raw encoder-edge event on the board's encoder \p index.
	void edges(uint8_t index, int16_t count, uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, index, 0, count}, at_ms);
	}
	/// @brief \p detents clicks of the (detented) select encoder.
	///
	/// A `EncoderKind::Detented` encoder takes `LoweringConfig::edges_per_detent` (2) A-pin edges
	/// per click, so a spec that wants one detent sends two edges.
	void turn(int32_t detents, uint32_t at_ms) { edges(kSelectEncoder, static_cast<int16_t>(detents * 2), at_ms); }
	/// @brief \p delta detents of a gold knob.
	///
	/// The gold knobs are `EncoderKind::Accelerating`, so the raw edge count IS the magnitude and
	/// no `edges_per_detent` division applies; one event is one acted-on turn.
	void gold(uint8_t index, int16_t delta, uint32_t at_ms) { edges(index, delta, at_ms); }
	/// @brief One button press/release at matrix (\p x, \p y).
	void button(uint8_t x, uint8_t y, bool on, uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)}, at_ms);
	}
	/// @brief One pad press/release at absolute grid (\p x, \p y).
	void pad(uint8_t x, uint8_t y, uint8_t velocity, uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, x, y, static_cast<int16_t>(velocity)}, at_ms);
	}
	/// @brief Enter the submenu the cursor is on (a select-encoder press edge).
	void enter(uint32_t at_ms) {
		button(kSelectEncButtonX, kSelectEncButtonY, true, at_ms);
		button(kSelectEncButtonX, kSelectEncButtonY, false, at_ms);
	}
	/// @brief What the grid holds at (\p x, \p y) after the last rendered tick.
	Color pad_colour(uint8_t x, uint8_t y) {
		const auto& g = fake.grid().grid_storage;
		return g.has_value() ? g->at(x, y) : Color{};
	}
	/// @brief `InputClaims::double_claim` for the tick that just ran.
	///
	/// Both render passes share the shell's one `FrameContext` (`Shell::lowering().ctx()`), and
	/// `begin_tick` clears the flag, so this is the answer for the most recent tick.
	bool double_claimed() { return shell.lowering().ctx().claims.double_claim; }
};

/// @brief Did Select's release act on `nodes::lpf_freq` opened at depth 0: follow its chain, or leave the menu?
template <typename R>
bool acted(R& r) {
	return r.shell.stack().depth() == 0 || menu_scene().focused() != &deluge::ui::scenes::menu::nodes::lpf_freq;
}

int depth_of() {
	return menu_scene().state().depth;
}
int cursor_of(int level) {
	return menu_scene().state().list[level].cursor;
}

/// @brief A `UiContext` for a directly-invoked `handle()` call: no lowering, no held buttons.
struct DirectCtx {
	ButtonSet held{};
	deluge::ui::widgets::core::PadMask pads{};
	UiContext ctx;
	explicit DirectCtx(bool shift = false, uint32_t now_ms = 0)
	    : ctx{held, pads, shift, false, now_ms, deluge_profile()} {}
};

/// @brief Whether SHIFT is held on the app's shell, the one its host writes read, for as long as this lives.
struct AppShift {
	explicit AppShift(bool on) { deluge::app::ui_host().shell().lowering().toggle_shift(on, 0); }
	~AppShift() { deluge::app::ui_host().shell().lowering().clear_shift_sticky(); }
	AppShift(const AppShift&) = delete;
	AppShift& operator=(const AppShift&) = delete;
};

/// @brief Whether a lane holds automation.
enum class Automation : uint8_t { None, Automated };

} // namespace

// clang-format off
describe menu_scene_row_icons("scenes::menu::row_icon", $ {
	// `Submenu::drawSubmenuItemsForOled` blits `renderSubmenuItemTypeForOled` on every row
	// (`origin/main:src/deluge/gui/menu_item/submenu.cpp`): the base arrow
	// (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`), `Toggle`'s checkbox, and `Selection`'s
	// checkbox-if-`isToggle()` (`origin/main:src/deluge/gui/menu_item/selection.cpp`).
	it("draws legacy's arrow on every row that is not a toggle", _ {
		select_language();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		for (const Node* n : {&int_leaf, &decimal_leaf, &enum_leaf, &sync_leaf, &lpf_page}) {
			expect(menu::row_icon(*n, ctx)).to_equal(&deluge::ui::gfx::oled::icons::submenu_arrow);
		}
	});

	it("draws a checkbox that follows the value on a toggle-style enum, as Selection::isToggle does", _ {
		select_language();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		constexpr Node toggle_enum = menu::with_selection_is_toggle(enum_leaf);
		g_enum = 0;
		expect(menu::row_icon(toggle_enum, ctx)).to_equal(&deluge::ui::gfx::oled::icons::unchecked_box);
		g_enum = 1;
		expect(menu::row_icon(toggle_enum, ctx)).to_equal(&deluge::ui::gfx::oled::icons::checked_box);
	});

	it("marks the arpeggiator's mode and kit-arp rows toggle-style, as their isToggle() does", _ {
		// `arpeggiator::Mode::isToggle` (`origin/main:src/deluge/gui/menu_item/arpeggiator/mode.h`),
		// `origin/main:src/deluge/gui/menu_item/arpeggiator/include_in_kit_arp.h`.
		expect(nodes::arp_mode.selection_is_toggle).to_be_true();
		expect(nodes::arp_include_in_kit_arp.selection_is_toggle).to_be_true();
	});

	it("shows OFF at zero on legacy's three IntegerWithOff rows", _ {
		// `IntegerWithOff::drawValue` (`origin/main:src/deluge/gui/menu_item/integer.cpp`): voice count, saturation and
		// record count-in.
		expect(nodes::voice_count.bind.style.off_at_zero).to_be_true();
		expect(nodes::saturation.bind.style.off_at_zero).to_be_true();
		expect(nodes::record_count_in.bind.style.off_at_zero).to_be_true();
	});
});

describe menu_scene_composition("scenes::menu::MenuScene composition", $ {
	it("is a grid overlay that neither occludes, dims nor lets the OLED through", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);

		const deluge::ui::shell::Scene& s = menu_scene();
		expect(s.is_grid_overlay()).to_be_true();
		expect(s.occludes_grid()).to_be_false();
		expect(s.oled_transparent(SurfaceRole::Main)).to_be_false();
		expect(s.input_transparent()).to_be_false();
		expect(static_cast<int>(s.kind())).to_equal(static_cast<int>(SceneKind::FirstApp));
	});

	it("draws no pads of its own", _ {
		// Main's `SoundEditor` draws pads only for the shortcut overlay (`SoundEditor::renderMainPads` when
		// `should_render_shortcut_overlay()`, `origin/main:src/deluge/gui/ui/sound_editor.cpp`), and the menu has no
		// such overlay of its own: every pad is the root view's.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		expect(menu_scene().pad_regions()).to_equal(deluge::ui::shell::PadRegions::None);
	});

	it("registers itself as the one application scene, at SceneKind::FirstApp", _ {
		const deluge::ui::shell::SceneRegistry reg = scene_registry();
		expect(reg.find(SceneKind::FirstApp)).to_equal(&menu_scene());
		expect(reg.find(SceneKind::Popup)).to_be_null();
		expect(reg.find(SceneKind::Loading)).to_be_null();
	});

	it("greys the whole main grid for a clip-minder context, sparing the sidebar", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		// `SoundEditor::getGreyoutColsAndRows`'s INSTRUMENT_CLIP arm
		// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`): cols = 0xFFFFFFFE, i.e. every column but the rightmost
		// sidebar one.
		expect(static_cast<uint64_t>(menu_scene().greyout_mask().cols)).to_equal(uint64_t{0xFFFFFFFEu});
		expect(static_cast<uint64_t>(menu_scene().greyout_mask().rows)).to_equal(uint64_t{0});
	});

	it("takes the root UI's own greyout arms: none over the keyboard, the sidebar spared over automation", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		MenuContext ctx = r.open(settings_root);
		// `SoundEditor::getGreyoutColsAndRows`' KEYBOARD_SCREEN and AUTOMATION arms
		// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
		ctx.root_greyout = MenuContext::RootGreyout::SpareSidebar;
		menu_scene().open(settings_root, ctx);
		expect(static_cast<uint64_t>(menu_scene().greyout_mask().cols)).to_equal(uint64_t{0xFFFFFFFCu});
		ctx.root_greyout = MenuContext::RootGreyout::Nothing;
		menu_scene().open(settings_root, ctx);
		expect(static_cast<uint64_t>(menu_scene().greyout_mask().cols)).to_equal(uint64_t{0});
		expect(static_cast<uint64_t>(menu_scene().greyout_mask().rows)).to_equal(uint64_t{0});
	});

	it("resolves on_enter through the node-id registry and refuses an unknown id", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);

		expect(menu_scene().on_enter(SceneId{SceneKind::FirstApp, menu::node_id(int_leaf)})).to_be_true();
		expect(menu_scene().focused()).to_equal(&int_leaf);
		expect(menu_scene().on_enter(SceneId{SceneKind::FirstApp, 60000})).to_be_false();
		// Arg 0 means "the root this context chose". With `MenuScene::roots()` filled it lands on the application's own root for the
		// context the fixture resolved -- a synth clip, so `Root::Sound` -- which is a different node
		// from this spec's hand-built `settings_root`, and that is the point of the check.
		expect(menu_scene().on_enter(SceneId{SceneKind::FirstApp, 0})).to_be_true();
		expect(menu_scene().focused()).to_equal(menu::MenuScene::roots()[size_t(menu::MenuContext::Root::Sound)]);
		expect(menu_scene().focused()).not_().to_equal(&settings_root);
	});
});

describe menu_scene_info_and_custom("scenes::menu::MenuScene Kind::Custom input, and its two battery/firmware CustomItems", $ {
	it("delivers input to a focused custom item, ahead of the scene's own handling", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		g_custom_consumes.handled = 0;
		menu_scene().open(custom_consumes_leaf, ctx);
		expect(menu_scene().focused()).to_equal(&custom_consumes_leaf);

		// `Back` at depth 0 would otherwise be the scene's own root-close case (`Remove`,
		// `handle()`'s case (b)) -- the custom item sees it first, and its own `Pop` wins.
		DirectCtx d;
		const Result res = menu_scene().handle(
		    UiEvent{.kind = UiEvent::Kind::Button, .on = true, .button = ButtonId::Back}, d.ctx);
		expect(g_custom_consumes.handled).to_equal(1);
		expect(res.handled).to_be_true();
		expect(res.actions.size()).to_equal(size_t(1));
		expect(static_cast<int>(res.actions[0].kind)).to_equal(static_cast<int>(deluge::ui::shell::Action::Kind::Pop));
	});

	it("falls through to the scene's own handling when the custom item does not consume the event", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		g_custom_passes_through.handled = 0;
		menu_scene().open(custom_passes_through_leaf, ctx);

		DirectCtx d;
		const Result res = menu_scene().handle(
		    UiEvent{.kind = UiEvent::Kind::Button, .on = true, .button = ButtonId::Back}, d.ctx);
		expect(g_custom_passes_through.handled).to_equal(1); // saw the event ...
		expect(res.handled).to_be_true();                    // ... but the scene's own root Back ran
		expect(static_cast<int>(res.actions[0].kind))
		    .to_equal(static_cast<int>(deluge::ui::shell::Action::Kind::Remove));
	});

	it("firmware_version's real CustomItem draws the build string, centred under its title", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		expect(nodes::firmware_version.kind).to_equal(menu::Kind::Custom);
		expect(nodes::firmware_version.custom).not_().to_be_null();
		menu_scene().open(nodes::firmware_version, ctx);

		deluge::ui::test::Rig48 rig;
		rig.begin_tick(0);
		menu_scene().render_oled(SurfaceRole::Main, rig.frame);

		// Legacy: `MenuItem::renderOLED()` (title, then `drawPixelsForOled()`) ->
		// `firmware::Version::drawPixelsForOled`'s `drawStringCentredShrinkIfNecessary(str, 22, 18, 20)`.
		rig.reference.draw_screen_title(deluge::l10n::getView(String::STRING_FOR_FIRMWARE_VER_MENU_TITLE));
		rig.reference.draw_string_centred_shrink_if_necessary(std::string{kTestFirmwareVersion.view()}.c_str(), 22, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(rig.pbm()).to_equal(rig.reference_pbm());
	});

	it("battery_level's real CustomItem shows the charging suffix after a voltage rise, and not for "
	   "a flat reading", _ {
		// Main's `isCharging` (`Level::timerCallback` in `origin/main:src/deluge/gui/menu_item/battery/level.h`) is a
		// voltage-delta held across timer ticks on the menu item instance -- `BatteryLevelItem`'s `mutable` fields
		// reproduce exactly that, which is why this is a `CustomItem` rather than a stateless `Kind::Info` hook.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		expect(nodes::battery_level.kind).to_equal(menu::Kind::Custom);
		expect(nodes::battery_level.custom).not_().to_be_null();
		menu_scene().open(nodes::battery_level, ctx);

		deluge::ui::test::Rig48 rig;

		// Render 1 (t=0): establishes the baseline (`checked_once_` false -> true), no charging
		// decision made yet.
		batteryMV = 3700;
		rig.begin_tick(0);
		menu_scene().render_oled(SurfaceRole::Main, rig.frame);

		// Render 2 (t=2500, >= the 2000 ms check window): same voltage -- flat, so no " CHG".
		// (3700 - 2600) * 100 / (4200 - 2600) = 68.
		batteryMV = 3700;
		rig.canvas.clear();
		rig.begin_tick(2500);
		menu_scene().render_oled(SurfaceRole::Main, rig.frame);
		rig.reference.clear();
		rig.reference.draw_screen_title(deluge::l10n::getView(String::STRING_FOR_BATTERY_LEVEL_MENU_TITLE));
		rig.reference.draw_string_centred_shrink_if_necessary("68% (3700mV)", 22, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(rig.pbm()).to_equal(rig.reference_pbm());

		// Render 3 (t=5000, >= 2000 ms after the last check): +50 mV, well past the 5 mV threshold
		// -- charging, so " CHG" appears. (3750 - 2600) * 100 / 1600 = 71.
		batteryMV = 3750;
		rig.canvas.clear();
		rig.begin_tick(5000);
		menu_scene().render_oled(SurfaceRole::Main, rig.frame);
		rig.reference.clear();
		rig.reference.draw_screen_title(deluge::l10n::getView(String::STRING_FOR_BATTERY_LEVEL_MENU_TITLE));
		rig.reference.draw_string_centred_shrink_if_necessary("71% (3750mV) CHG", 22, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(rig.pbm()).to_equal(rig.reference_pbm());
	});

	it("CustomItem::on_focus fires once per focus transition, not once per render", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		g_custom_consumes.focused = 0;

		menu_scene().open(custom_consumes_leaf, ctx);
		expect(g_custom_consumes.focused).to_equal(1);

		deluge::ui::test::Rig48 rig;
		for (int i = 0; i < 3; i++) {
			rig.begin_tick(static_cast<uint32_t>(i * 100));
			menu_scene().render_oled(SurfaceRole::Main, rig.frame);
		}
		// Three renders of the same focus, still one `on_focus` call.
		expect(g_custom_consumes.focused).to_equal(1);

		// Leaving and coming back is a fresh focus transition, so it fires again.
		menu_scene().open(settings_root, ctx);
		menu_scene().open(custom_consumes_leaf, ctx);
		expect(g_custom_consumes.focused).to_equal(2);
	});

	it("battery_level's charging baseline resets on refocus, not just once for the process (fix "
	   "round 2)", _ {
		// Without `BatteryLevelItem::on_focus` resetting `checked_once_`, leaving the screen and
		// returning shortly after takes the *stale* baseline's elapsed-time gate -- `now -
		// last_check_ms_ < kChargeCheckMs` this soon after the last real check -- so `charging_`
		// stays at whatever it last was, rather than being re-established fresh for this visit.
		// This example fails (still shows " CHG") if that reset is removed.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);

		// Visit 1: baseline, then a rise past the threshold -- CHG registers.
		menu_scene().open(nodes::battery_level, ctx);
		deluge::ui::test::Rig48 rig;
		batteryMV = 3700;
		rig.begin_tick(0);
		menu_scene().render_oled(SurfaceRole::Main, rig.frame); // baseline
		batteryMV = 3750;
		rig.canvas.clear();
		rig.begin_tick(3000);
		menu_scene().render_oled(SurfaceRole::Main, rig.frame); // +50 mV, >= 2000 ms later -> CHG
		rig.reference.clear();
		rig.reference.draw_screen_title(deluge::l10n::getView(String::STRING_FOR_BATTERY_LEVEL_MENU_TITLE));
		rig.reference.draw_string_centred_shrink_if_necessary("71% (3750mV) CHG", 22, deluge::ui::gfx::oled::FontId::MetricBold20);
		expect(rig.pbm()).to_equal(rig.reference_pbm());

		// Leave: focus something else entirely.
		menu_scene().open(settings_root, ctx);

		// Return, only 500 ms after the last real check (t=3000) -- too soon for a *fresh* check to
		// fire on its own, so the only way this render can show no CHG is if re-focusing itself
		// re-baselined and cleared the stale flag.
		menu_scene().open(nodes::battery_level, ctx);
		batteryMV = 3750; // flat -- unchanged since we left
		rig.canvas.clear();
		rig.begin_tick(3500);
		menu_scene().render_oled(SurfaceRole::Main, rig.frame);
		rig.reference.clear();
		rig.reference.draw_screen_title(deluge::l10n::getView(String::STRING_FOR_BATTERY_LEVEL_MENU_TITLE));
		rig.reference.draw_string_centred_shrink_if_necessary("71% (3750mV)", 22, deluge::ui::gfx::oled::FontId::MetricBold20); // no CHG
		expect(rig.pbm()).to_equal(rig.reference_pbm());
	});

	it("GateSelectionItem's backward arm snaps the cursor to the last REAL output, not to the "
	   "off-time row it just left", _ {
		// `gate::Selection::beginSession` restores `soundEditor.currentSourceIndex` on the way back
		// (`origin/main:src/deluge/gui/menu_item/gate/selection.h`), and `selectButtonPress` never writes that field
		// for the minimum-off-time row -- it returns `&gateOffTimeMenu` before the assignment
		// (`origin/main:src/deluge/gui/menu_item/gate/selection.h`). So main's cursor SNAPS to the last real output
		// chosen, discarding the off-time row, on every backward navigation out of it. `ascend()`'s old blanket
		// `Kind::Custom` exclusion -- "leave `MenuState::list[depth]` alone" -- gives the WRONG answer here: it keeps
		// the cursor on the off-time row itself, because nothing ever moved it. `GateSelectionItem::on_focus_backward`
		// (`nodes/dynamic.cpp`) is what fixes it, and this is the case `node.h` names as the reason a backward arm is
		// needed at all: the forward arm alone (`CustomItem::on_focus`) never fires on the way up.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(nullptr), 0, false, false, false, false);
		(void)menu::assign_node_ids(nodes::kAllRoots); // the real tree: `gate_selection` lives there,
		                                               // not in this file's synthetic `settings_root`.
		menu_scene().open(nodes::gate_selection, ctx);
		r.shell.init(SceneId{SceneKind::FirstApp, menu::node_id(nodes::gate_selection)});
		r.shell.tick(0);
		expect(cursor_of(0)).to_equal(0); // `setValue(0)`'s forward arm -- GATE OUTPUT 1.

		// GATE OUTPUT 3 (row 2), a real output: select descends to `gate_mode`.
		r.turn(2, 10);
		r.shell.tick(20);
		expect(cursor_of(0)).to_equal(2);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 30);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 30);
		r.shell.tick(40);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&nodes::gate_mode);

		// Back out: no divergence yet -- row 2 is exactly what `currentSourceIndex` now holds too,
		// so "keep the cursor" and "restore from `currentSourceIndex`" agree.
		r.button(kBackX, kBackY, true, 60);
		r.shell.tick(70);
		expect(depth_of()).to_equal(0);
		expect(cursor_of(0)).to_equal(2);

		// Walk to MINIMUM OFF TIME (row 4) and select: routes to `gate_off_time`, the one page
		// `gate::Selection`'s own commit never touches.
		r.button(kBackX, kBackY, false, 80);
		r.turn(2, 90);
		r.shell.tick(100);
		expect(cursor_of(0)).to_equal(4);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 110);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 110);
		r.shell.tick(120);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&nodes::gate_off_time);

		// Back out: the cursor snaps to 2 -- the last REAL output -- not to 4, the row just left.
		r.button(kBackX, kBackY, true, 140);
		r.shell.tick(150);
		expect(depth_of()).to_equal(0);
		expect(cursor_of(0)).to_equal(2);
	});

	it("a SELECTED over-long row scrolls, held across quiet ticks", _ {
		// `oled::list`'s selected row runs its label through `scroll_text`, which
		// self-arms the panel's own gate (`request_repaint_after`) whenever the label overflows
		// its row; `tests/unit/ui/widgets/list_spec.cpp`'s "scrolls a selected label..." already pins that
		// mechanics directly. What was untested is the OTHER half: does `present_list`
		// actually reach it with a real, focused, over-long node? Every over-long row the goldens
		// record is unselected -- legacy truncates that case too, so nothing was
		// missing there -- and nothing exercised the selected one through the real scene.
		//
		// `nodes::feature_alt_delay_params`'s label is "Alternative Golden Knob Delay Params" (36
		// characters): comfortably past a 48-panel row, the same margin `unit/ui/widgets/list_spec.cpp`'s own
		// 41-character fixture uses. It sits at row 5 of `kRuntimeFeatureChildren`
		// (`menu/nodes/settings.h`: drum_randomizer, fine_tempo, quantize, catch_notes,
		// delete_unused_kit_rows, *alt_delay_params*, ...) -- `focused()` cannot confirm the cursor
		// landed on it (it names the node ON SCREEN, `st_.path[depth]`, which a turn never moves;
		// only a descent would), so this is deliberately self-checking instead: if a future reorder
		// ever puts a short label at row 5, the label will not overflow its row and `offset` will
		// stay 0, failing loudly rather than silently checking the wrong row.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(nullptr), 0, false, false, false, false);
		(void)menu::assign_node_ids(nodes::kAllRoots); // the real tree, not this file's synthetic one
		menu_scene().open(nodes::runtime_features, ctx);
		r.shell.init(SceneId{SceneKind::FirstApp, menu::node_id(nodes::runtime_features)});
		r.shell.tick(0);

		for (int i = 0; i < 5; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		expect(cursor_of(0)).to_equal(5);

		// Held across quiet ticks -- no input at all -- past `kScrollTime` (400 ms) plus one step
		// (`kScrollStepForwardMs`, 15 ms): the offset must have moved off zero on its own.
		expect(menu_scene().state().scroll[0].offset).to_equal(int16_t(0)); // not yet -- the pause
		r.shell.tick(460);
		r.shell.tick(475);
		expect(menu_scene().state().scroll[0].offset).to_be_greater_than(0);
	});
});

describe menu_scene_navigation("scenes::menu::MenuScene navigation", $ {
	it("a select-encoder detent moves the cursor without touching the model", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		expect(cursor_of(0)).to_equal(0);

		r.turn(1, 10);
		r.shell.tick(20);
		expect(cursor_of(0)).to_equal(1);
		expect(depth_of()).to_equal(0);

		r.turn(-1, 30);
		r.shell.tick(40);
		expect(cursor_of(0)).to_equal(0);
	});

	it("select on a submenu row descends, and back ascends", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);

		// Cursor is on the LPF page (row 0); a select-encoder press enters it.
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 10);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 10);
		r.shell.tick(20);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&lpf_page);

		r.button(kBackX, kBackY, true, 30);
		r.shell.tick(40);
		expect(depth_of()).to_equal(0);
		expect(menu_scene().focused()).to_equal(&settings_root);
	});

	it("a Back that ascends to the root is delivered once, and the next Back closes the menu", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.enter(10);
		r.shell.tick(20);
		expect(depth_of()).to_equal(1);

		// Owned below the root: the render reads it and `after_render` ascends, and it reaches `handle()` nowhere.
		r.button(kBackX, kBackY, true, 30);
		r.shell.tick(40);
		expect(depth_of()).to_equal(0);
		expect(r.shell.stack().depth()).to_equal(size_t(1));

		// At the root the menu owns no Back, so `handle()` closes the editor.
		r.button(kBackX, kBackY, false, 50);
		r.button(kBackX, kBackY, true, 60);
		r.shell.tick(70);
		expect(r.shell.stack().depth()).to_equal(size_t(0));
	});

	it("a Select turn and a Back at the root in one tick: the turn moves the cursor, then the menu closes", _ {
		// Main handles them in order: the turn, then `goUpOneLevel`'s exit.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.turn(1, 10);
		r.button(kBackX, kBackY, true, 10);
		r.shell.tick(20);
		expect(cursor_of(0)).to_equal(1);
		expect(r.shell.stack().depth()).to_equal(size_t(1));
		r.shell.tick(21);
		expect(r.shell.stack().depth()).to_equal(size_t(0));
	});

	it("a select that enters a submenu and a Back in one tick: enters, then ascends", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.enter(10);
		r.button(kBackX, kBackY, true, 10);
		r.shell.tick(20);
		expect(depth_of()).to_equal(1);
		r.shell.tick(21);
		expect(depth_of()).to_equal(0);
		expect(r.shell.stack().depth()).to_equal(size_t(1)); // ascended, not closed
	});

	it("a Select turn and the press after it in one tick both reach the menu that took the input", _ {
		// The press enters in `after_render`, after both were routed, so neither reaches the page it opens.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.turn(1, 10);
		r.enter(10);
		r.shell.tick(20);
		expect(depth_of()).to_equal(1);
		expect(cursor_of(0)).to_equal(1);
		expect(cursor_of(1)).to_equal(0);
	});

	it("select descends on release, not press", _ {
		// `SoundEditor::buttonAction` acts on `!on` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 10);
		r.shell.tick(20);
		expect(depth_of()).to_equal(0);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 30);
		r.shell.tick(40);
		expect(depth_of()).to_equal(1);
	});

	it("a select press used up by a value turn does not act on its release", _ {
		// `Value::selectEncoderAction` uses the press up while Select is held
		// (`origin/main:src/deluge/gui/menu_item/value.h`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(int_leaf);
		r.shell.tick(0);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 10);
		r.shell.tick(20);
		r.turn(1, 30);
		r.shell.tick(40);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 50);
		r.shell.tick(60);
		r.shell.tick(70);
		expect(r.shell.stack().depth()).to_equal(size_t(1));
		expect(menu_scene().focused()).to_equal(&int_leaf);
	});

	it("the release of the press that opened the menu does not act", _ {
		// `SoundEditor::opened` uses the press up (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 0);
		(void)r.open(settings_root);
		r.shell.tick(5);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 10);
		r.shell.tick(20);
		expect(depth_of()).to_equal(0);
	});

	it("select does nothing in learn mode: LEARN held on an item that allows learn", _ {
		// On a param leaf at depth 0 Select's release follows the patch-cable chain; in learn mode it does nothing.
		// `SoundEditor::buttonAction`'s LEARN arm enters `UI_MODE_MIDI_LEARN`
		// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), in which its Select arm does not act. A param allows
		// learn (`MenuItemWithCCLearning`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(nodes::lpf_freq);
		r.shell.tick(0);
		r.button(kLearnX, kLearnY, true, 10);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 20);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 30);
		r.shell.tick(40);
		r.shell.tick(50);
		expect(acted(r)).to_be_false();
	});

	it("LEARN on an item that refuses learn raises main's CANT_LEARN popup", _ {
		// `SoundEditor::buttonAction`'s LEARN arm (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(int_leaf);
		r.shell.tick(0);
		r.button(kLearnX, kLearnY, true, 10);
		r.shell.tick(20);
		r.shell.tick(30);
		expect(std::string(r.shell.notices().last_popup_text()))
		    .to_equal(std::string(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_LEARN)));
	});

	it("Shift+LEARN unlearns the focused param's knob, with main's UNLEARNED popup", _ {
		// `SoundEditor::buttonAction`'s LEARN arm (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) ->
		// `MenuItemWithCCLearning::unlearnAction`.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(nodes::lpf_freq);
		r.shell.tick(0);
		const std::optional<deluge::project::OwnerParamTarget> target = menu_scene().learn_target();
		expect(target.has_value()).to_be_true();
		if (!target) {
			return;
		}
		expect(ctx.ports.learn->learn(*target, deluge::project::MidiCommand{.channel_or_zone = 18, .note_or_cc = 20},
		                              std::nullopt))
		    .to_be_true();
		expect(ctx.model->mappings.find(*target)).not_().to_be_null();
		r.button(kShiftX, kShiftY, true, 100);
		r.button(kLearnX, kLearnY, true, 110);
		r.shell.tick(120);
		r.shell.tick(130);
		expect(ctx.model->mappings.find(*target)).to_be_null();
		expect(std::string(r.shell.notices().last_popup_text()))
		    .to_equal(std::string(deluge::l10n::get(deluge::l10n::String::STRING_FOR_UNLEARNED)));
	});

	it("while learning, LEARN fast-blinks at main's 60 ms", _ {
		// `blinkLed(IndicatorLED::LEARN, 255, 1)` (main's `SoundEditor::buttonAction`,
		// `origin/main:src/deluge/gui/ui/sound_editor.cpp`), `kFastFlashTime`; the release puts back the item's own
		// blink or nothing (its LEARN release arm).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(nodes::lpf_freq);
		r.shell.tick(0);
		const auto learn_led = [] {
			deluge::ui::widgets::core::LedFrame f;
			menu_scene().leds(f);
			for (const auto& [id, state] : f.entries()) {
				if (id == static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Learn)) {
					return state;
				}
			}
			return deluge::ui::widgets::core::LedState{deluge::ui::widgets::core::LedState::Kind::Off, 0, 0};
		};
		const auto lit = [&r] { return r.fake.leds().desired_on[static_cast<size_t>(ButtonId::Learn)]; };
		r.button(kLearnX, kLearnY, true, 10);
		r.shell.tick(15);
		expect(learn_led().kind).to_equal(deluge::ui::widgets::core::LedState::Kind::Shared);
		expect(learn_led().rate).to_equal(deluge::ui::widgets::core::BlinkRate::Fast);
		// `ledBlinkState[1] = initialState` with the timer armed from the press (`blinkLed` in `origin/main:src/deluge/hid/led/indicator_leds.cpp`):
		// lit for its first 60 ms from the press, as routed at 15, then toggling every 60.
		expect(lit()).to_be_true();
		r.shell.tick(70);
		expect(lit()).to_be_true();
		r.shell.tick(80);
		expect(lit()).to_be_false();
		r.shell.tick(140);
		expect(lit()).to_be_true();
		r.button(kLearnX, kLearnY, false, 150);
		r.shell.tick(155);
		expect(learn_led().rate).not_().to_equal(deluge::ui::widgets::core::BlinkRate::Fast);
	});

	it("LEARN enters no learn mode with Shift held, a pad held, or on an item that refuses learn", _ {
		// `SoundEditor::buttonAction`'s LEARN arm: learn mode needs
		// `!currentUIMode` (`origin/main:src/deluge/gui/ui/ui.h`) (a held pad is auditioning or notes-pressed), Shift
		// up (Shift makes it the unlearn) and `allowsLearnMode()`. In each case Select's release acts: at depth 0 on a
		// leaf it leaves the menu.
		select_language();
		deluge::base::notify::dirty().drain();
		{
			Rig r;
			(void)r.open(nodes::lpf_freq);
			r.shell.tick(0);
			r.button(kShiftX, kShiftY, true, 5);
			r.button(kLearnX, kLearnY, true, 10);
			r.shell.tick(1'000);
			r.button(kShiftX, kShiftY, false, 2'000); // a hold, not a tap: no sticky shift
			r.shell.tick(2'010);
			r.button(kSelectEncButtonX, kSelectEncButtonY, true, 2'020);
			r.button(kSelectEncButtonX, kSelectEncButtonY, false, 2'030);
			r.shell.tick(2'040);
			r.shell.tick(2'050);
			expect(acted(r)).to_be_true();
		}
		{
			Rig r;
			(void)r.open(nodes::lpf_freq);
			r.shell.tick(0);
			r.pad(17, 0, 127, 5); // an audition pad
			r.shell.tick(6);
			r.button(kLearnX, kLearnY, true, 10);
			r.shell.tick(11);
			r.pad(17, 0, 0, 15);
			r.shell.tick(16);
			r.button(kSelectEncButtonX, kSelectEncButtonY, true, 20);
			r.button(kSelectEncButtonX, kSelectEncButtonY, false, 30);
			r.shell.tick(40);
			r.shell.tick(50);
			expect(acted(r)).to_be_true();
		}
		{
			Rig r;
			// A plain `Integer`: `MenuItem::allowsLearnMode()` (`origin/main:src/deluge/gui/menu_item/menu_item.h`) is false.
			(void)r.open(int_leaf);
			r.shell.tick(0);
			r.button(kLearnX, kLearnY, true, 10);
			r.button(kSelectEncButtonX, kSelectEncButtonY, true, 20);
			r.button(kSelectEncButtonX, kSelectEncButtonY, false, 30);
			r.shell.tick(40);
			r.shell.tick(50);
			// The menu has gone; the CANT_LEARN popup the press raised may still be up.
			expect(r.shell.stack().remove(SceneKind::FirstApp)).to_be_false();
		}
	});

	it("a select turn on a bespoke Value page uses the held press up", _ {
		// The CV output selection is a `Selection` (`origin/main:src/deluge/gui/menu_item/cv/selection.h`):
		// `Value::selectEncoderAction` uses the press up while Select is held
		// (`origin/main:src/deluge/gui/menu_item/value.h` `Value<T>::selectEncoderAction`), so the release neither
		// opens the output nor ascends.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(nullptr), 0, false, false, false, false);
		(void)menu::assign_node_ids(nodes::kAllRoots); // the real tree: `cv_selection` lives there
		menu_scene().open(nodes::cv_selection, ctx);
		r.shell.init(SceneId{SceneKind::FirstApp, menu::node_id(nodes::cv_selection)});
		r.shell.tick(0);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 10);
		r.shell.tick(20);
		r.turn(1, 30);
		r.shell.tick(40);
		expect(cursor_of(0)).to_equal(1);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 50);
		r.shell.tick(60);
		r.shell.tick(70);
		expect(r.shell.stack().depth()).to_equal(size_t(1));
		expect(depth_of()).to_equal(0);
		expect(menu_scene().focused()).to_equal(&nodes::cv_selection);
	});

	it("back at the root removes the scene off the stack", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		expect(r.shell.stack().depth()).to_equal(size_t(1));

		// `handle()` directly, so the `Result` itself is the assertion (`SoundEditor::buttonAction`'s BACK arm ->
		// `goUpOneLevel()` -> `exitCompletely()`). `Remove`, not `Pop`:
		// `Pop{.pop_to = kind}` still pops everything ABOVE `kind` too
		// (`SceneStack::pop`), which is wrong for "close just me" the moment a `Notices`
		// overlay legitimately sits above this scene (see the test right after this one).
		DirectCtx d;
		const Result res = menu_scene().handle(
		    UiEvent{.kind = UiEvent::Kind::Button, .on = true, .button = ButtonId::Back}, d.ctx);
		expect(res.handled).to_be_true();
		expect(res.actions.size()).to_equal(size_t(1));
		expect(static_cast<int>(res.actions[0].kind)).to_equal(static_cast<int>(deluge::ui::shell::Action::Kind::Remove));
		expect(static_cast<int>(res.actions[0].pop_to)).to_equal(static_cast<int>(SceneKind::FirstApp));

		// And through the shell: the menu owns no Back at the root, so it reaches `handle()` and the
		// stack empties.
		r.button(kBackX, kBackY, true, 10);
		r.shell.tick(20);
		expect(r.shell.stack().depth()).to_equal(size_t(0));
	});

	it("reopening a root lands on the row it was closed on", _ {
		// Each of main's `Submenu` objects keeps its `current_item_` for the life of the firmware
		// (`Submenu::beginSession` in `origin/main:src/deluge/gui/menu_item/submenu.cpp`): closing the editor forgets
		// nothing.
		select_language();
		deluge::base::notify::dirty().drain();
		menu_scene().reset_process_state();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.turn(1, 10);
		r.shell.tick(20);
		expect(cursor_of(0)).to_equal(1);
		r.button(kBackX, kBackY, true, 30);
		r.shell.tick(40);
		expect(r.shell.stack().depth()).to_equal(size_t(0));

		(void)r.open(settings_root);
		r.shell.tick(50);
		expect(cursor_of(0)).to_equal(1);
	});

	it("each root remembers its own row, and a submenu its own", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		menu_scene().reset_process_state();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.turn(1, 10);
		r.shell.tick(20);
		(void)r.open(lpf_page);
		r.shell.tick(30);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0);
		(void)r.open(settings_root);
		r.shell.tick(40);
		expect(cursor_of(0)).to_equal(1);

		// Into the LPF page from row 0, move its column, back out, and in again: the page keeps its column.
		r.turn(-1, 50);
		r.shell.tick(60);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 70);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 70);
		r.shell.tick(80);
		expect(menu_scene().focused()).to_equal(&lpf_page);
		r.button(kBackX, kBackY, true, 90);
		r.shell.tick(100);
		const int8_t lpf_column = menu_scene().state().columns[1].focused;
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 110);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 110);
		r.shell.tick(120);
		expect(static_cast<int>(menu_scene().state().columns[1].focused)).to_equal(static_cast<int>(lpf_column));
	});

	it("going up from a leaf at the root closes the menu", _ {
		// `SoundEditor::goUpOneLevel`'s depth-0 arm is `exitCompletely()`: a leaf a
		// shortcut jumped straight to, or a scene opener whose scene returned, closes the editor when it goes up.
		select_language();
		deluge::base::notify::dirty().drain();
		menu_scene().reset_process_state();
		Rig r;
		(void)r.open(int_leaf);
		r.shell.tick(0);
		expect(r.shell.stack().depth()).to_equal(size_t(1));
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 10);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 10);
		r.shell.tick(20);
		r.shell.tick(30);
		expect(r.shell.stack().depth()).to_equal(size_t(0));
	});

	it("back at the root leaves a live overlay above it untouched", _ {
		// `Pop{.pop_to = FirstApp}` would tear the overlay down along with the menu --
		// `SceneStack::pop(kind)` removes that kind AND everything above it. `Remove` must excise only the menu, leaving the overlay (wherever it
		// sits) exactly as it was.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);

		// A `Notices`-driven overlay legitimately pushed above the menu (the shell's own `Popup`
		// slot is wired regardless of the application's registry -- `Shell`'s constructor fills
		// `table_[Popup]` unconditionally).
		expect(r.shell.stack().push(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::Popup})).to_be_true();
		expect(r.shell.stack().depth()).to_equal(size_t(2));

		r.button(kBackX, kBackY, true, 10);
		r.shell.tick(20);
		expect(r.shell.stack().depth()).to_equal(size_t(1)); // only the menu is gone
		expect(r.shell.stack().top().kind()).to_equal(deluge::ui::shell::SceneKind::Popup);
	});

	it("routes a horizontal turn as legacy's item does: a page keeps it, a param leaf passes it on", _ {
		// `HorizontalMenu` has no `horizontalEncoderAction`; `Param::horizontalEncoderAction` hands the turn to the root.
		using HorizontalTurn = menu::MenuScene::HorizontalTurn;
		Rig r;
		(void)r.open(nodes::lpf);
		r.shell.tick(0);
		expect(menu_scene().route_horizontal_turn(1, false, 10)).to_equal(HorizontalTurn::Menu);
		Rig r2;
		(void)r2.open(nodes::lpf_freq);
		r2.shell.tick(0);
		expect(menu_scene().route_horizontal_turn(1, false, 10)).to_equal(HorizontalTurn::Root);
		expect(menu_scene().route_horizontal_turn(-1, true, 20)).to_equal(HorizontalTurn::Root);
	});

	it("passes a patch cable page's horizontal turn on only after its cursor has stood at an edge half a second", _ {
		// `PatchCableStrength::horizontalEncoderAction`: the decimal cursor moves first; at an edge the first turn arms
		// `kShortPressTime`, a turn after it goes to the root, and any move starts over.
		using HorizontalTurn = menu::MenuScene::HorizontalTurn;
		Rig r;
		(void)r.open(nodes::vibrato);
		r.shell.tick(0);
		menu_scene().state_for_spec().decimal_pos = 1;
		expect(menu_scene().route_horizontal_turn(1, false, 100)).to_equal(HorizontalTurn::Menu); // moves
		menu_scene().state_for_spec().decimal_pos = 0;
		expect(menu_scene().route_horizontal_turn(1, false, 200)).to_equal(HorizontalTurn::Menu); // arms
		expect(menu_scene().route_horizontal_turn(1, false, 600)).to_equal(HorizontalTurn::Menu);
		expect(menu_scene().route_horizontal_turn(1, false, 701)).to_equal(HorizontalTurn::Root);
		expect(menu_scene().route_horizontal_turn(-1, false, 800)).to_equal(HorizontalTurn::Menu); // moves
		expect(menu_scene().route_horizontal_turn(1, false, 900)).to_equal(HorizontalTurn::Menu); // re-arms
	});

	it("holds a patch cable page's cursor still while X_ENC is held, and passes the turn on after the delay", _ {
		using HorizontalTurn = menu::MenuScene::HorizontalTurn;
		Rig r;
		(void)r.open(nodes::vibrato);
		r.shell.tick(0);
		menu_scene().state_for_spec().decimal_pos = 1;
		expect(menu_scene().route_horizontal_turn(1, true, 100)).to_equal(HorizontalTurn::Neither);
		expect(menu_scene().route_horizontal_turn(1, true, 700)).to_equal(HorizontalTurn::Root);
	});

	it("over the automation view swallows a shortcut to an item with no param, and still takes a param's", _ {
		// `SoundEditor::potentialShortcutPadAction` refuses a shortcut whose item has no param kind while the root is
		// the automation view (LPF MODE at (8,5) is a setting); a param's shortcut is taken as anywhere else.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		menu_scene().set_root_facts(MenuContext::RootGreyout::SpareSidebar, deluge::ui::scenes::menu::RootView::Automation);
		r.shell.tick(0);
		r.button(kShiftX, kShiftY, true, 10);
		r.pad(8, 5, 64, 20);
		r.pad(8, 5, 0, 25);
		r.shell.tick(30);
		expect(menu_scene().focused()).to_equal(&settings_root);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 40);
		r.shell.tick(50);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
	});

	it("takes a shortcut to an item with no param over any other root", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.button(kShiftX, kShiftY, true, 10);
		r.pad(8, 5, 64, 20);
		r.shell.tick(30);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_mode);
	});

	it("a shift-held shortcut pad replaces the scene at that node, and state_lines says so", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		expect(r.shell.state_lines()).to_contain("app16/" + std::to_string(menu::node_id(settings_root)));

		// Shift held, then the pad: `handle()` answers with a Replace naming the node to open, the
		// router applies it, and `on_enter` re-targets on the way back in -- so `SceneId::arg`, and
		// therefore `state_lines()`, stay truthful about which node is open. That node is the filters
		// group, focused on the frequency column: `SoundEditor::setup(clip, item, …)` opens a named
		// item on the chained page that lists it (`maybeGetParentMenu`, `parent->focusChild`).
		r.button(kShiftX, kShiftY, true, 10);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 20);
		r.shell.tick(30);
		expect(menu_scene().focused()).to_equal(&nodes::filters_group);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
		expect(depth_of()).to_equal(0);
		expect(r.shell.stack().depth()).to_equal(size_t(1));
		expect(r.shell.state_lines()).to_contain("app16/" + std::to_string(menu::node_id(nodes::filters_group)));

		// Without shift the pad is not a shortcut (`SoundEditor::potentialShortcutPadAction`'s
		// `Buttons::isShiftButtonPressed()` (`origin/main:src/deluge/hid/buttons.h`) gate), and nothing moves.
		r.button(kShiftX, kShiftY, false, 40);
		r.pad(kHpfFreqX, kHpfFreqY, 64, 50);
		r.shell.tick(60);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
	});

	it("takes a shortcut pad without shift when the press says an audition holds it, and not otherwise", _ {
		// `SoundEditor::potentialShortcutPadAction`'s other half: an audition held over the instrument clip view. The
		// host reads the UI mode and the root and puts the reason on the press it feeds (`Shell::on_host_pad`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(nodes::sound_root);
		r.shell.tick(0);
		r.shell.on_host_pad(kLpfFreqX, kLpfFreqY, 64, /*shortcut_without_shift=*/false, 10);
		r.shell.on_host_pad(kLpfFreqX, kLpfFreqY, 0, false, 12);
		r.shell.tick(20);
		expect(menu_scene().focused()).to_equal(&nodes::sound_root);

		r.shell.on_host_pad(kLpfFreqX, kLpfFreqY, 64, /*shortcut_without_shift=*/true, 30);
		r.shell.on_host_pad(kLpfFreqX, kLpfFreqY, 0, false, 32);
		r.shell.tick(40);
		expect(menu_scene().focused()).to_equal(&nodes::filters_group);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
	});

	it("handles each of two shortcut presses in one tick by its own reason, SHIFT's and an audition's", _ {
		// Legacy decides per press. Three presses reach the menu before one tick: HPF frequency with SHIFT held, LPF
		// frequency an audition's (SHIFT up by then), and HPF frequency again with neither, which is no shortcut.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(nodes::sound_root);
		r.shell.tick(0);
		r.button(kShiftX, kShiftY, true, 10);
		r.shell.on_host_pad(kHpfFreqX, kHpfFreqY, 64, false, 11);
		r.shell.on_host_pad(kHpfFreqX, kHpfFreqY, 0, false, 12);
		r.button(kShiftX, kShiftY, false, 13);
		r.shell.on_host_pad(kLpfFreqX, kLpfFreqY, 64, /*shortcut_without_shift=*/true, 14);
		r.shell.on_host_pad(kLpfFreqX, kLpfFreqY, 0, false, 15);
		r.shell.on_host_pad(kHpfFreqX, kHpfFreqY, 64, false, 16);
		r.shell.on_host_pad(kHpfFreqX, kHpfFreqY, 0, false, 17);
		r.shell.tick(20);
		r.shell.tick(30);
		// The audition's jump is the last one taken; the unflagged third press moved nothing.
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
	});

	it("re-roots the open menu at another root, landed on a column, through one Replace", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(nodes::sound_root);
		r.shell.tick(0);
		MenuContext row = ctx;
		row.root = MenuContext::Root::NoteRowEditor;
		(void)menu::assign_node_ids(menu::nodes::kAllRoots);
		// ITERANCE, the page's third column, so the landing is the re-root's and not the page's default focus.
		menu_scene().reroot(nodes::note_row_editor_root, row, nodes::note_row_iterance);
		r.shell.tick(10);
		r.shell.tick(20);
		expect(menu_scene().menu_context().root).to_equal(MenuContext::Root::NoteRowEditor);
		expect(menu_scene().focused()).to_equal(&nodes::note_row_editor_root);
		expect(menu_scene().focused_value()).to_equal(&nodes::note_row_iterance);
		expect(r.shell.stack().depth()).to_equal(size_t(1));
	});

	it("a shortcut jump off a horizontal page cancels its notification", _ {
		// `SoundEditor::setup` -> `beginScreen` -> `endScreen` runs the old item's `HorizontalMenu::endSession`, which
		// cancels a notification popup (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(nodes::filters_group);
		r.shell.tick(0);
		deluge::base::notify::Notice discard;
		while (deluge::base::notify::notices().pop(discard)) {}
		deluge::ui::scenes::spec::PopupCapture popups;
		r.button(kShiftX, kShiftY, true, 10);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 20);
		r.shell.tick(30); // handles the pad
		expect(popups.count(deluge::ui::scenes::spec::PopupEvent::Kind::CANCEL_NOTIFICATION)).to_be_greater_than(size_t{0});
		r.button(kShiftX, kShiftY, false, 40);
	});

	it("takes the second shortcut layer only on a second press of the focused item's own pad", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);

		// Main's `secondLayerShortcutsToggled` (`SoundEditor::potentialShortcutPadAction` in
		// `origin/main:src/deluge/gui/ui/sound_editor.cpp`) -- and the reason `shortcut_node`'s second argument is NOT
		// "shift is held": shift is held throughout here.
		r.button(kShiftX, kShiftY, true, 0);
		r.pad(kEnv1RelX, kEnv1RelY, 64, 10);
		r.shell.tick(20);
		expect(menu_scene().focused_value()).to_equal(&nodes::env1_release);

		// Same pad again: the second layer's `&env3ReleaseMenu`.
		r.pad(kEnv1RelX, kEnv1RelY, 64, 30);
		r.shell.tick(40);
		expect(menu_scene().focused_value()).to_equal(&nodes::env3_release);

		// A different pad clears the toggle, so the pad after it is first-layer again.
		r.pad(kLpfFreqX, kLpfFreqY, 64, 50);
		r.shell.tick(60);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
		r.pad(kEnv1RelX, kEnv1RelY, 64, 70);
		r.shell.tick(80);
		expect(menu_scene().focused_value()).to_equal(&nodes::env1_release);
	});

	it("returns one Replace action naming the page that lists the target", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);

		DirectCtx shifted(/*shift=*/true);
		const Result res = menu_scene().handle(
		    UiEvent{.kind = UiEvent::Kind::Pad, .x = kLpfFreqX, .y = kLpfFreqY, .velocity = 64, .on = true},
		    shifted.ctx);
		expect(res.handled).to_be_true();
		// The press is also SHIFT's first sight of the menu, so the overlay's repaint may ride beside it.
		const auto is_replace = [](const deluge::ui::shell::Action& a) {
			return a.kind == deluge::ui::shell::Action::Kind::Replace;
		};
		expect(std::ranges::count_if(res.actions, is_replace)).to_equal(1);
		const auto replace = std::ranges::find_if(res.actions, is_replace);
		expect(std::distance(res.actions.begin(), replace)).to_be_less_than(std::ssize(res.actions));
		if (replace != res.actions.end()) {
			expect(static_cast<int>(replace->id.kind)).to_equal(static_cast<int>(SceneKind::FirstApp));
			expect(static_cast<int>(replace->id.arg)).to_equal(static_cast<int>(menu::node_id(nodes::filters_group)));
		}
		// `handle()` itself moves nothing: the router's Replace does, through `on_enter`.
		expect(menu_scene().focused()).to_equal(&settings_root);
	});

	it("a pad whose node does not apply stays put and says PARAMETER NOT APPLICABLE", _ {
		const spec::ShortcutLayout pinned_v3{deluge::project::ShortcutsVersion::V3}; // the layout the lookups name
		// `SoundEditor::setup`: `checkPermissionToBeginSession` answers NO, it shows the popup and
		// opens nothing.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		// The first pad whose node does not apply to this synth.
		uint8_t px = 255;
		uint8_t py = 255;
		for (uint8_t x = 0; x < 14 && px == 255; x++) {
			for (uint8_t y = 0; y < 8 && px == 255; y++) {
				const Node* n = menu::shortcut_node(menu_scene().menu_context().root, deluge::project::ShortcutsVersion::V3, false, x, y);
				if (n != nullptr && !menu::shortcut_applies(*n, menu_scene().menu_context())) {
					px = x;
					py = y;
				}
			}
		}
		expect(px).not_().to_equal(255);

		r.button(kShiftX, kShiftY, true, 10);
		r.pad(px, py, 64, 20);
		r.shell.tick(30);
		r.shell.tick(40);
		expect(menu_scene().focused()).to_equal(&settings_root);
		expect(r.shell.notices().last_popup_text())
		    .to_equal(std::string{deluge::l10n::get(String::STRING_FOR_PARAMETER_NOT_APPLICABLE)});
	});

	it("a coming-soon pad inside the menu says Feature not (yet?) implemented and stays put", _ {
		// `potentialShortcutPadAction`: a `comingSoonMenu` cell pops STRING_FOR_UNIMPLEMENTED and opens nothing.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		expect(menu::shortcut_coming_soon(menu_scene().menu_context().root, 4, 2)).to_be_true();
		r.button(kShiftX, kShiftY, true, 10);
		r.pad(4, 2, 64, 20);
		r.shell.tick(30);
		r.shell.tick(40);
		expect(menu_scene().focused()).to_equal(&settings_root);
		expect(r.shell.notices().last_popup_text())
		    .to_equal(std::string{deluge::l10n::get(String::STRING_FOR_UNIMPLEMENTED)});
	});

	it("says Feature not (yet?) implemented only on the roots and cells main's table marks, and only with Shift", _ {
		select_language();
		const std::string unimplemented{deluge::l10n::get(String::STRING_FOR_UNIMPLEMENTED)};
		struct Case {
			MenuContext::Root root;
			uint8_t x, y;
			bool shift;
			bool says;
		};
		const Case cases[] = {
		    {MenuContext::Root::Settings, 4, 2, true, false},    // a sound cell, but not on this root
		    {MenuContext::Root::NoteEditor, 4, 2, true, false},  // likewise
		    {MenuContext::Root::AudioClip, 4, 2, true, false},   // the audio clip's table has only (7,7)
		    {MenuContext::Root::AudioClip, 7, 7, true, true},    // the control: its own cell
		    {MenuContext::Root::Sound, 4, 2, false, false},      // the cell, but not a shortcut without Shift
		    {MenuContext::Root::Sound, 4, 2, true, true},        // the control: the cell, with Shift
		};
		for (const Case& c : cases) {
			deluge::base::notify::dirty().drain();
			Rig r;
			MenuContext ctx = r.open(settings_root);
			ctx.root = c.root;
			menu_scene().open(settings_root, ctx);
			r.shell.tick(0);
			if (c.shift) {
				r.button(kShiftX, kShiftY, true, 10);
			}
			r.pad(c.x, c.y, 64, 20);
			r.shell.tick(30);
			r.shell.tick(40);
			expect(r.shell.notices().last_popup_text() == unimplemented).to_equal(c.says);
		}
	});

	it("a coming-soon pad from the scene over the menu says so and jumps nowhere", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		expect(menu_scene().shortcut_jump(5, 3).has_value()).to_be_false();
		r.shell.tick(10);
		expect(r.shell.notices().last_popup_text())
		    .to_equal(std::string{deluge::l10n::get(String::STRING_FOR_UNIMPLEMENTED)});
	});

	it("a range-dependent jump on a multisampled source lands, after the range pick, on the page", _ {
		const spec::ShortcutLayout pinned_v3{deluge::project::ShortcutsVersion::V3}; // the layout the lookups name
		// `setup()` puts the picker first (MUST_SELECT_RANGE); the picker's select answers the item, and
		// `SoundEditor`'s select arm enters it on its horizontal page, focused on it
		// (`maybeGetParentMenu`, `focusChild`, then `enterSubmenu`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1);
		deluge::edits::recordRanges(*sound, 0);
		(void)r.open(settings_root);
		r.shell.tick(0);
		const Node* target = menu::shortcut_node(menu_scene().menu_context().root, deluge::project::ShortcutsVersion::V3, false, 2, 1);
		expect(target).to_equal(&nodes::source0_transpose);

		r.button(kShiftX, kShiftY, true, 10);
		r.pad(2, 1, 64, 20);
		r.shell.tick(30);
		r.button(kShiftX, kShiftY, false, 40);
		r.shell.tick(50);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		expect(menu_scene().state().walk.pending_after_range).to_equal(&nodes::source0_transpose);

		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 60);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 60);
		r.shell.tick(70);
		r.shell.tick(90);
		expect(depth_of()).to_equal(1);
		const Node* page = menu_scene().focused();
		expect(page).not_().to_be_null();
		if (page != nullptr) {
			expect(page->kind).to_equal(menu::Kind::Submenu);
			expect(page->layout).to_equal(menu::Layout::Horizontal);
		}
		expect(menu_scene().focused_value()).to_equal(&nodes::source0_transpose);
	});

	it("a jump to a page whose column is not range-dependent drops the picked range, as main's beginSession", _ {
		// `setup()` keeps `currentMultiRange` in the open editor, then `beginScreen` begins the landing's page:
		// `HorizontalMenu::beginSession` keeps the range only for a range-dependent column, so a jump to the LPF page
		// drops it and a later jump to the transpose asks for a range again.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1);
		deluge::edits::recordRanges(*sound, 0);
		(void)r.open(settings_root);
		r.shell.tick(0);
		const auto jump = [&](int32_t x, int32_t y, uint32_t at) {
			r.button(kShiftX, kShiftY, true, at);
			r.pad(x, y, 64, at + 10);
			r.shell.tick(at + 20);
			r.pad(x, y, 0, at + 25);
			r.button(kShiftX, kShiftY, false, at + 30);
			r.shell.tick(at + 40);
		};
		jump(2, 1, 10);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 60);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 60);
		r.shell.tick(70);
		r.shell.tick(90);
		expect(menu_scene().focused_value()).to_equal(&nodes::source0_transpose);
		to_be_at_least(expect(menu_scene().menu_context().range_index), 0);

		jump(kLpfFreqX, kLpfFreqY, 200);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
		expect(menu_scene().menu_context().range_index).to_equal(-1);

		jump(2, 1, 400);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
	});

	it("lands on the leaf itself with the HorizontalMenus feature off", _ {
		// `getCurrentHorizontalMenusChain` answers nothing with the feature off, so `setup()` opens
		// the item alone.
		select_language();
		deluge::base::notify::dirty().drain();
		// The feature is read when the menu opens (`context_for`), so it is set before the open.
		const bool was_on = runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::HorizontalMenus);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::Off);
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		expect(menu_scene().arm_shortcut_landing(nodes::lpf_freq)).to_equal(menu::node_id(nodes::lpf_freq));
		r.button(kShiftX, kShiftY, true, 10);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 20);
		r.shell.tick(30);
		expect(menu_scene().focused()).to_equal(&nodes::lpf_freq);
		r.pad(kHpfFreqX, kHpfFreqY, 64, 40);
		r.shell.tick(50);
		expect(menu_scene().focused()).to_equal(&nodes::hpf_freq);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus,
		                           was_on ? RuntimeFeatureStateToggle::On : RuntimeFeatureStateToggle::Off);
	});

	it("re-sends no OLED frame when only the page's pad blink steps", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.button(kShiftX, kShiftY, true, 0);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 1);
		r.shell.tick(2);
		r.button(kShiftX, kShiftY, false, 3);
		r.shell.tick(10);
		r.shell.tick(100);
		const size_t blits = r.fake.blits.size();
		const size_t flashes = r.fake.flashes_sent.size();
		for (uint32_t t = 120; t < 1000; t += 10) {
			r.shell.tick(t);
		}
		expect(r.fake.flashes_sent.size()).to_be_greater_than(flashes);
		expect(r.fake.blits.size()).to_equal(blits);
	});

	it("lands the start markers, the waveform and the file selectors on themselves, not on their page", _ {
		// The two early answers of `SoundEditor::maybeGetParentMenu`
		// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`): these go straight to the marker editor or the browser, so
		// `setup()` opens the item rather than a page.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		for (const Node* node : {&nodes::sample0_start, &nodes::sample1_start, &nodes::file0_selector,
		                         &nodes::file1_selector}) {
			expect(menu_scene().arm_shortcut_landing(*node)).to_equal(menu::node_id(*node));
		}
		// The control: a column of a horizontal page lands on that page.
		expect(menu_scene().arm_shortcut_landing(nodes::lpf_freq)).to_equal(menu::node_id(nodes::filters_group));
	});

	it("a MustSelectRange node opens the range picker, which then heads to the node it stood in for", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1);
		deluge::edits::recordRanges(*sound, 0); // recorded, as a gesture records them
		(void)r.open(settings_root);
		r.shell.tick(0);

		// Walk to the range-dependent row (index 5) and press select.
		for (int i = 0; i < 5; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		expect(cursor_of(0)).to_equal(5);

		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		// `enter_child` substitutes the picker for the item, which is legacy's own
		// `multiRangeMenu.menuItemHeadingTo = newItem; newItem = &multiRangeMenu;`
		// (`SoundEditor::setup`). So the *picker* is entered, not the leaf.
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		expect(menu_scene().state().walk.range_picker_pending).to_be_true();
		expect(menu_scene().state().walk.pending_after_range).to_equal(&transpose_leaf);

		// Both ranges are on screen, and the picker has selected one -- `SoundEditor::setCurrentMultiRange`, applied by `after_render` from `MenuWalkState::range_choice`.
		// `MultiRange::beginSession` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`): a `defaultRangeI` of -1
		// is invalid, so the picker opens on `numRanges >> 1` -- range 1 of the two -- and writes that back to
		// `SourceResources::defaultRangeI`, as legacy does.
		expect(cursor_of(1)).to_equal(1);
		expect(static_cast<SoundInstrument*>(r.song.instrument)->sourceResources[0].defaultRangeI).to_equal(1);

		// A select press on the picker chains to the node it stood in for -- `MultiRange::selectButtonPress`
		// returning `menuItemHeadingTo` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`
		// `MultiRange::selectButtonPress`) -- and this time the permission
		// rule answers YES, because a range is now selected (`context.cpp`'s already-selected arm).
		//
		// Landing on the leaf is itself the proof that `select_range` reached the scene's own
		// `MenuContext`: with `ctx.range` still null the permission rule would answer `MustSelectRange`
		// a second time and the picker would be on screen again instead.
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 130);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 130);
		r.shell.tick(140);
		expect(depth_of()).to_equal(2);
		expect(menu_scene().focused()).to_equal(&transpose_leaf);
		expect(menu_scene().state().walk.range_picker_pending).to_be_false();
	});

	it("the range picker still heads to its item after the item opened, so BACK lands on a picker that re-enters it", _ {
		// `multiRangeMenu.menuItemHeadingTo` is only ever written (`SoundEditor::setup`, `HorizontalMenu`): entering
		// the item leaves it set. After BACK, `goUpOneLevel` maps the picker to it and `updatePadLightsFor` blinks its
		// shortcut, and `MultiRange::selectButtonPress` returns it again.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1);
		deluge::edits::recordRanges(*sound, 0);
		(void)r.open(settings_root);
		r.shell.tick(0);
		for (int i = 0; i < 5; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 130);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 130);
		r.shell.tick(140);
		expect(menu_scene().focused()).to_equal(&transpose_leaf);
		expect(menu_scene().state().walk.pending_after_range).to_equal(&transpose_leaf);

		r.button(kBackX, kBackY, true, 150);
		r.shell.tick(160);
		r.button(kBackX, kBackY, false, 170);
		r.shell.tick(180);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		expect(menu_scene().state().walk.pending_after_range).to_equal(&transpose_leaf);

		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 190);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 190);
		r.shell.tick(200);
		expect(depth_of()).to_equal(2);
		expect(menu_scene().focused()).to_equal(&transpose_leaf);
	});

	it("remembers a flick in the source, and a note played under the open picker moves the memory and not the cursor", _ {
		// `selectEncoderAction`'s flick writes `defaultRangeI` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`
		// `MultiRange::selectEncoderAction`); a voice start writes it too
		// (`SourceResources::getRange`), and the open picker's cursor stays where it was.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1);
		sound->sourceResources[0].ranges.insertMultiRange(2);
		sound->sourceResources[0].ranges.getElement(0)->topNote = 40;
		sound->sourceResources[0].ranges.getElement(1)->topNote = 60;
		sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		(void)r.open(settings_root);
		r.shell.tick(0);
		for (int i = 0; i < 5; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		expect(cursor_of(1)).to_equal(1);

		r.turn(1, 120);
		r.shell.tick(125);
		expect(cursor_of(1)).to_equal(2);
		expect(sound->sourceResources[0].defaultRangeI).to_equal(2);

		(void)sound->sourceResources[0].getRange(30); // a voice starting in range 0
		expect(sound->sourceResources[0].defaultRangeI).to_equal(0);
		r.shell.tick(140);
		r.shell.tick(160);
		expect(cursor_of(1)).to_equal(2);
		expect(sound->sourceResources[0].defaultRangeI).to_equal(0);
	});

	it("edits a range edge on a horizontal turn, moves it with the select encoder, and cancels it with BACK", _ {
		// `Range::horizontalEncoderAction`, `MultiRange::selectEncoderAction`'s edge arm, and `SoundEditor::buttonAction`
		// asking the item to cancel the edge before going up.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1);
		sound->sourceResources[0].ranges.insertMultiRange(2);
		sound->sourceResources[0].ranges.getElement(0)->topNote = 40;
		sound->sourceResources[0].ranges.getElement(1)->topNote = 60;
		sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		(void)r.open(settings_root);
		r.shell.tick(0);
		for (int i = 0; i < 5; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		expect(cursor_of(1)).to_equal(1); // range 1, 41..60

		r.edges(1, -2, 120); // one detent of the horizontal encoder (`ui/shell/profiles/deluge.cpp`)
		r.shell.tick(125);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Left));
		expect(menu_scene().state().list[1].hide_cursor).to_be_true();
		{
			// `drawPixelsForOled`'s left-edge highlight: x = kTextSpacingX for six characters, on the range's row
			// (canvas rows 28..36 for the second row on a 48-row panel); the row's blank top line shows it.
			deluge::ui::test::Rig48 rig;
			rig.begin_tick(127);
			menu_scene().render_oled(SurfaceRole::Main, rig.frame);
			expect(rig.lit(5, 28)).to_be_false();
			expect(rig.lit(6, 28)).to_be_true();
			expect(rig.lit(41, 28)).to_be_true();
			expect(rig.lit(42, 28)).to_be_false();
		}
		r.turn(1, 130); // the left edge is range 0's top
		r.shell.tick(135);
		expect(static_cast<int>(sound->sourceResources[0].ranges.getElement(0)->topNote)).to_equal(41);
		expect(cursor_of(1)).to_equal(1);

		r.button(7, 1, true, 140); // BACK: cancels the edge, stays on the picker
		r.button(7, 1, false, 140);
		r.shell.tick(145);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Off));
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);

		r.edges(1, 2, 146); // the right edge: from x = 10 * kTextSpacingX to the panel's edge
		r.shell.tick(147);
		{
			deluge::ui::test::Rig48 rig;
			rig.begin_tick(147);
			menu_scene().render_oled(SurfaceRole::Main, rig.frame);
			expect(rig.lit(59, 28)).to_be_false();
			expect(rig.lit(60, 28)).to_be_true();
			expect(rig.lit(127, 28)).to_be_true();
		}
		r.edges(1, 2, 148); // turned towards the edge already edited: off
		r.shell.tick(149);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Off));
		r.button(8, 0, true, 150); // SHIFT: a horizontal turn then does nothing
		r.edges(1, 2, 155);
		r.shell.tick(160);
		r.button(8, 0, false, 165);
		r.shell.tick(170);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Off));
	});

	it("coming back from the item it chained to begins the picker again: no edge, the range remembered, the window reset", _ {
		// `SoundEditor::goUpOneLevel` ends in `beginScreen`, which runs `MultiRange::beginSession` with the range
		// still selected: the range is written to `defaultRangeI` and `Range::beginSession` turns the edge off.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1);
		sound->sourceResources[0].ranges.insertMultiRange(2);
		sound->sourceResources[0].ranges.getElement(0)->topNote = 40;
		sound->sourceResources[0].ranges.getElement(1)->topNote = 60;
		sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		(void)r.open(settings_root);
		r.shell.tick(0);
		for (int i = 0; i < 5; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		expect(cursor_of(1)).to_equal(1);

		r.edges(1, -2, 120);
		r.shell.tick(125);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Left));
		menu_scene().state_for_spec().list[1].scroll = 1; // a window scrolled down a row, as a flick leaves it
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 130);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 130);
		r.shell.tick(140);
		expect(menu_scene().focused()).to_equal(&transpose_leaf);
		sound->sourceResources[0].defaultRangeI = 0; // a note played meanwhile

		r.button(7, 1, true, 150);
		r.button(7, 1, false, 150);
		r.shell.tick(160);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Off));
		expect(menu_scene().state().list[1].hide_cursor).to_be_false();
		// The window opens afresh, the range on its last row as far as it can be (`ListState::keep_scroll`'s -1).
		expect(static_cast<int>(menu_scene().state().list[1].scroll)).to_equal(-1);
		expect(cursor_of(1)).to_equal(1);
		expect(sound->sourceResources[0].defaultRangeI).to_equal(1);
	});

	it("cancels an edge with BACK on a picker opened at the root, where BACK would otherwise close the menu", _ {
		// A shortcut opens the picker at depth 0 (`SoundEditor::setup` substituting it for the item), and legacy's BACK
		// still cancels the edge first.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		for (int32_t i = 0; i < 3; i++) {
			sound->sourceResources[0].ranges.insertMultiRange(i);
		}
		sound->sourceResources[0].ranges.getElement(0)->topNote = 40;
		sound->sourceResources[0].ranges.getElement(1)->topNote = 60;
		sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		const MenuContext ctx = r.open(settings_root);
		menu_scene().open(nodes::multi_range, ctx);
		r.shell.tick(0);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		r.edges(1, -2, 10);
		r.shell.tick(15);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Left));
		r.button(7, 1, true, 20); // BACK
		r.button(7, 1, false, 20);
		r.shell.tick(25);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Off));
		bool menu_up = false;
		for (const deluge::ui::shell::Scene* scene : r.shell.stack().scenes()) {
			menu_up = menu_up || scene == &menu_scene();
		}
		expect(menu_up).to_be_true();
	});

	it("leaves an edited edge alone when the host's UI mode refuses BACK, and cancels it once the mode allows", _ {
		// The picker reads BACK from its own frame, so only the menu's claim keeps a refused press from reaching it.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		for (int32_t i = 0; i < 3; i++) {
			sound->sourceResources[0].ranges.insertMultiRange(i);
		}
		sound->sourceResources[0].ranges.getElement(0)->topNote = 40;
		sound->sourceResources[0].ranges.getElement(1)->topNote = 60;
		sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		const MenuContext ctx = r.open(settings_root);
		menu_scene().open(nodes::multi_range, ctx);
		r.shell.tick(0);
		r.edges(1, -2, 10);
		r.shell.tick(15);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Left));

		using Gates = menu::MenuScene::HostModeGates;
		const menu::MenuScene::HostModeGateSource saved_gates = menu_scene().host_mode_gates();
		menu_scene().set_host_mode_gates([] { return Gates{.learn = true, .select_and_back = false}; });
		r.button(7, 1, true, 20); // BACK, refused
		r.button(7, 1, false, 20);
		r.shell.tick(25);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Left));

		menu_scene().set_host_mode_gates([] { return Gates{.learn = true, .select_and_back = true}; });
		r.button(7, 1, true, 30);
		r.button(7, 1, false, 30);
		r.shell.tick(35);
		expect(static_cast<int>(menu_scene().state().edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Off));
		menu_scene().set_host_mode_gates(saved_gates);
	});

	it("inserts a range on a Shift turn and deletes one on Shift+SAVE, the cursor following each", _ {
		// `MultiRange::selectEncoderAction`'s Shift arm and `deletePress`, through the host's sound port.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		for (int32_t i = 0; i < 3; i++) {
			sound->sourceResources[0].ranges.insertMultiRange(i);
		}
		sound->sourceResources[0].ranges.getElement(0)->topNote = 40;
		sound->sourceResources[0].ranges.getElement(1)->topNote = 60;
		sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		(void)r.open(settings_root);
		r.shell.tick(0);
		for (int i = 0; i < 5; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(cursor_of(1)).to_equal(1); // 41..60

		r.button(8, 0, true, 120); // SHIFT
		r.turn(1, 125);            // after: the new range takes 51..60, the old one 41..50
		r.shell.tick(130);
		r.button(8, 0, false, 135);
		r.shell.tick(140);
		expect(static_cast<int32_t>(std::ssize(sound->sourceResources[0].ranges))).to_equal(4);
		expect(static_cast<int>(sound->sourceResources[0].ranges.getElement(1)->topNote)).to_equal(50);
		expect(static_cast<int>(sound->sourceResources[0].ranges.getElement(2)->topNote)).to_equal(60);
		expect(cursor_of(1)).to_equal(2);

		(void)deluge::base::notify::dirty().drain(deluge::base::notify::DirtyConsumer::Shell);
		menu_scene().delete_range_press(); // the range below takes the mean of the two tops
		// SAVE is the host's press, between the menu's ticks: the picker asks for a frame of its own.
		expect(deluge::base::notify::dirty().drain(deluge::base::notify::DirtyConsumer::Shell).has(deluge::base::notify::Dirty::Oled))
		    .to_be_true();
		r.shell.tick(150);
		expect(static_cast<int32_t>(std::ssize(sound->sourceResources[0].ranges))).to_equal(3);
		expect(static_cast<int>(sound->sourceResources[0].ranges.getElement(1)->topNote)).to_equal(55);
		expect(cursor_of(1)).to_equal(1);
		expect(static_cast<int>(menu_scene().menu_context().range_index)).to_equal(1);
	});

	it("a range-dependent node on a ZERO-range source opens, because enter_child creates the range", _ {
		// End to end: `checkPermissionToBeginSessionForRangeSpecificParam`'s very
		// first statement is `source->getOrCreateFirstRange()`, so a
		// sample item on a source with no ranges at all opens -- it does not bounce to a picker with
		// nothing in it. `tables_1_spec` drives `menu::ensure_first_range` directly; this drives the
		// caller, `MenuScene::enter_child`, which is where the ordering (create, *then* ask) lives.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		expect(sound->sourceResources[0].ranges.empty()).to_be_true(); // the fixture starts with none
		(void)r.open(settings_root);
		r.shell.tick(0);

		for (int i = 0; i < 5; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		expect(cursor_of(0)).to_equal(5);

		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);

		// The leaf itself is on screen -- no picker in between -- and the range it needs now exists.
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&transpose_leaf);
		expect(menu_scene().state().walk.range_picker_pending).to_be_false();
		expect(static_cast<int>(std::ssize(sound->sourceResources[0].ranges))).to_equal(1);
		// `SourceResources::getOrCreateFirstRange` gives it the top of the keyboard (`source_resources.cpp`).
		expect(static_cast<int>(sound->sourceResources[0].ranges.getElement(0)->topNote)).to_equal(32767);
	});

	it("a range-dependent node reached by SceneId::arg creates the range too, not only a descent", _ {
		// The same debt on the other route in. `MenuScene::enter_child` runs `ensure_first_range`
		// for a *descent*; a deep link does not descend, it re-roots -- `on_enter` resolves
		// `node_by_id(id.arg)` and hands it to `retarget`. Legacy makes no such distinction:
		// `SoundEditor::setup(clip, item, sourceIndex)` runs the named item's own
		// `checkPermissionToBeginSession` (`SoundEditor::setup`'s item arm) whichever way the item was
		// asked for, and for a range-dependent one that is
		// `checkPermissionToBeginSessionForRangeSpecificParam`, whose first statement creates the
		// range.
		//
		// Two callers arrive this way and both were affected: site 8 of
		// `ports/menu_entry.cpp`'s table (`soundEditor.setup(getCurrentInstrumentClip(),
		// &menu_item::file0SelectorMenu, 0)`, `InstrumentClipView`'s file-selector entry) and the
		// shortcut-pad jump, which re-enters through `Action::Kind::Replace` carrying the same
		// `arg`. Without the range, the file selector's browser refuses to
		// open on a fresh synth clip -- `browser::sample_can` wants a non-null `AudioFileHolder`
		// (`sample_can` in `ui/scenes/browser/browser_scene.cpp`) and `ctx.range` would be null -- while
		// main opens it. `tests/ui-scripts/app/a02-menu.txt`'s `file-selector` snapshot is
		// that measurement; this is the same claim at fixture level.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		expect(sound->sourceResources[0].ranges.empty()).to_be_true(); // the fixture starts with none

		// `Rig::open` ends in `shell.init(SceneId{FirstApp, node_id(root)})`, so opening the leaf
		// itself IS the deep link -- the same shape site 8 pushes.
		(void)r.open(transpose_leaf);
		r.shell.tick(0);

		expect(depth_of()).to_equal(0);
		expect(menu_scene().focused()).to_equal(&transpose_leaf);
		expect(static_cast<int>(std::ssize(sound->sourceResources[0].ranges))).to_equal(1);
		expect(static_cast<int>(sound->sourceResources[0].ranges.getElement(0)->topNote)).to_equal(32767);
	});

	it("a deep link onto a MULTI-range source opens the picker, not the item", _ {
		// The other arm of the same gate, and the one that is easy to miss. Legacy's
		// `checkPermissionToBeginSessionForRangeSpecificParam` answers `MUST_SELECT_RANGE` when the
		// source has more than one range and none is remembered (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), and
		// `SoundEditor::setup` then opens `multiRangeMenu` *instead of* the named item
		// -- for a named item exactly as for a navigated one, because `setup` runs
		// the check on `horizontal_menu_child` whichever way it was asked for.
		//
		// Paying only `ensure_first_range` and dropping this would be a partial port of a two-armed
		// gate: latent on a fresh source (0 ranges becomes 1, so `range_count == 1` and the item
		// just opens -- which is why the level-3 A/B cannot see it) and live the moment a user
		// presses LOAD on a multisampled oscillator.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1);
		deluge::edits::recordRanges(*sound, 0); // recorded, as a gesture records them

		(void)r.open(transpose_leaf);
		r.shell.tick(0);

		// The picker is what is on screen, at depth 0 -- `retarget`, not `descend_to`, because a
		// deep link has no path to descend from -- and the item it stood in for is remembered.
		expect(depth_of()).to_equal(0);
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		expect(menu_scene().state().walk.range_picker_pending).to_be_true();
		expect(menu_scene().state().walk.pending_after_range).to_equal(&transpose_leaf);
		// And the two ranges are still the source's own: nothing was allocated on top of them.
		expect(static_cast<int>(std::ssize(sound->sourceResources[0].ranges))).to_equal(2);
	});

	it("a deep link to a node that is NOT range-dependent allocates nothing", _ {
		// The other half of the guard, so the arm above cannot be satisfied by allocating for every deep link. Main
		// runs the range check only for the items whose `checkPermissionToBeginSession` routes into it --
		// `Node::range_specific` -- and an ordinary param takes `MenuItem::checkPermissionToBeginSession`
		// (`origin/main:src/deluge/gui/menu_item/menu_item.cpp`), which never looks at a range at all.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		expect(sound->sourceResources[0].ranges.empty()).to_be_true();

		(void)r.open(toggle_leaf);
		r.shell.tick(0);

		expect(menu_scene().focused()).to_equal(&toggle_leaf);
		expect(sound->sourceResources[0].ranges.empty()).to_be_true();
	});

	it("save_state and restore_state round-trip a depth-3 path", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);

		// root -> FILTERS (row 6) -> LPF (row 0) -> PAN (row 0): three levels down.
		for (int i = 0; i < 6; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		expect(cursor_of(0)).to_equal(6);
		r.enter(100);
		r.shell.tick(110);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 120);
		r.enter(130);
		r.shell.tick(140);
		r.enter(160);
		r.shell.tick(170);
		expect(depth_of()).to_equal(3);
		expect(menu_scene().focused()).to_equal(&deep_leaf);

		deluge::ui::shell::SceneState saved{};
		menu_scene().save_state(saved);

		menu_scene().open(settings_root, spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false, false, false));
		expect(depth_of()).to_equal(0);

		menu_scene().restore_state(saved);
		expect(depth_of()).to_equal(3);
		expect(menu_scene().focused()).to_equal(&deep_leaf);
		// Every level on the way down is seeded with the row it was left on, not row 0.
		expect(cursor_of(0)).to_equal(6);
		expect(cursor_of(1)).to_equal(0);
		expect(cursor_of(2)).to_equal(0);
	});

	it("a leaf's select press opens the menu its select_chain names, instead of ascending", _ {
		// The port of `MenuItem::selectButtonPress` returning a menu (`SoundEditor::buttonAction`'s SELECT
		// arm -> `enterSubmenu`). `chain_source_leaf`'s hook chains only on an odd value, so this drives
		// both answers through the real shell and asserts each.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);

		// Descend to the chaining leaf (row 8, the last child).
		for (int i = 0; i < 8; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		expect(cursor_of(0)).to_equal(8);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&chain_source_leaf);
		expect(depth_of()).to_equal(1);

		// Odd value -> the hook names `chain_target_leaf`, so the press descends rather than
		// ascending.
		g_int = 3;
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 250);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 250);
		r.shell.tick(260);
		expect(menu_scene().focused()).to_equal(&chain_target_leaf);
		expect(depth_of()).to_equal(2);

		// And the chained page chains on again -- two hops, the shape `arp_preset` ->
		// `arp_octave_mode_to_note_mode` -> `arp_note_mode_from_octave_mode` has.
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 280);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 280);
		r.shell.tick(290);
		expect(menu_scene().focused()).to_equal(&chain_target_hop2);
		expect(depth_of()).to_equal(3);

		// `chain_target_hop2` has no chain, so its press ascends -- back to the page that chained
		// to it, not to the root.
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 310);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 310);
		r.shell.tick(320);
		expect(menu_scene().focused()).to_equal(&chain_target_leaf);
		expect(depth_of()).to_equal(2);
	});

	it("a leaf whose select_chain answers null still ascends", _ {
		// The other branch of the same arm, and the one that regresses silently if the chain consult
		// is written as an unconditional descend: an even value means "no menu", i.e. legacy's
		// `return nullptr` = `goUpOneLevel()`.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		for (int i = 0; i < 8; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&chain_source_leaf);

		g_int = 4; // even
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 130);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 130);
		r.shell.tick(140);
		expect(depth_of()).to_equal(0);
		expect(menu_scene().focused()).to_equal(&settings_root);
	});

	it("gives a chain-only page an id, so on_enter can restore one", _ {
		// `assign_node_ids` follows `chain_targets`: without that, `chain_target_leaf` -- which no
		// `children` span names -- would have id 0 and `SceneId::arg` could never address it.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);

		const uint16_t id = menu::node_id(chain_target_leaf);
		expect(id).not_().to_equal(uint16_t(0));
		expect(menu::node_by_id(id)).to_equal(&chain_target_leaf);
		expect(menu::node_id(chain_target_hop2)).not_().to_equal(uint16_t(0));

		expect(menu_scene().on_enter(SceneId{SceneKind::FirstApp, id})).to_be_true();
		expect(menu_scene().focused()).to_equal(&chain_target_leaf);
	});
});

describe menu_scene_editing("scenes::menu::MenuScene leaf editing", $ {
	it("a select-encoder detent on an Int leaf commits through bindings::write", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		g_int = 3;
		r.shell.tick(0);

		// Row 1 is the Int leaf; step onto it and enter it.
		r.turn(1, 10);
		r.shell.tick(20);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 30);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 30);
		r.shell.tick(40);
		expect(menu_scene().focused()).to_equal(&int_leaf);
		expect(menu::bindings::read(int_leaf, ctx)).to_equal(3);

		// `show_int` edits on the select encoder, not the gold knobs
		// (`ui/widgets/oled/values.cpp`'s `select_delta`) -- legacy's `Integer::selectEncoderAction`.
		r.turn(2, 50);
		r.shell.tick(60);
		expect(g_int).to_equal(5);
		expect(menu::bindings::read(int_leaf, ctx)).to_equal(5);
	});

	it("a select press on a Toggle row flips it in place and stays on the list, as Toggle::shouldEnterSubmenu says", _ {
		// `SoundEditor::buttonAction`'s SELECT arm does not enter an item whose `shouldEnterSubmenu()` is false: it
		// calls the item's `selectButtonPress`, and `Toggle`'s flips the value from the list and answers NO_NAVIGATION.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		g_toggle = false;
		r.shell.tick(0);

		for (int i = 0; i < 4; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		expect(cursor_of(0)).to_equal(4);
		r.enter(100);
		r.shell.tick(110);
		expect(depth_of()).to_equal(0);
		expect(cursor_of(0)).to_equal(4);
		expect(menu::bindings::read(toggle_leaf, ctx)).to_equal(1);

		r.enter(130);
		r.shell.tick(140);
		expect(depth_of()).to_equal(0);
		expect(menu::bindings::read(toggle_leaf, ctx)).to_equal(0);
	});

	it("a Toggle opened as the current item goes up on a select press without flipping", _ {
		// `Toggle::selectButtonPress`'s guard: when the toggle is the current item (a shortcut opened it), the press
		// goes up a level and leaves the value alone.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(toggle_leaf);
		g_toggle = false;
		r.shell.tick(0);
		r.enter(100);
		r.shell.tick(110);
		r.shell.tick(120);
		expect(menu::bindings::read(toggle_leaf, ctx)).to_equal(0);
	});

	it("a toggle Selection marked flips_in_list flips on its row; one without it opens its page", _ {
		// `arpeggiator::Mode::shouldEnterSubmenu` is false, so its row flips as a Toggle's does; `delay::PingPong`
		// keeps the default, and its row opens the page.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(flip_list);
		g_flip_enum = 0;
		g_page_enum = 0;
		r.shell.tick(0);
		r.enter(100);
		r.shell.tick(110);
		expect(depth_of()).to_equal(0);
		expect(menu::bindings::read(flip_enum, ctx)).to_equal(1);

		r.turn(1, 130);
		r.shell.tick(135);
		expect(cursor_of(0)).to_equal(1);
		r.enter(150);
		r.shell.tick(160);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&page_enum);
		expect(menu::bindings::read(page_enum, ctx)).to_equal(0);
	});

	it("marks the arpeggiator's mode and kit-arp rows and the randomizer lock flips_in_list, and not ping-pong or "
	   "pitch/speed", _ {
		// The three toggle `Selection`s whose `shouldEnterSubmenu()` is false on main; the two that keep the default
		// open their page.
		expect(nodes::arp_mode.flips_in_list).to_be_true();
		expect(nodes::arp_include_in_kit_arp.flips_in_list).to_be_true();
		expect(nodes::randomizer_lock.flips_in_list).to_be_true();
		expect(nodes::delay_ping_pong.flips_in_list).to_be_false();
		expect(nodes::sample0_pitch_speed.flips_in_list).to_be_false();
	});

	it("a turn on an Enum leaf moves the option and commits it", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		g_enum = 1;
		r.shell.tick(0);

		for (int i = 0; i < 3; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&enum_leaf);

		r.turn(1, 120);
		r.shell.tick(130);
		expect(menu::bindings::read(enum_leaf, ctx)).to_equal(2);
	});

	it("a Decimal leaf edits at its own places and commits", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		g_decimal = 1234;
		r.shell.tick(0);

		for (int i = 0; i < 2; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&decimal_leaf);

		// `show_decimal`'s select-detent amount is 10^edit_pos, and `edit_pos` starts on `Binding::default_edit_pos`
		// (2, `Decimal::getDefaultEditPos` (`origin/main:src/deluge/gui/menu_item/decimal.h`)): one detent is 1.00.
		expect(static_cast<int>(menu_scene().state().decimal_pos)).to_equal(2);
		r.turn(1, 120);
		r.shell.tick(130);
		expect(menu::bindings::read(decimal_leaf, ctx)).to_equal(1334);
	});

	it("a SyncLevel leaf reads OFF at zero and edits through the select encoder, not the gold knobs", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		g_sync = 0;
		r.shell.tick(0);

		// Row 7 (last) is the SyncLevel leaf; step onto it and enter it.
		for (int i = 0; i < 7; i++) {
			r.turn(1, static_cast<uint32_t>(10 + i * 10));
			r.shell.tick(static_cast<uint32_t>(15 + i * 10));
		}
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
		r.shell.tick(110);
		expect(menu_scene().focused()).to_equal(&sync_leaf);
		expect(menu::bindings::read(sync_leaf, ctx)).to_equal(0);

		// `SyncLevel` derives from `Enumeration` (`origin/main:src/deluge/gui/menu_item/sync_level.h`), not `Integer`,
		// so the SELECT ENCODER moves the value -- unlike `int_leaf`/`decimal_leaf` above, which read the gold knobs. A
		// gold-knob turn here must do nothing.
		r.gold(kGoldUpper, 2, 120);
		r.shell.tick(130);
		expect(menu::bindings::read(sync_leaf, ctx)).to_equal(0);

		r.turn(1, 140);
		r.shell.tick(150);
		expect(menu::bindings::read(sync_leaf, ctx)).to_equal(1);

		// Clamped at the top of `kSyncLevelRange`, like `Enumeration::selectEncoderAction`'s non-wrapping clamp
		// (`origin/main:src/deluge/gui/menu_item/enumeration.cpp`) -- a turn well
		// past the top lands on the last option, not wrapped back to 0.
		r.turn(static_cast<int32_t>(NUM_SYNC_VALUES) + 5, 160);
		r.shell.tick(170);
		expect(menu::bindings::read(sync_leaf, ctx)).to_equal(NUM_SYNC_VALUES - 1);
	});

	it("the horizontal page edits the focused column through the select encoder", _ {
		// `HorizontalMenu::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): the
		// select turn edits the focused column and never moves focus. The gold knobs do not touch a horizontal page at
		// all -- they fall through to `services::ModKnobs`.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		r.shell.tick(0);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 10);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 10);
		r.shell.tick(20);
		expect(menu_scene().focused()).to_equal(&lpf_page);

		const int32_t before = menu::bindings::read(lpf_freq, ctx);
		r.turn(-1, 30);
		r.shell.tick(40);
		expect(menu::bindings::read(lpf_freq, ctx)).to_equal(before - 1);
		expect(deluge::base::notify::dirty().has(deluge::base::notify::Dirty::ParamAutomation)).to_be_true();
	});

	it("deletes a param's automation on shift+select, on a leaf and on a horizontal column, and stays put", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Song* const saved_song = currentSong;
		const auto lpf_of = [](const spec::SongFixture& s) {
			return deluge::project::ParamAddress{
			    .owner = deluge::project::OwnerId::instrument(*s.instrument->id()),
			    .space = deluge::project::ParamSpace::ENGINE,
			    .id = deluge::bridge::paramIdOf(deluge::modulation::params::Kind::Patched,
			                                    deluge::modulation::params::LOCAL_LPF_FREQ),
			    .clip_id = s.clip->id()};
		};
		const std::string deleted{deluge::l10n::get(String::STRING_FOR_AUTOMATION_DELETED)};
		{
			Rig r;
			deluge::test::make_current(r.song.song);
			(void)r.open(nodes::lpf_freq);
			r.shell.tick(0);
			const auto lpf = lpf_of(r.song);
			expect(deluge::ports::host_ports().controls_sink->write_param(lpf, 0x20000000, 0, 24, deluge::ui::controls::Resolution::Knob)).to_be_true();
			expect(r.song.song->project.resolveParam(lpf)->nodes().empty()).to_be_false();
			deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
			actionLogger.deleteAllLogs();
			r.button(kShiftX, kShiftY, true, 10);
			r.enter(20);
			r.shell.tick(30);
			r.button(kShiftX, kShiftY, false, 40);
			r.shell.tick(50);
			expect(r.song.song->project.resolveParam(lpf)->nodes().empty()).to_be_true();
			expect(menu_scene().focused()).to_equal(&nodes::lpf_freq);
			expect(depth_of()).to_equal(0);
			expect(r.shell.notices().last_popup_text()).to_equal(deleted);
			Action* action = actionLogger.firstAction[BEFORE];
			expect(action).not_().to_be_null();
			if (action != nullptr) {
				expect(action->nextAction).to_be_null();
			}
			expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
			expect(r.song.song->project.resolveParam(lpf)->nodes().empty()).to_be_false();
			actionLogger.deleteAllLogs();
			deluge::app::take_down_uis();
		}
		{
			Rig r;
			deluge::test::make_current(r.song.song);
			(void)r.open(nodes::lpf);
			r.shell.tick(0);
			r.button(kKitX, kKitY, true, 200); // the KIT button focuses the second column, FREQ
			r.shell.tick(205);
			r.button(kKitX, kKitY, false, 210);
			r.shell.tick(215);
			expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);
			const auto lpf = lpf_of(r.song);
			expect(deluge::ports::host_ports().controls_sink->write_param(lpf, 0x20000000, 0, 24, deluge::ui::controls::Resolution::Knob)).to_be_true();
			r.button(kShiftX, kShiftY, true, 230);
			r.enter(240);
			r.shell.tick(250);
			r.button(kShiftX, kShiftY, false, 260);
			r.shell.tick(270);
			expect(r.song.song->project.resolveParam(lpf)->nodes().empty()).to_be_true();
			expect(menu_scene().focused()).to_equal(&nodes::lpf); // not the source picker FREQ chains to
			expect(r.shell.notices().last_popup_text()).to_equal(deleted);
		}
		{
			Rig r;
			deluge::test::make_current(r.song.song);
			(void)r.open(nodes::lpf_mode);
			r.shell.tick(0);
			r.button(kShiftX, kShiftY, true, 10);
			r.enter(20);
			r.shell.tick(30);
			r.button(kShiftX, kShiftY, false, 40);
			r.shell.tick(50);
			expect(r.shell.notices().last_popup_text()).not_().to_equal(deleted); // not an automation item
		}
		deluge::test::make_current(saved_song);
	});

	it("records a recording lane's menu turn with SHIFT up, and deletes its automation with the app's SHIFT held", _ {
		select_language();
		Song* const saved_song = currentSong;
		Rig r;
		deluge::test::make_current(r.song.song);
		(void)r.open(nodes::lpf_freq);
		r.shell.tick(0);
		const deluge::project::ParamAddress lpf{
		    .owner = deluge::project::OwnerId::instrument(*r.song.instrument->id()),
		    .space = deluge::project::ParamSpace::ENGINE,
		    .id = deluge::bridge::paramIdOf(deluge::modulation::params::Kind::Patched,
		                                    deluge::modulation::params::LOCAL_LPF_FREQ),
		    .clip_id = r.song.clip->id()};
		const auto recording = playbackHandler.recording;
		const auto state = playbackHandler.playbackState;
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		r.song.clip->armedForRecording = true;
		const auto turn = [&](bool shift, uint32_t at_ms) {
			const AppShift held{shift};
			r.turn(-1, at_ms);
			r.shell.tick(at_ms + 10);
			deluge::modulation::applyRecordEvents(*r.song.song); // the render's next block writes the recorded value
			deluge::modulation::commitBeforeJob(*r.song.song);   // and the next job's commit carries it into the model
			const deluge::project::DocAutoParam* lane = r.song.song->project.resolveParam(lpf);
			return lane != nullptr && !lane->nodes().empty() ? Automation::Automated : Automation::None;
		};
		const Automation recorded = turn(false, 20);
		const Automation deleted = turn(true, 40);
		playbackHandler.recording = recording;
		playbackHandler.playbackState = state;
		actionLogger.deleteAllLogs();
		deluge::test::make_current(saved_song);
		expect(recorded).to_equal(Automation::Automated, "after a turn with SHIFT up");
		expect(deleted).to_equal(Automation::None, "after a turn with SHIFT held");
	});

	it("a re-read of a Decimal takes the value again and leaves the cursor where the user put it", _ {
		// `Value::readValueAgain` is `readCurrentValue()` and a render
		// (`origin/main:src/deluge/gui/menu_item/value.h`): `Decimal`'s edit position is untouched.
		select_language();
		Rig r;
		(void)r.open(nodes::master_transpose);
		r.shell.tick(0);
		menu_scene().state_for_spec().decimal_pos = 1;
		menu_scene().state_for_spec().edit_int = 12345;
		menu_scene().read_value_again();
		expect(static_cast<int>(menu_scene().state().decimal_pos)).to_equal(1);
		expect(menu_scene().state().edit_int)
		    .to_equal(menu::bindings::read(nodes::master_transpose, menu_scene().menu_context()));
	});

	it("a re-read of an Enum takes the value again and keeps the list's scroll", _ {
		select_language();
		Rig r;
		(void)r.open(nodes::lpf_mode);
		r.shell.tick(0);
		menu_scene().state_for_spec().enum_list.scroll = 1;
		menu_scene().state_for_spec().enum_index = 99;
		menu_scene().read_value_again();
		expect(static_cast<int>(menu_scene().state().enum_list.scroll)).to_equal(1);
		expect(menu_scene().state().enum_index)
		    .to_equal(menu::bindings::read(nodes::lpf_mode, menu_scene().menu_context()));
	});

	it("a re-read of a Range takes both ends again and keeps the edge being edited", _ {
		// `IntegerRange` has no `readValueAgain` of its own: `editingRangeEdge` survives it.
		select_language();
		Rig r;
		(void)r.open(nodes::default_tempo);
		r.shell.tick(0);
		menu_scene().state_for_spec().edit_edge = deluge::ui::widgets::oled::RangeEdge::Right;
		menu_scene().read_value_again();
		expect(static_cast<int>(menu_scene().state().edit_edge))
		    .to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Right));
		expect(menu_scene().state().edit_int)
		    .to_equal(menu::bindings::read(nodes::default_tempo, menu_scene().menu_context()));
	});

	it("a re-read of a patch-cable strength keeps its cursor, which the page's own read would put back on the "
	   "hundredths", _ {
		// `PatchCableStrength` is a `Decimal`: `Value::readValueAgain` leaves `numberEditPos` alone, while the port's
		// item read (`PatchCableStrengthItem::on_focus`) is `beginSession`'s, which sets `getDefaultEditPos()`.
		select_language();
		Rig r;
		(void)r.open(nodes::vibrato);
		r.shell.tick(0);
		menu_scene().state_for_spec().decimal_pos = 0;
		menu_scene().state_for_spec().edit_int = 12345;
		menu_scene().read_value_again();
		expect(static_cast<int>(menu_scene().state().decimal_pos)).to_equal(0);
		expect(menu_scene().state().edit_int).not_().to_equal(12345); // the strength is read again
	});

	it("a re-read on a horizontal page writes no edit storage: Submenu::readValueAgain only redraws", _ {
		select_language();
		Rig r;
		(void)r.open(nodes::lpf);
		r.shell.tick(0);
		menu_scene().state_for_spec().edit_int = 777;
		(void)deluge::base::notify::dirty().drain();
		menu_scene().read_value_again();
		expect(menu_scene().state().edit_int).to_equal(777);
		expect(deluge::base::notify::dirty().drain().has(deluge::base::notify::Dirty::Oled)).to_be_true();
	});
});

describe menu_scene_claims("scenes::menu::MenuScene input claims", $ {
	it("claims the turn and the select but never the back at the root", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);

		deluge::ui::test::Rig48 rig;
		rig.begin_tick(0);
		rig.input.back_pressed = true;
		menu_scene().render_oled(SurfaceRole::Main, rig.frame);
		expect(rig.ctx.claims.turn).to_be_true();
		expect(rig.ctx.claims.select).to_be_true();
		expect(rig.ctx.claims.back).to_be_false();
		expect(rig.ctx.claims.double_claim).to_be_false();
	});

	it("claims the back once it has somewhere to go up to", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 10);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 10);
		r.shell.tick(20);
		expect(depth_of()).to_equal(1);

		deluge::ui::test::Rig48 rig;
		rig.begin_tick(0);
		menu_scene().render_oled(SurfaceRole::Main, rig.frame);
		expect(rig.ctx.claims.back).to_be_true();
		expect(rig.ctx.claims.double_claim).to_be_false();
	});

	it("renders nothing for a role this board does not have", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);

		deluge::ui::test::Rig48 rig;
		rig.begin_tick(0);
		menu_scene().render_oled(SurfaceRole::Aux, rig.frame);
		expect(rig.pbm()).to_equal(deluge::ui::test::Rig48{}.pbm());
		expect(rig.ctx.claims.any()).to_be_false();
	});

	it("a full shell tick never double-claims an input", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.shell.tick(0);
		r.turn(1, 10);
		r.shell.tick(20);
		r.button(kSelectEncButtonX, kSelectEncButtonY, true, 30);
		r.button(kSelectEncButtonX, kSelectEncButtonY, false, 30);
		r.shell.tick(40);
		// `InputClaims::double_claim` is the shell's own diagnostic for "one input, two frames";
		// both render passes share `Shell::lowering().ctx()`, so this is the whole tick's answer.
		expect(r.double_claimed()).to_be_false();
		expect(cursor_of(0)).to_equal(1);
		expect(depth_of()).to_equal(1); // row 1 is the Int leaf

		// And through every other screen shape the interpreter has, one tick at a time.
		r.button(kBackX, kBackY, true, 60);
		r.shell.tick(70);
		expect(depth_of()).to_equal(0);
		expect(r.double_claimed()).to_be_false();

		r.turn(-1, 80);
		r.shell.tick(90);
		expect(cursor_of(0)).to_equal(0);
		expect(r.double_claimed()).to_be_false();

		r.enter(100); // into the horizontal LPF page
		r.shell.tick(110);
		expect(depth_of()).to_equal(1);
		expect(r.double_claimed()).to_be_false();

		// The gold knob falls through to `services::ModKnobs` on a horizontal page (no menu effect, so `MenuScene`
		// claims nothing for it); the select turn is what edits the focused column
		// (`HorizontalMenu::selectEncoderAction`, `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`), and is
		// the only one of the two `MenuScene` claims here. Landing both in the same tick still cannot double-claim:
		// `kGoldUpper` and `kSelectEncoder` are separate encoder indices, so nothing in this Rig ever asks one input to
		// be claimed twice.
		r.gold(kGoldUpper, 1, 120);
		r.turn(1, 130);
		r.shell.tick(140);
		expect(r.double_claimed()).to_be_false();

		r.button(kBackX, kBackY, false, 150);
		r.button(kBackX, kBackY, true, 160);
		r.shell.tick(170);
		expect(depth_of()).to_equal(0);
		expect(r.double_claimed()).to_be_false();
	});
});

describe menu_scene_node_text("scenes::menu::node_text", $ {
	// `FormattedTitle` (`origin/main:src/deluge/gui/menu_item/formatted_title.h`) with `asterixToInt`
	// (`util/functions.h`): one `*` becomes the single digit, `**` the number in two digits with the text ending there.
	const auto expected = [](String id, std::string_view digits, bool ends) {
		std::string text{deluge::ui::scenes::text_lookup(sid(id))};
		const size_t star = text.find('*');
		if (star == std::string::npos) {
			return text;
		}
		return text.substr(0, star) + std::string{digits} + (ends ? std::string{} : text.substr(star + 1));
	};

	it("fills the placeholder with the node's own number, in its name and its title", _ {
		select_language();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		menu::NodeText scratch;
		expect(std::string{menu::node_text(nodes::sample1_recorder.name, nodes::sample1_recorder, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_RECORD_TO_SAMPLE, "2", false));
		expect(std::string{menu::node_text(nodes::sample0_recorder.title, nodes::sample0_recorder, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_RECORD_TO_SAMPLE, "1", false));
		expect(std::string{menu::node_text(nodes::lfo3_type.title, nodes::lfo3_type, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_LFO_TYPE, "3", false));
		expect(std::string{menu::node_text(nodes::env4.name, nodes::env4, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_ENVELOPE_MENU_TITLE, "4", false));
		expect(std::string{menu::node_text(nodes::modulator1_volume.name, nodes::modulator1_volume, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_FM_MOD_LEVEL_MENU_TITLE, "2", false));
		// A name with no placeholder is the plain lookup.
		expect(std::string{menu::node_text(nodes::lfo3_type.name, nodes::lfo3_type, ctx, scratch)})
		    .to_equal(std::string{deluge::ui::scenes::text_lookup(nodes::lfo3_type.name)});
	});

	it("writes a double placeholder as two digits and ends the text there", _ {
		select_language();
		Rig r;
		const MenuContext ctx = r.open(settings_root);
		menu::NodeText scratch;
		expect(std::string{menu::node_text(nodes::midi_follow_track1.name, nodes::midi_follow_track1, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_FOLLOW_CHANNEL_TRACK, "01", true));
		expect(std::string{menu::node_text(nodes::midi_follow_track16.name, nodes::midi_follow_track16, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_FOLLOW_CHANNEL_TRACK, "16", true));
	});

	it("numbers the CV and gate pages by the output the selector chose", _ {
		select_language();
		Rig r;
		MenuContext ctx = r.open(settings_root);
		ctx.source_index = 1;
		menu::NodeText scratch;
		expect(std::string{menu::node_text(nodes::cv_submenu.title, nodes::cv_submenu, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_CV_OUTPUT_N, "2", false));
		expect(std::string{menu::node_text(nodes::gate_mode.title, nodes::gate_mode, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_GATE_MODE_TITLE, "2", false));
		expect(std::string{menu::node_text(nodes::cv_transpose.title, nodes::cv_transpose, ctx, scratch)})
		    .to_equal(expected(String::STRING_FOR_CV_TRANSPOSE_MENU_TITLE, "2", false));
	});
});

describe menu_scene_grid("scenes::menu::MenuScene grid overlay", $ {
	it("flashes the focused shortcut pad once per cycle on entering the param phase, and paints nothing", _ {
		using deluge::ui::widgets::grid::FlashColour;
		using deluge::ui::widgets::grid::PadFlash;
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		// Jump to `lpfFreqMenu`'s real cell, (8, 7) of `paramShortcutsForSounds`. Through the shell,
		// because the jump is a `Replace` the router applies -- `handle()` alone moves nothing.
		r.button(kShiftX, kShiftY, true, 0);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 1);
		r.shell.tick(2);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);

		// The cycle is anchored at the first render of the newly focused node (legacy's
		// `shortcutBlinkCounter = 0`), so steps are counted from there, not from t = 0.
		const uint32_t anchor = menu_scene().state().blink_anchor_ms;
		const auto render_at = [&](uint32_t offset_ms) {
			deluge::ui::test::GridRig grid;
			grid.begin_tick(anchor + offset_ms);
			menu_scene().render_grid(grid.frame);
			for (int32_t y = 0; y < grid.grid.dims().rows; y++) {
				for (int32_t x = 0; x < grid.grid.dims().cols(); x++) {
					const Color& c = grid.grid.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
					expect(c.r).to_equal(0);
					expect(c.g).to_equal(0);
					expect(c.b).to_equal(0);
				}
			}
			expect(grid.ctx.claims.any()).to_be_false();
			return std::vector<PadFlash>(grid.flashes.flashes().begin(), grid.flashes.flashes().end());
		};

		// Step 1, the param phase: `blinkShortcut` flashes the pad once as it enters it.
		const std::vector<PadFlash> first = render_at(menu::kSourceBlinkMs);
		expect(first.size()).to_equal(size_t(1));
		expect(first.empty()).to_be_false();
		if (!first.empty()) {
			expect(first[0]).to_equal(PadFlash{kLpfFreqX, kLpfFreqY, FlashColour::Default});
		}
		// Still step 1: no second flash.
		expect(render_at(30).empty()).to_be_true();
		// Step 2, the next source phase, has no sources to flash; step 3 flashes the pad again.
		expect(render_at(menu::kBlinkCycleMs).empty()).to_be_true();
		const std::vector<PadFlash> next = render_at(menu::kBlinkCycleMs + menu::kSourceBlinkMs);
		expect(next.size()).to_equal(size_t(1));
		expect(next.empty()).to_be_false();
		if (!next.empty()) {
			expect(next[0]).to_equal(PadFlash{kLpfFreqX, kLpfFreqY, FlashColour::Default});
		}
	});

	it("flashes a second-layer item's pad yellow", _ {
		using deluge::ui::widgets::grid::FlashColour;
		using deluge::ui::widgets::grid::PadFlash;
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.button(kShiftX, kShiftY, true, 0);
		r.pad(kEnv1RelX, kEnv1RelY, 64, 10);
		r.shell.tick(20);
		r.pad(kEnv1RelX, kEnv1RelY, 64, 30);
		r.shell.tick(40);
		expect(menu_scene().focused_value()).to_equal(&nodes::env3_release);

		const auto flash_at_param_phase = [&]() {
			deluge::ui::test::GridRig grid;
			grid.begin_tick(menu_scene().state().blink_anchor_ms + menu::kSourceBlinkMs);
			menu_scene().render_grid(grid.frame);
			const std::span<const PadFlash> got = grid.flashes.flashes();
			return got.size() == 1 ? got[0] : PadFlash{255, 255, FlashColour::Default};
		};
		// `setupShortcutBlink(x, y, 0, 0b00000011 /* yellow */)`
		// (`SoundEditor::setupShortcutBlink` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`).
		expect(flash_at_param_phase()).to_equal(PadFlash{kEnv1RelX, kEnv1RelY, FlashColour::Yellow});

		// The first-layer item on the same pad flashes the default colour.
		r.pad(kLpfFreqX, kLpfFreqY, 64, 50);
		r.shell.tick(60);
		r.pad(kEnv1RelX, kEnv1RelY, 64, 70);
		r.shell.tick(80);
		expect(menu_scene().focused_value()).to_equal(&nodes::env1_release);
		expect(flash_at_param_phase()).to_equal(PadFlash{kEnv1RelX, kEnv1RelY, FlashColour::Default});
	});

	it("flashes no pad for the name editors and the sample-marker editors", _ {
		const spec::ShortcutLayout pinned_v3{deluge::project::ShortcutsVersion::V3}; // the layout the lookups name
		// `SoundEditor::updatePadLightsFor` sets no shortcut blink
		// for these items although the tables hold them; the EDIT NAME page's (11, 5) never flashes.
		for (const Node* node : {&nodes::edit_name, &nodes::sample0_start, &nodes::sample1_start}) {
			select_language();
			deluge::base::notify::dirty().drain();
			Rig r;
			(void)r.open(*node);
			expect(menu_scene().focused()).to_equal(node);
			expect(menu::shortcut_pos(MenuContext::Root::Sound, deluge::project::ShortcutsVersion::V3, *node).valid).to_be_true();
			expect(menu_scene().next_timer().has_value()).to_be_false();

			for (const uint32_t offset : {uint32_t{0}, uint32_t{menu::kSourceBlinkMs}, uint32_t{100},
			                              uint32_t{menu::kBlinkCycleMs + menu::kSourceBlinkMs}}) {
				deluge::ui::test::GridRig grid;
				grid.begin_tick(menu_scene().state().blink_anchor_ms + offset);
				menu_scene().render_grid(grid.frame);
				expect(grid.flashes.flashes().empty()).to_be_true();
				for (int32_t y = 0; y < grid.grid.dims().rows; y++) {
					for (int32_t x = 0; x < grid.grid.dims().cols(); x++) {
						const Color& c = grid.grid.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
						expect(c.r).to_equal(0);
						expect(c.g).to_equal(0);
						expect(c.b).to_equal(0);
					}
				}
			}
		}
	});

	it("re-anchors the cycle when the focused node changes", _ {
		using deluge::ui::widgets::grid::FlashColour;
		using deluge::ui::widgets::grid::PadFlash;
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.button(kShiftX, kShiftY, true, 0);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 1);
		r.shell.tick(2);
		const uint32_t first = menu_scene().state().blink_anchor_ms;

		// Rendering the same node again leaves the cycle where it was ...
		deluge::ui::test::GridRig same;
		same.begin_tick(first + 500);
		menu_scene().render_grid(same.frame);
		expect(menu_scene().state().blink_anchor_ms).to_equal(first);

		// ... but jumping to another pad re-anchors, exactly as `setupShortcutBlink`'s
		// `shortcutBlinkCounter = 0` does. Without that the port would
		// free-run and a freshly focused pad could flash mid-cycle.
		r.pad(kHpfFreqX, kHpfFreqY, 64, 600);
		r.shell.tick(601);
		expect(menu_scene().focused_value()).to_equal(&nodes::hpf_freq);
		const uint32_t second = menu_scene().state().blink_anchor_ms;
		expect(second).not_().to_equal(first);

		// The new cycle starts on its source step: no flash at its own anchor ...
		deluge::ui::test::GridRig fresh;
		fresh.begin_tick(second);
		menu_scene().render_grid(fresh.frame);
		expect(fresh.flashes.flashes().empty()).to_be_true();
		// ... and the new pad flashes as the param step begins, 20 ms on.
		deluge::ui::test::GridRig param;
		param.begin_tick(second + menu::kSourceBlinkMs);
		menu_scene().render_grid(param.frame);
		expect(param.flashes.flashes().size()).to_equal(size_t(1));
		expect(param.flashes.flashes().empty()).to_be_false();
		if (!param.flashes.flashes().empty()) {
			expect(param.flashes.flashes()[0]).to_equal(PadFlash{kHpfFreqX, kHpfFreqY, FlashColour::Default});
		}
	});

	it("arms the grid gate for the next step edge", _ {
		using deluge::ui::widgets::grid::FlashColour;
		using deluge::ui::widgets::grid::PadFlash;
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		// Jump to `lpfFreqMenu` so its shortcut cell (8, 7) is the focused pad.
		r.button(kShiftX, kShiftY, true, 0);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 1);
		r.shell.tick(2);
		r.button(kShiftX, kShiftY, false, 3);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
		const uint32_t anchor = menu_scene().state().blink_anchor_ms;
		const PadFlash pad{kLpfFreqX, kLpfFreqY, FlashColour::Default};
		// The sources patched to the cutoff flash on the source steps; the param pad is this example's subject.
		const auto param_flashes = [&] {
			return static_cast<size_t>(std::ranges::count(r.fake.flashes_sent, pad));
		};

		// Short of the param step: nothing yet.
		r.shell.tick(anchor + menu::kSourceBlinkMs - 1);
		expect(param_flashes()).to_equal(size_t(0));

		// The scene armed the grid gate for the step edge, so this tick renders with no input and
		// the flash goes out exactly on it -- `next_timer()`'s fixed 180 ms alone would land late.
		r.shell.tick(anchor + menu::kSourceBlinkMs);
		expect(param_flashes()).to_equal(size_t(1));

		// The rest of the cycle flashes nothing there; the next cycle's param step flashes again.
		r.shell.tick(anchor + menu::kBlinkCycleMs);
		expect(param_flashes()).to_equal(size_t(1));
		r.shell.tick(anchor + menu::kBlinkCycleMs + menu::kSourceBlinkMs);
		expect(param_flashes()).to_equal(size_t(2));
		// No pad of the shell's grid was ever lit for it.
		expect(r.pad_colour(kLpfFreqX, kLpfFreqY)).to_equal(Color{0, 0, 0});
	});

	it("the source-pad blink cadence never blits the OLED panels", _ {
		// `MenuScene::next_timer()` returns a blink
		// interval while the focused node's shortcut pad blinks -- `lpf_freq`'s does, which is
		// exactly the previous test's fixture -- and that timer is purely a GRID concern
		// (the submenu's OLED content never depends on it). If `timer_repaints()` named no surface, step 8b
		// would arm BOTH kinds of surface from every scene timer; the grid's own
		// `flush` diffs against `last_sent` and blits nothing when a repaint changed no pixel, but
		// the OLED panels have no such diff -- `Shell::flush` blits one unconditionally once it has
		// rendered. So sitting on `lpf_freq` would blit both OLED panels, unconditionally, forever, at
		// 50 Hz -- with no pixel ever changing, which is why no golden or pixel comparison could see
		// it.
		//
		// Two other, unrelated reasons an OLED blit can legitimately happen here, both excluded by
		// construction rather than by luck:
		//   * `show_decimal` (`lpf_freq` is a Decimal leaf) owns its own edit-cursor blink
		//     (`kFlashTime` = 110 ms half-period, `ui/widgets/oled/values.cpp`), armed once from the tick
		//     that first draws it and not again until that half-period elapses -- settled below,
		//     before the measured window opens.
		//   * `MenuScene::render_grid`'s OWN tighter blink arm (`ms_to_next_step`, the previous
		//     test's own subject) shares `FrameInput::gate()` with the OLED widgets -- `OledFrame`
		//     and `GridFrame` both resolve `gate()` to the same `FrameContext::gate`
		//     (`ui/widgets/core/frame_context.h`) -- so it also fires an OLED render at every blink-counter
		//     STEP edge (`kSourceBlinkMs`/`kBlinkCycleMs` apart), independent of `timer_repaints()`
		//     entirely: that hook governs `Shell::tick` step 8b alone, not a scene's own `render_*`
		//     arms. It fires only AT a step edge, not on every tick inside a step, so the window
		//     below stays strictly inside one step (the long 180 ms param step) to avoid crossing it.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		r.button(kShiftX, kShiftY, true, 0);
		r.pad(kLpfFreqX, kLpfFreqY, 64, 1);
		r.shell.tick(2);
		r.button(kShiftX, kShiftY, false, 3);
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);

		// Settle past both confounds: the "entered leaf draws next tick" one-shot repaint, the
		// decimal cursor's own first arm, AND the source -> param step edge at `kSourceBlinkMs` --
		// all landing inside the param step before the measured window opens.
		const uint32_t anchor = menu_scene().state().blink_anchor_ms;
		r.shell.tick(anchor + menu::kSourceBlinkMs + 5);
		const size_t blits_before = r.fake.blits.size();

		// Eight 20 ms ticks, no input at all, entirely inside the param step (`kSourceBlinkMs` = 20
		// to `kBlinkCycleMs` = 200, relative to `anchor`) -- no step edge crossed, so
		// `ms_to_next_step`'s own arm stays quiet throughout and the only remaining candidate is the
		// bug this example guards. (The blink sends one flash as the step begins and nothing inside
		// it, so the grid has nothing to show here either.)
		for (int i = 1; i <= 8; i++) {
			r.shell.tick(anchor + menu::kSourceBlinkMs + 5 + static_cast<uint32_t>(i) * menu::kSourceBlinkMs);
		}

		expect(r.fake.blits.size()).to_equal(blits_before); // zero OLED blits, the whole time
	});

	it("declares button LEDs only, with the back LED blinking", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);

		deluge::ui::widgets::core::LedFrame frame;
		menu_scene().leds(frame);
		bool saw_back_blink = false;
		for (const auto& [id, state] : frame.entries()) {
			if (id == static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Back)) {
				saw_back_blink = state.kind == deluge::ui::widgets::core::LedState::Kind::Shared;
			}
		}
		expect(saw_back_blink).to_be_true();
		expect(frame.indicator_or_null(deluge::ui::widgets::core::IndicatorId::Lower)).to_be_null();
		expect(frame.indicator_or_null(deluge::ui::widgets::core::IndicatorId::Upper)).to_be_null();
	});
});

describe menu_scene_columns("scenes::menu::MenuScene horizontal page", $ {
	/// @brief Open the LPF page and focus column \p column (0 = FREQ .. 3 = MORPH).
	///
	/// Shared by the formatting cases below and by the goldens, so both start from exactly the same state. Main moves
	/// horizontal focus by instrument button, never by turn (`HorizontalMenu::selectEncoderAction`,
	/// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`, edits and never moves focus), and SYNTH/KIT/MIDI/CV
	/// name a page's four columns directly (`select_map`, `HorizontalMenu::buttonAction`) rather than being walked to
	/// one at a time -- so a single press reaches any column, where the old version turned once per column.
	static const auto open_lpf = [](Rig& r, int32_t column, uint32_t base_ms) {
		r.shell.tick(0);
		r.enter(base_ms);
		r.shell.tick(base_ms + 10);

		if (column > 0) {
			// The press lands 200 ms past `base_ms`, clearing the six buttons' shared 140 ms debounce off
			// `MenuState::nav_press_ms`'s zero default (`HorizontalMenu::buttonAction` in
			// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`) -- this is the first of them pressed since
			// `open()` reset it.
			constexpr uint8_t kX[] = {kSynthX, kKitX, kMidiX, kCvX};
			constexpr uint8_t kY[] = {kSynthY, kKitY, kMidiY, kCvY};
			const uint32_t press = base_ms + 200;
			r.button(kX[column], kY[column], true, press);
			r.shell.tick(press + 10);
			r.button(kX[column], kY[column], false, press + 20);
			r.shell.tick(press + 30);
		}

		// One more tick with no input: a render pass draws the screen it was *entered* with (or
		// last focused), and `after_render` moves the path afterwards, so a freshly focused screen
		// is only drawn on the tick after the one that focused it -- which the scene asks for with
		// `RepaintAll`. Column 0 needs no button at all: `descend_to` already resets
		// `columns[depth].focused` to 0.
		r.shell.tick(base_ms + 260);
	};

	it("focuses the first column of the first page", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		open_lpf(r, 0, 10);

		expect(menu_scene().focused()).to_equal(&lpf_page);
		expect(depth_of()).to_equal(1);
		expect(static_cast<int>(menu_scene().state().columns[1].focused)).to_equal(0);
		expect(static_cast<int>(menu_scene().state().columns[1].page)).to_equal(0);
	});

	it("focuses a column directly by its instrument button", _ {
		// `HorizontalMenu::buttonAction`'s `select_map` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`):
		// SYNTH/KIT/MIDI/CV name columns 0-3 of the visible page directly, in one press. The select turn edits the
		// focused column and never moves it (`selectEncoderAction`), so there is no "one column per detent" walk.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		open_lpf(r, 3, 10); // CV -> column 3, MORPH

		expect(static_cast<int>(menu_scene().state().columns[1].focused)).to_equal(3);
		expect(static_cast<int>(menu_scene().state().columns[1].page)).to_equal(0); // four columns, one page
	});

	it("formats a Decimal column with the point always placed", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(settings_root);
		open_lpf(r, 3, 10); // MORPH, two decimal places, CV's column

		// Legacy pads to `places + 1` digits before placing the point
		// (`Decimal::drawPixelsForOled`, `origin/main:src/deluge/gui/menu_item/decimal.cpp`), so a value smaller
		// than one whole unit still reads as `0.xx` rather than losing the point entirely.
		struct Case {
			int32_t value;
			const char* text;
		};
		constexpr Case kCases[] = {{5, "0.05"}, {0, "0.00"}, {-5, "-0.05"}, {1234, "12.34"}};
		uint32_t at = 600;
		deluge::ui::scenes::spec::PopupCapture popups;
		for (const Case& c : kCases) {
			g_morph = c.value;
			popups.clear();
			// A select press on a value column raises no notification -- it follows the
			// column's `select_chain`, or ascends, and stays silent either way (a select press never raises
			// it). The already-focused CV press does instead:
			// `HorizontalMenu::handleItemAction` runs the column's own press (a
			// no-op here -- only `Toggle` overrides `selectButtonPress`) and notifies, without
			// touching the value, which is exactly what this case wants formatted.
			r.button(kCvX, kCvY, true, at);
			r.shell.tick(at + 10);
			expect(depth_of()).to_equal(1);
			// The banner is the last thing shown: its value half is the formatted number.
			expect(popups.events().empty()).to_be_false();
			const deluge::ui::scenes::spec::PopupEvent banner =
			    popups.events().empty() ? deluge::ui::scenes::spec::PopupEvent{} : popups.events().back();
			expect(banner.kind).to_equal(deluge::ui::scenes::spec::PopupEvent::Kind::NOTIFICATION);
			expect(banner.text.substr(banner.text.find('\n') + 1)).to_equal(std::string(c.text));
			r.button(kCvX, kCvY, false, at + 20);
			r.shell.tick(at + 30);
			at += 200; // past the six buttons' shared 140 ms debounce
		}
	});

	it("draws the four-column page the same on both shipped panel geometries", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		g_morph = 1234;
		g_lpf_mode = 1;
		{
			Rig r;
			(void)r.open(settings_root);
			open_lpf(r, 0, 10);
			expect(depth_of()).to_equal(1);
			expect(menu_scene().focused()).to_equal(&lpf_page);
			expect(static_cast<int>(menu_scene().state().columns[1].focused)).to_equal(0);
			expect(static_cast<int>(menu_scene().state().columns[1].page)).to_equal(0);
			expect_golden(self, "ui/menu/menu_lpf_columns_48.pbm", r.fake.pbm(0));
		}
		{
			Rig r64{board_64(), profile_64()};
			(void)r64.open(settings_root);
			open_lpf(r64, 0, 10);
			expect(depth_of()).to_equal(1);
			expect(menu_scene().focused()).to_equal(&lpf_page);
			expect(static_cast<int>(menu_scene().state().columns[1].focused)).to_equal(0);
			expect(static_cast<int>(menu_scene().state().columns[1].page)).to_equal(0);
			expect_golden(self, "ui/menu/menu_lpf_columns_64.pbm", r64.fake.pbm(0));
		}
	});
});

describe menu_scene_goldens("scenes::menu::MenuScene pixels", $ {
	it("draws the settings root the same on both shipped panel geometries", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		{
			Rig r;
			(void)r.open(settings_root);
			r.shell.tick(0);
			expect(depth_of()).to_equal(0);
			expect(cursor_of(0)).to_equal(0);
			expect_golden(self, "ui/menu/menu_settings_root_48.pbm", r.fake.pbm(0));
		}
		{
			Rig r64{board_64(), profile_64()};
			(void)r64.open(settings_root);
			r64.shell.tick(0);
			expect(depth_of()).to_equal(0);
			expect(cursor_of(0)).to_equal(0);
			expect_golden(self, "ui/menu/menu_settings_root_64.pbm", r64.fake.pbm(0));
		}
	});

	it("draws a SyncLevel leaf's note-length string centred, on both shipped panel geometries", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		g_sync = 7; // a real note length, not the zero/OFF arm -- the text this example draws
		{
			Rig r;
			(void)r.open(settings_root);
			r.shell.tick(0);
			for (int i = 0; i < 7; i++) {
				r.turn(1, static_cast<uint32_t>(10 + i * 10));
				r.shell.tick(static_cast<uint32_t>(15 + i * 10));
			}
			r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
			r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
			r.shell.tick(110);
			expect(menu_scene().focused()).to_equal(&sync_leaf);
			// `after_render` moves the path only *after* the render that entered it, so the panel
			// still shows the old (list) screen this same tick -- the entered leaf is only drawn on
			// the next one (`MenuWalk::descend_to`'s `st.path[st.depth] = &child`, `ui/scenes/menu/walk.cpp`;
			// `open_lpf` above needs the identical extra tick for the same reason).
			r.shell.tick(120);
			expect_golden(self, "ui/menu/menu_sync_level_48.pbm", r.fake.pbm(0));
		}
		{
			Rig r64{board_64(), profile_64()};
			(void)r64.open(settings_root);
			r64.shell.tick(0);
			for (int i = 0; i < 7; i++) {
				r64.turn(1, static_cast<uint32_t>(10 + i * 10));
				r64.shell.tick(static_cast<uint32_t>(15 + i * 10));
			}
			r64.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
			r64.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
			r64.shell.tick(110);
			expect(menu_scene().focused()).to_equal(&sync_leaf);
			r64.shell.tick(120);
			expect_golden(self, "ui/menu/menu_sync_level_64.pbm", r64.fake.pbm(0));
		}
	});

	it("draws a SyncLevel leaf's OFF text centred, on both shipped panel geometries -- the zero "
	   "branch the non-zero golden above does not exercise", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		g_sync = 0; // the zero/OFF arm: a different l10n string and a different buffer path entirely
		{
			Rig r;
			(void)r.open(settings_root);
			r.shell.tick(0);
			for (int i = 0; i < 7; i++) {
				r.turn(1, static_cast<uint32_t>(10 + i * 10));
				r.shell.tick(static_cast<uint32_t>(15 + i * 10));
			}
			r.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
			r.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
			r.shell.tick(110);
			expect(menu_scene().focused()).to_equal(&sync_leaf);
			r.shell.tick(120); // same "entered leaf draws next tick" rule as the golden above
			expect_golden(self, "ui/menu/menu_sync_level_off_48.pbm", r.fake.pbm(0));
		}
		{
			Rig r64{board_64(), profile_64()};
			(void)r64.open(settings_root);
			r64.shell.tick(0);
			for (int i = 0; i < 7; i++) {
				r64.turn(1, static_cast<uint32_t>(10 + i * 10));
				r64.shell.tick(static_cast<uint32_t>(15 + i * 10));
			}
			r64.button(kSelectEncButtonX, kSelectEncButtonY, true, 100);
			r64.button(kSelectEncButtonX, kSelectEncButtonY, false, 100);
			r64.shell.tick(110);
			expect(menu_scene().focused()).to_equal(&sync_leaf);
			r64.shell.tick(120);
			expect_golden(self, "ui/menu/menu_sync_level_off_64.pbm", r64.fake.pbm(0));
		}
	});
});
// clang-format on

DELUGE_SPEC(menu_scene_spec, menu_scene_row_icons, menu_scene_composition, menu_scene_navigation, menu_scene_editing,
            menu_scene_claims, menu_scene_grid, menu_scene_columns, menu_scene_goldens, menu_scene_info_and_custom)
