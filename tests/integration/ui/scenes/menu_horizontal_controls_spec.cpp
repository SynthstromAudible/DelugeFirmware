/// @file
/// @brief `MenuScene` horizontal-page controls: the select turn edits the
///        focused column, the instrument buttons focus and page-switch, and a select press on a
///        value column follows its chain or ascends -- all driven through a real `Shell` over
///        `uitest::FakeSurfaceSet`, the same rig `menu_scene_spec.cpp` uses.
///
/// The tree under test is declared here rather than taken from `src/ui/scenes/menu/nodes/`, for the
/// same reason `menu_scene_spec.cpp`'s is: this file's subject is the interpreter, not the data,
/// and the shipped `nodes::lpf` (four value columns, no submenu column, no range-dependent one) is
/// not shaped to exercise every arm this file has to -- `is_submenu`'s no-op, `select_chain`'s
/// both branches, and `Permission::MustSelectRange` reached by a button, all need a column the
/// real table does not have. `nodes::lpf` is still what the level-2 acceptance script
/// (`tests/ui-scripts/shell/menu_submenu_horizontal.txt`) opens; this file's local tree is the
/// toolkit-level counterpart `unit/ui/widgets/columns_spec.cpp` already established the pattern for.

#include "base/notify/dirty_set.h"
#include "gui/l10n/language.h"
#include "gui/ui/menu_view_of.h"
#include "libdeluge/control_surface.h"
#include "modulation/patch/patch_cable.h"
#include "plugin/types/param.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "serialization/value.h"
#include "synth/modulation/cable.h"
#include "synth/modulation/patch_source.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/chains.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/column_hooks.h"
#include "ui/scenes/menu/nodes/detail.h" // with_slots
#include "ui/scenes/menu/nodes/groups.h"
#include "ui/scenes/menu/nodes/nodes.h" // the real `nodes::randomizer`/`randomizer_lock`
#include "ui/scenes/menu/nodes/patch_cables.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_arp.h"
#include "ui/scenes/menu/nodes/sound_compressor.h"
#include "ui/scenes/menu/nodes/sound_env.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_fx.h"
#include "ui/scenes/menu/nodes/sound_lfo.h"
#include "ui/scenes/menu/nodes/sound_master.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/nodes/sound_randomizer.h"
#include "ui/scenes/menu/nodes/sound_sidechain.h"
#include "ui/scenes/menu/nodes/sound_unison.h"
#include "ui/scenes/menu/nodes/sound_voice.h"
#include "ui/scenes/menu/present.h"
#include "ui/scenes/menu/voice_usage.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"

#include "base/notify/notice_queue.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "instruments/classic/words.h"
#include "model/edits/cable_model.h"
#include "model/edits/setting_edit.h"
#include "model/model_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable_set.h"
#include "modulation/sync.h"
#include "plugin/types/arp_rhythm.h"
#include "processing/sound/sound_instrument.h"
#include "processing/sound/source_resources.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/oled/column_drawings.h"
#include "ui/widgets/oled/columns.h"
#include "ui/widgets/oled/meters.h"
#include "ui/widgets/oled/value_steps.h"
#include "util/functions.h"

#include "fakes.h"
#include "support/lane_stacks.h"
#include "support/menu_engine.h"
#include "support/plugin_param.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include "support/mocks/fake_surfaces.h"
#include "unit/ui/widgets/support/frames.h"

#include "support/matchers/address_of.h"
#include "support/record_state.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.oled.icons;
import deluge.ui.gfx.oled.metrics;
import deluge.music.western;
import deluge.dsp.core;
import deluge.base.text.number_format;
import deluge.dsp.fixed.dynamics;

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
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;

namespace {

using deluge::test::matchers::address_of;

namespace menu = deluge::ui::scenes::menu;
namespace nodes = deluge::ui::scenes::menu::nodes;

void select_language() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
	deluge::base::notify::Notice discard;
	while (deluge::base::notify::notices().pop(discard)) {}
}

constexpr uint16_t sid(String s) {
	return static_cast<uint16_t>(s);
}

// ---------------------------------------------------------------------------------------------
// The tree under test: a seven-column, two-page horizontal page.
//
// Page 1 (four one-slot columns, buttons SYNTH/KIT/MIDI/CV in order):
//   0 SYNTH  ENUM_COL    Kind::Enum, no chain      -- turn-edits-value, and the "ascends" half of
//                                                     the select-press test
//   1 KIT    TOGGLE_COL  Kind::Toggle               -- the already-focused-press/notify example,
//                                                     and the select-press flip-and-stay example
//   2 MIDI   SUBMENU_COL Kind::Submenu              -- the turn-does-nothing example, and the
//                                                     no-notification-on-focus example
//   3 CV     CHAIN_COL   Kind::Int, with select_chain -- the "enters the chain target" half
// Page 2 (three one-slot columns, SYNTH/KIT/MIDI again once paged across):
//   4 SYNTH  RANGE_COL   Kind::Int, range_dependent -- the MustSelectRange button-focus example
//   5 KIT    FILLER_COL  Kind::Int, plain           -- pads the page, and a neutral stop between
//                                                     RANGE_COL and SESSION_COL below
//   6 MIDI   SESSION_COL Kind::Int, range_dependent AND allow_session_from_horizontal -- the
//                                                     button-focus/already-focused-press pair

int32_t g_enum_col = 0;
constexpr uint16_t kShortEnumNames[] = {sid(String::STRING_FOR_UP), sid(String::STRING_FOR_RANDOM)};
constexpr uint16_t kEnumColNames[] = {sid(String::STRING_FOR_DISABLED), sid(String::STRING_FOR_ENABLED),
                                      sid(String::STRING_FOR_OFF)};
int32_t get_enum_col(const MenuContext&) {
	return g_enum_col;
}
void set_enum_col(const MenuContext&, int32_t v) {
	g_enum_col = v;
}

bool g_toggle_col = false;
int32_t get_toggle_col(const MenuContext&) {
	return g_toggle_col ? 1 : 0;
}
void set_toggle_col(const MenuContext&, int32_t v) {
	g_toggle_col = v != 0;
}

int32_t g_sub_leaf = 0;
int32_t get_sub_leaf(const MenuContext&) {
	return g_sub_leaf;
}
void set_sub_leaf(const MenuContext&, int32_t v) {
	g_sub_leaf = v;
}
constexpr Node sub_leaf =
    menu::int_item(sid(String::STRING_FOR_PAN), get_sub_leaf, set_sub_leaf, deluge::ui::widgets::oled::Range{0, 50, 1});
constexpr const Node* kSubmenuColChildren[] = {&sub_leaf};
constexpr Node submenu_col = menu::submenu(sid(String::STRING_FOR_FILTERS), kSubmenuColChildren);

int32_t g_chain_col = 0;
int32_t get_chain_col(const MenuContext&) {
	return g_chain_col;
}
void set_chain_col(const MenuContext&, int32_t v) {
	g_chain_col = v;
}
int32_t g_chain_target = 0;
int32_t get_chain_target(const MenuContext&) {
	return g_chain_target;
}
void set_chain_target(const MenuContext&, int32_t v) {
	g_chain_target = v;
}
constexpr Node chain_target = menu::int_item(sid(String::STRING_FOR_TEMPO), get_chain_target, set_chain_target,
                                             deluge::ui::widgets::oled::Range{0, 50, 1});
constexpr const Node* kChainColTargets[] = {&chain_target};
const Node* chain_col_chain(const MenuContext&, const menu::MenuState&) {
	return &chain_target;
}
constexpr Node chain_col =
    menu::with_select_chain(menu::int_item(sid(String::STRING_FOR_RESONANCE), get_chain_col, set_chain_col,
	                                       deluge::ui::widgets::oled::Range{0, 50, 1}),
	                        chain_col_chain, kChainColTargets);

// The range-dependent column: a real `bind.param` so `permission_for`/`ensure_first_range` have a
// source to ask, exactly as `menu_scene_spec.cpp`'s own `transpose_leaf` is built.
constexpr Node range_col = menu::with_range_dependent(menu::param(
    sid(String::STRING_FOR_TRANSPOSE), deluge::ui::scenes::menu::sound_param(deluge::plugin::ParamId{
                                           static_cast<uint32_t>(deluge::modulation::params::LOCAL_LPF_FREQ)})));

int32_t g_filler_col = 0;
int32_t get_filler_col(const MenuContext&) {
	return g_filler_col;
}
void set_filler_col(const MenuContext&, int32_t v) {
	g_filler_col = v;
}
constexpr Node filler_col = menu::int_item(sid(String::STRING_FOR_FEEDBACK), get_filler_col, set_filler_col,
                                           deluge::ui::widgets::oled::Range{0, 50, 1});

// A range-dependent column with `allow_session_from_horizontal` also set -- the port of one of
// `FileSelector`/`osc::AudioRecorder`/`sample::Start`/`sample::End`/`audio_clip::SampleMarkerEditor`
// (`Node::allow_session_from_horizontal`'s own doc). Shares `range_col`'s param on purpose: the two
// columns differ only in this one bit, so a test can hold everything else equal.
constexpr Node session_col = menu::with_allow_session_from_horizontal(menu::with_range_dependent(menu::param(
    sid(String::STRING_FOR_TRANSPOSE), deluge::ui::scenes::menu::sound_param(deluge::plugin::ParamId{
                                           static_cast<uint32_t>(deluge::modulation::params::LOCAL_LPF_FREQ)}))));

constexpr Node enum_col = menu::enumeration(sid(String::STRING_FOR_MODE), kEnumColNames, get_enum_col, set_enum_col);
constexpr Node toggle_col = menu::toggle_item(sid(String::STRING_FOR_MONOPHONIC), get_toggle_col, set_toggle_col);

constexpr const Node* kHorizChildren[] = {&enum_col,  &toggle_col, &submenu_col, &chain_col,
                                          &range_col, &filler_col, &session_col};
constexpr Node horiz_page = menu::submenu(sid(String::STRING_FOR_LPF), kHorizChildren, menu::Layout::Horizontal);
// A page opened from a list, so it sits at depth 1 and a press that goes up shows. Its four columns, buttons
// SYNTH/KIT/MIDI/CV: a plain choice, an Int, a choice whose chain falls back to `Selection` (`voice::PolyphonyType`'s
// shape) and a choice whose chain answers null itself (`osc::Type`'s).
bool g_fallback_chain_open = false;
const Node* fallback_chain(const MenuContext&, const menu::MenuState&) {
	return g_fallback_chain_open ? &chain_target : nullptr;
}
constexpr const Node* kFallbackChainTargets[] = {&chain_target};
constexpr Node fallback_col = menu::with_chain_falls_back_to_selection(menu::with_select_chain(
    menu::enumeration(sid(String::STRING_FOR_POLYPHONY), kEnumColNames, get_enum_col, set_enum_col), fallback_chain,
    kFallbackChainTargets));
constexpr Node null_chain_col =
    menu::with_select_chain(menu::enumeration(sid(String::STRING_FOR_TYPE), kEnumColNames, get_enum_col, set_enum_col),
	                        fallback_chain, kFallbackChainTargets);
constexpr const Node* kStayPageChildren[] = {&enum_col, &filler_col, &fallback_col, &null_chain_col};
constexpr Node stay_page = menu::submenu(sid(String::STRING_FOR_VOICE), kStayPageChildren, menu::Layout::Horizontal);
constexpr const Node* kStayParentChildren[] = {&stay_page};
constexpr Node stay_parent = menu::submenu(sid(String::STRING_FOR_SETTINGS), kStayParentChildren);

/// A FIXED page (`HorizontalMenu::Layout::FIXED`): two columns are never relevant, one on each page.
bool never_relevant(const MenuContext&) {
	return false;
}
constexpr Node fixed_hidden_a =
    menu::int_item(sid(String::STRING_FOR_FEEDBACK), get_filler_col, set_filler_col,
	               deluge::ui::widgets::oled::Range{0, 50, 1}, menu::Hint::None, never_relevant);
constexpr Node fixed_hidden_b =
    menu::int_item(sid(String::STRING_FOR_RESONANCE), get_filler_col, set_filler_col,
	               deluge::ui::widgets::oled::Range{0, 50, 1}, menu::Hint::None, never_relevant);
constexpr const Node* kFixedChildren[] = {&enum_col,   &fixed_hidden_a, &toggle_col,
                                          &filler_col, &fixed_hidden_b, &chain_col};
constexpr Node fixed_page =
    menu::with_fixed_columns(menu::submenu(sid(String::STRING_FOR_VOICE), kFixedChildren, menu::Layout::Horizontal));
constexpr Node dynamic_page = menu::submenu(sid(String::STRING_FOR_VOICE), kFixedChildren, menu::Layout::Horizontal);

/// A group whose middle member lists nothing: it contributes no page (`HorizontalMenuGroup::switchVisiblePage` skips a
/// member with 0 pages).
constexpr const Node* kGroupPageAChildren[] = {&enum_col, &toggle_col};
constexpr Node group_page_a = menu::submenu(sid(String::STRING_FOR_LPF), kGroupPageAChildren, menu::Layout::Horizontal);
constexpr const Node* kGroupEmptyChildren[] = {&fixed_hidden_a, &fixed_hidden_b};
constexpr Node group_page_empty =
    menu::submenu(sid(String::STRING_FOR_HPF), kGroupEmptyChildren, menu::Layout::Horizontal);
constexpr const Node* kGroupPageBChildren[] = {&filler_col};
constexpr Node group_page_b =
    menu::submenu(sid(String::STRING_FOR_FILTER_ROUTE), kGroupPageBChildren, menu::Layout::Horizontal);
/// A column that begins its own session from the horizontal page (`allowToBeginSessionFromHorizontalMenu`).
constexpr Node session_plain_col = menu::with_allow_session_from_horizontal(
    menu::int_item(sid(String::STRING_FOR_RECORD_TO_SAMPLE), get_filler_col, set_filler_col,
	               deluge::ui::widgets::oled::Range{0, 50, 1}));
constexpr const Node* kSessionPageChildren[] = {&enum_col, &session_plain_col};
constexpr Node session_page =
    menu::submenu(sid(String::STRING_FOR_SAMPLE_RECORDER), kSessionPageChildren, menu::Layout::Horizontal);
/// Oscillator 2's own file browser, second on page 1, under a menu whose source is oscillator 1; two columns on page 2.
constexpr const Node* kOtherSourceChildren[] = {
    &enum_col, &menu::nodes::file1_selector, &toggle_col, &filler_col, &chain_col, &session_plain_col};
constexpr Node other_source_page =
    menu::submenu(sid(String::STRING_FOR_OSCILLATOR_2), kOtherSourceChildren, menu::Layout::Horizontal);
/// A range-specific submenu, second on the page: an item whose entry is a level deeper, so whether it was entered
/// past a refused first range shows in the depth. (The recorder is range-specific too, but the port's recorder
/// itself refuses a source with no range, so its entry leaves the depth as it was either way.)
constexpr const Node* kRangeSubmenuChildren[] = {&filler_col};
constexpr Node range_submenu =
    menu::with_range_specific(menu::submenu(sid(String::STRING_FOR_SAMPLE_RECORDER), kRangeSubmenuChildren));
constexpr const Node* kRangeSubmenuPageChildren[] = {&enum_col, &range_submenu};
constexpr Node range_submenu_page =
    menu::submenu(sid(String::STRING_FOR_OSCILLATOR_2), kRangeSubmenuPageChildren, menu::Layout::Horizontal);
constexpr const Node* kSyntheticGroupMembers[] = {&group_page_a, &group_page_empty, &group_page_b};
constexpr Node synthetic_group = menu::group(sid(String::STRING_FOR_FILTERS), kSyntheticGroupMembers);

// A single four-slot value column, for the LED "one wide item" exception.
int32_t g_wide_col = 0;
int32_t get_wide_col(const MenuContext&) {
	return g_wide_col;
}
void set_wide_col(const MenuContext&, int32_t v) {
	g_wide_col = v;
}
constexpr Node wide_col_inner = menu::int_item(sid(String::STRING_FOR_MASTER_LEVEL), get_wide_col, set_wide_col,
                                               deluge::ui::widgets::oled::Range{0, 50, 1});
constexpr Node wide_col = menu::nodes::with_slots(wide_col_inner, 4);
constexpr const Node* kWideChildren[] = {&wide_col};
constexpr Node wide_page = menu::submenu(sid(String::STRING_FOR_MASTER_LEVEL), kWideChildren, menu::Layout::Horizontal);

// A vertical page, for the "all six off" example.
constexpr const Node* kVerticalChildren[] = {&chain_target};
constexpr Node vertical_page = menu::submenu(sid(String::STRING_FOR_SETTINGS), kVerticalChildren);

constexpr const Node* kRoots[] = {&horiz_page,
                                  &wide_page,
                                  &vertical_page,
                                  &fixed_page,
                                  &dynamic_page,
                                  &synthetic_group,
                                  &menu::nodes::filters_group,
                                  &session_page,
                                  &other_source_page,
                                  &range_submenu_page,
                                  &stay_parent};

// ---------------------------------------------------------------------------------------------
// Board fixture -- copied from `menu_scene_spec.cpp`'s `Rig`.

constexpr uint8_t kSelectEncoder = 3;
constexpr uint8_t kTempoEncoder = 2;
constexpr uint8_t kGoldUpper = 4;
constexpr uint8_t kSelectEncButtonX = 4, kSelectEncButtonY = 3;
constexpr uint8_t kBackX = 7, kBackY = 1;
constexpr uint8_t kShiftX = 8, kShiftY = 0;
constexpr uint8_t kSynthX = 5, kSynthY = 0;
constexpr uint8_t kKitX = 5, kKitY = 1;
constexpr uint8_t kMidiX = 5, kMidiY = 2;
constexpr uint8_t kCvX = 5, kCvY = 3;
constexpr uint8_t kCrossScreenX = 6, kCrossScreenY = 2;
constexpr uint8_t kScaleX = 6, kScaleY = 0;

struct Rig {
	spec::SongFixture song = spec::make_synth_song();
	const BoardProfile& profile;
	deluge::ui::shell::SceneRegistry reg = scene_registry();
	uitest::FakeSurfaceSet fake;
	Shell shell{fake, profile, reg, deluge::ui::shell::Services{}, ShellConfig{}};
	bind::test::RecordingSoundWrites refusing_writes; ///< the sound port `open_refusing_ranges` installs

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	~Rig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(SceneKind::Null);
		}
		menu_scene().reset_process_state(); // each example starts with the rows a boot has
	}

	explicit Rig(const BoardProfile& p = deluge_profile()) : profile(p), fake(deluge::ui::shell::kDelugeBoard, p) {}

	MenuContext open(const Node& root) {
		const MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                                     /*kit_global_fx=*/false);
		(void)menu::assign_node_ids(kRoots);
		menu_scene().open(root, ctx);
		shell.init(SceneId{SceneKind::FirstApp, menu::node_id(root)});
		return ctx;
	}
	/// @brief `open`, numbering the application's own tree (`nodes::kAllRoots`) for a real node.
	MenuContext open_real(const Node& root) {
		const MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                                     /*kit_global_fx=*/false);
		(void)menu::assign_node_ids(menu::nodes::kAllRoots);
		menu_scene().open(root, ctx);
		shell.init(SceneId{SceneKind::FirstApp, menu::node_id(root)});
		return ctx;
	}

	void edges(uint8_t index, int16_t count, uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, index, 0, count}, at_ms);
	}
	void turn(int32_t detents, uint32_t at_ms) { edges(kSelectEncoder, static_cast<int16_t>(detents * 2), at_ms); }
	/// @brief A Select turn the host hands over with the time the board decoded it, as `interpretEncoders` does.
	void timed_turn(int32_t detents, uint32_t at_ms, uint64_t time_us) {
		shell.on_encoder_edges(kSelectEncoder, static_cast<int8_t>(detents * 2), at_ms, time_us);
	}
	void gold(uint8_t index, int16_t delta, uint32_t at_ms) { edges(index, delta, at_ms); }
	void button(uint8_t x, uint8_t y, bool on, uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)}, at_ms);
	}
	void enter(uint32_t at_ms) {
		button(kSelectEncButtonX, kSelectEncButtonY, true, at_ms);
		button(kSelectEncButtonX, kSelectEncButtonY, false, at_ms);
	}
	/// @brief The song's synth with square oscillators and no ranges, recorded: a range-specific item asks for its
	///        first range.
	SoundInstrument* without_ranges() {
		auto* sound = static_cast<SoundInstrument*>(song.instrument);
		for (int32_t s = 0; s < kNumSources; s++) {
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				deluge::test::set(sound->writeRecord().state(), "osc" + std::to_string(s + 1) + "/type", "square");
			}
			sound->sourceResources[s].ranges.clear();
		}
		sound->deriveConfig();
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::bridge::recordLoadedSound(*sound, *song.song);
		}
		return sound;
	}
	/// @brief `open` on a context whose sound port refuses every write, as `main`'s `getOrCreateFirstRange` fails
	///        with INSUFFICIENT_RAM.
	/// @param list Open with horizontal menus off.
	void open_refusing_ranges(const Node& root, bool list = false) {
		MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                               /*kit_global_fx=*/false);
		if (list) {
			ctx.horizontal_menus = false;
		}
		refusing_writes.accept = false;
		ctx.ports.sound_writes = &refusing_writes;
		(void)menu::assign_node_ids(kRoots);
		menu_scene().open(root, ctx);
		shell.init(SceneId{SceneKind::FirstApp, menu::node_id(root)});
	}
	/// @brief One clean press-release of instrument button (\p x, \p y), settled by a tick.
	void press(uint8_t x, uint8_t y, uint32_t at_ms) {
		button(x, y, true, at_ms);
		shell.tick(at_ms + 5);
		button(x, y, false, at_ms + 10);
	}
};

int depth_of() {
	return menu_scene().state().depth;
}

using deluge::ui::scenes::spec::PopupCapture;
using PopupKind = deluge::ui::scenes::spec::PopupEvent::Kind;

/// @brief A banner as the user sees it.
struct Banner {
	std::string title;
	std::string value;
};

/// @brief The column notification legacy's `HorizontalMenu::displayNotification` makes is one
///        `display->displayNotification(title, value)` call
///        (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`) -- so the port shows exactly one banner and no
///        console line.
/// @return That banner.
template <typename Self>
Banner expect_one_notification(Self& self, const PopupCapture& popups) {
	expect(popups.count(PopupKind::NOTIFICATION)).to_equal(size_t{1});
	expect(popups.count(PopupKind::CONSOLE)).to_equal(size_t{0});
	const std::string text = popups.last(PopupKind::NOTIFICATION).value_or("");
	const size_t newline = text.find('\n');
	if (newline == std::string::npos) {
		return {.title = text};
	}
	return {.title = text.substr(0, newline), .value = text.substr(newline + 1)};
}

/// @return Whether @p e is a popup, gone by itself or staying, reading l10n string @p id.
bool is_popup_of(const deluge::ui::scenes::spec::PopupEvent& e, String id) {
	return (e.kind == PopupKind::POPUP || e.kind == PopupKind::PERSISTENT) && e.text == deluge::l10n::get(id);
}

/// @brief Whether \p f declared \p b's LED `On` this frame -- `LedFrame` has no query accessor of
///        its own, only `entries()`, so this scans it.
bool led_on(const deluge::ui::widgets::core::LedFrame& f, ButtonId b) {
	const auto id = static_cast<deluge::ui::widgets::core::LedId>(b);
	for (const auto& [entry_id, state] : f.entries()) {
		if (entry_id == id) {
			return state.kind == deluge::ui::widgets::core::LedState::Kind::On;
		}
	}
	return false;
}

} // namespace

// clang-format off
describe menu_horizontal_controls("scenes::menu::MenuScene horizontal-page controls", $ {
	it("a select turn edits the focused column and leaves focus alone", _ {
		// `HorizontalMenu::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		g_enum_col = 0;

		PopupCapture popups;
		r.turn(1, 10);
		r.shell.tick(20);

		expect(g_enum_col).to_equal(1);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0); // still ENUM_COL

		// ...and notifies (main's `HorizontalMenu::selectEncoderAction` -> `HorizontalMenu::displayNotification`,
		// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
		const Banner n = expect_one_notification(self, popups);
		expect(n.title).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_MODE)));
		expect(n.value.empty()).to_be_false();
	});

	it("a fast select turn accelerates the focused column's edit, as HorizontalMenu::calcNextKnobSpeed does", _ {
		// `HorizontalMenu::selectEncoderAction` edits by `offset * calcNextKnobSpeed(offset)`
		// (`kHorizontalMenuAcceleration`), truncated to an int: four +1 turns 10 ms apart on the clock
		// acceleration is timed on multiply by 1.0, 1.5, 2.85 and 4.065, which move the value 1 + 1 + 2 + 4.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		r.press(kCvX, kCvY, 200); // focus CHAIN_COL (column 3)
		g_chain_col = 0;
		for (uint32_t t = 600; t <= 630; t += 10) {
			r.turn(1, t);
			r.shell.set_acceleration_clock_ms(t);
			r.shell.tick(t);
		}
		expect(g_chain_col).to_equal(8);
	});

	it("times the acceleration on its own clock: turns close on the tick's clock but a second apart on it do not accelerate", _ {
		// Legacy times it on the scheduler's clock (`getSystemTime()`), apart from its UI timers' audio-sample clock.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		r.press(kCvX, kCvY, 200); // focus CHAIN_COL (column 3)
		g_chain_col = 0;
		uint32_t acceleration_clock = 10000;
		for (uint32_t t = 600; t <= 630; t += 10) {
			r.turn(1, t);
			r.shell.set_acceleration_clock_ms(acceleration_clock);
			acceleration_clock += 1000;
			r.shell.tick(t);
		}
		expect(g_chain_col).to_equal(4);
	});

	it("accelerates each select turn a tick holds on the time the board decoded it, as main's encoder task hands "
	   "each over",
	   _ {
		// `main`'s encoder task takes each turn as its edges arrive, and `HorizontalMenu::selectEncoderAction` times
		// each on the clock then. Four +1 turns decoded 10 ms apart reach one tick here, long after: each is
		// accelerated on its own time (1.0, 1.5, 2.85, 4.065: 1 + 1 + 2 + 4), not as one turn of four on the tick's.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		r.press(kCvX, kCvY, 200); // focus CHAIN_COL (column 3)
		g_chain_col = 0;
		for (uint64_t ms = 600; ms <= 630; ms += 10) {
			r.timed_turn(1, 600, ms * 1000);
		}
		r.shell.set_acceleration_clock_ms(10000);
		r.shell.tick(640);
		expect(g_chain_col).to_equal(8);
	});

	it("applies a select turn deferred behind an unowned input once, on the next tick", _ {
		// A turn the page owns, a tempo turn it does not (so the rest of the tick waits for the next), and a second
		// turn behind it: the first edits now, the second on the next tick, each once. Turns a second apart do not
		// accelerate, so the two move the value 1 + 1.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		r.press(kCvX, kCvY, 200); // focus CHAIN_COL (column 3)
		g_chain_col = 0;
		r.timed_turn(1, 600, 600'000);
		r.edges(kTempoEncoder, 2, 600);
		r.timed_turn(1, 600, 1'600'000);
		r.shell.set_acceleration_clock_ms(10000);
		r.shell.tick(640);
		r.shell.tick(700);
		expect(g_chain_col).to_equal(2);
	});

	it("an enum column's notification names the option, as Selection::getNotificationValue does", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		g_enum_col = 0;
		PopupCapture popups;
		r.turn(1, 10);
		r.shell.tick(20);
		const Banner n = expect_one_notification(self, popups);
		expect(n.value).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_ENABLED)));
	});

	it("a column whose legacy item shortens draws main's short label and short option", _ {
		// `arpeggiator::NoteMode` overrides `getColumnLabel` and `getOptions(SHORT)` with the short table.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		constexpr Node shortened = menu::with_short_options(menu::with_short_column_label(
		    menu::enumeration(sid(String::STRING_FOR_NOTE_MODE), kShortEnumNames, get_enum_col, set_enum_col)));
		constexpr Node plain =
		    menu::enumeration(sid(String::STRING_FOR_NOTE_MODE), kShortEnumNames, get_enum_col, set_enum_col);
		menu::NodeText label_scratch;
		expect(std::string(menu::column_label(shortened, ctx, label_scratch))).to_equal(std::string("NMOD"));
		expect(std::string(menu::column_label(plain, ctx, label_scratch)))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_NOTE_MODE)));

		std::array<std::string_view, 2> names{};
		std::array<deluge::ui::shell::TextScratch, 2> scratch{};
		expect(menu::bindings::names(shortened, ctx, names, scratch, menu::bindings::NameForm::Short)).to_equal(size_t{2});
		expect(std::string(names[1])).to_equal(std::string("RAND"));
		expect(menu::bindings::names(plain, ctx, names, scratch, menu::bindings::NameForm::Short)).to_equal(size_t{2});
		expect(std::string(names[1])).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_RANDOM)));
	});

	it("the arp preset column draws no label: a big OFF, else the preset's icon", _ {
		// `arpeggiator::PresetMode::showColumnLabel()` is false and its `renderInHorizontalMenu` draws OFF in the
		// title face, else an icon (`origin/main:src/deluge/gui/menu_item/arpeggiator/preset_mode.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::arp_preset, ctx, static_cast<int32_t>(ArpPreset::OFF), slot, col);
		expect(col.show_label).to_equal(false);
		expect(col.render == deluge::ui::widgets::oled::art_column).to_equal(true);
		expect(std::string(slot.art.text)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_OFF)));
		expect(slot.art.face == deluge::ui::widgets::oled::ArtColumn::Face::Title).to_equal(true);

		menu::present_column(menu::nodes::arp_preset, ctx, static_cast<int32_t>(ArpPreset::RANDOM), slot, col);
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::dice);
		menu::present_column(menu::nodes::arp_preset, ctx, static_cast<int32_t>(ArpPreset::DOWN), slot, col);
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::arp_mode_up);
		expect(slot.art.reversed).to_equal(true);
	});

	it("an analog or supersaw oscillator's type column carries main's A or S badge", _ {
		// `osc::Type::renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/osc/type.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		std::string badges;
		for (int32_t v = 0; v < 16; v++) {
			slot = {};
			menu::present_column(menu::nodes::osc0_type, ctx, v, slot, col);
			if (slot.art.badge != 0) {
				badges += slot.art.badge;
			}
		}
		expect(badges).to_contain('A');
		expect(badges).to_contain('S');
		menu::present_column(menu::nodes::osc0_type, ctx, 0, slot, col); // sine
		expect(static_cast<int>(slot.art.badge)).to_equal(0);
	});

	it("the stutter direction column draws main's song text, arrow and ping-pong dots", _ {
		// `stutter::Direction::renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/stutter/direction.h`),
		// use-song offered on a sound.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::stutter_direction, ctx, 0, slot, col);
		expect(std::string(slot.art.text)).to_equal(std::string("song"));
		expect(slot.art.icon).to_be_null();
		menu::present_column(menu::nodes::stutter_direction, ctx, 2, slot, col); // reversed
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::direction);
		expect(slot.art.reversed).to_be_true();
		expect(slot.art.dots).to_be_false();
		menu::present_column(menu::nodes::stutter_direction, ctx, 3, slot, col); // forward ping-pong
		expect(slot.art.reversed).to_be_false();
		expect(slot.art.dots).to_be_true();
		menu::present_column(menu::nodes::stutter_direction, ctx, 4, slot, col); // reversed ping-pong
		expect(slot.art.reversed).to_be_true();
		expect(slot.art.dots).to_be_true();
	});

	it("the play direction column draws main's arrow, mirrored pair and obey-parent text", _ {
		// `sequence::Direction::renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/sequence/direction.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::sequence_direction, ctx, 1, slot, col); // reverse
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::art_column));
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::direction);
		expect(slot.art.reversed).to_be_true();
		menu::present_column(menu::nodes::sequence_direction, ctx, 2, slot, col); // ping-pong
		expect(static_cast<int>(slot.art.twin_dx)).to_equal(2);
		slot = {};
		menu::present_column(menu::nodes::sequence_direction, ctx, 3, slot, col); // obey parent: the option text
		expect(address_of(col.render)).not_().to_equal(address_of(deluge::ui::widgets::oled::art_column));
	});

	it("the rhythm columns space main's pattern, zero as X, the MIDI/CV one a pixel left", _ {
		// `arpeggiator::Rhythm` and `midi_cv::Rhythm::renderInHorizontalMenu`
		// (`origin/main:src/deluge/gui/menu_item/arpeggiator/rhythm.h`,
		// `origin/main:src/deluge/gui/menu_item/arpeggiator/midi_cv/rhythm.h`): value 0 is the pattern's name, centred.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::arp_rhythm, ctx, 5, slot, col);
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::art_column));
		expect(std::string(slot.art.text)).to_equal(std::string(deluge::plugin::kArpRhythms[5].name));
		expect(static_cast<int>(slot.art.char_gap)).to_equal(2);
		expect(slot.art.zero_as_x).to_be_true();
		expect(static_cast<int>(slot.art.dx)).to_equal(2);
		// Neither overrides `getColumnLabel` (the MIDI/CV one's base spells the full name,
		// `ArpNonSoundInteger::getColumnLabel`
		// (`origin/main:src/deluge/gui/menu_item/arpeggiator/midi_cv/arp_integer.h`)): the two slots carry the whole
		// name.
		const std::string rhythm = deluge::l10n::get(String::STRING_FOR_RHYTHM);
		expect(std::string(col.label)).to_equal(rhythm);
		menu::present_column(menu::nodes::arp_rhythm_midi, ctx, 5, slot, col);
		expect(static_cast<int>(slot.art.dx)).to_equal(1);
		expect(std::string(col.label)).to_equal(rhythm);
		menu::present_column(menu::nodes::arp_rhythm, ctx, 0, slot, col);
		expect(std::string(slot.art.text)).to_equal(std::string(deluge::plugin::kArpRhythms[0].name));
		expect(static_cast<int>(slot.art.char_gap)).to_equal(0);
	});

	it("a quantized stutter rate's column and banner read its option label", _ {
		// `stutter::Rate::renderInHorizontalMenu` and `getNotificationValue`
		// (`origin/main:src/deluge/gui/menu_item/stutter/rate.cpp`): the label of the option value nearest, 4ths 8ths
		// 16ths 32nds 64ths at 0 12 25 37 50.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		char buf[32];
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::nodes::set_stutter_direction(ctx, 1); // the sound's own stutter
		menu::nodes::set_stutter_quantize(ctx, 1);
		r.shell.tick(0);
		menu::present_column(menu::nodes::stutter_rate, ctx, 26, slot, col);
		expect(std::string(slot.text.value)).to_equal(std::string("16ths"));
		// 31 is as near 25 as 37: the first option holds, as `getClosestQuantizedOptionIndex`'s strict `<` does.
		expect(std::string(menu::column_notification(menu::nodes::stutter_rate, ctx, 31, std::span<char>{buf, sizeof(buf)})))
		    .to_equal(std::string("16ths"));
		expect(std::string(menu::column_notification(menu::nodes::stutter_rate, ctx, 34, std::span<char>{buf, sizeof(buf)})))
		    .to_equal(std::string("32nds"));
		menu::nodes::set_stutter_quantize(ctx, 0);
		r.shell.tick(10);
		expect(std::string(menu::column_notification(menu::nodes::stutter_rate, ctx, 31, std::span<char>{buf, sizeof(buf)})))
		    .to_equal(std::string("31"));
	});

	it("a quantized stutter rate reads and turns as digits while a stutter is held", _ {
		// `stutter::Rate::usesQuantizedDivisions` (main #5391): once a stutter starts, the rate is a plain 0-50 about
		// the division it latched, so its column and banner show the number and a turn steps it by one.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		char buf[32];
		menu::nodes::set_stutter_direction(ctx, 1); // the sound's own stutter
		menu::nodes::set_stutter_quantize(ctx, 1);
		r.shell.tick(0);
		deluge::ui::scenes::bind::test::FakeControlFacts held;
		held.stuttering = true;
		MenuContext stuttering = ctx;
		stuttering.ports.controls = &held;
		expect(std::string(menu::column_notification(menu::nodes::stutter_rate, stuttering, 31, std::span<char>{buf, sizeof(buf)})))
		    .to_equal(std::string("31"));
		expect(menu::nodes::stutter_rate_turn(stuttering, 25, 1).has_value()).to_equal(false);
		held.stuttering = false;
		expect(std::string(menu::column_notification(menu::nodes::stutter_rate, stuttering, 31, std::span<char>{buf, sizeof(buf)})))
		    .to_equal(std::string("16ths"));
		expect(menu::nodes::stutter_rate_turn(stuttering, 25, 1)).to_equal(std::optional<int32_t>{37});
	});

	it("a quantized stutter rate turns along its five option values, on its page and full-screen", _ {
		// `stutter::Rate::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/stutter/rate.cpp`): the nearest
		// option's index moves by the offset, clamped, and the value becomes that option's 0 12 25 37 50.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		MenuContext ctx = r.open_real(menu::nodes::stutter);
		menu::nodes::set_stutter_direction(ctx, 1); // the sound's own stutter
		menu::nodes::set_stutter_quantize(ctx, 1);
		menu::bindings::write(menu::nodes::stutter_rate, ctx, 25);
		menu_scene().open(menu::nodes::stutter, ctx);
		r.shell.tick(0);
		expect(menu_scene().focused_value()).to_equal(&menu::nodes::stutter_rate);
		r.turn(1, 300);
		r.shell.tick(310);
		r.shell.tick(400);
		expect(menu::bindings::read(menu::nodes::stutter_rate, ctx)).to_equal(37);
		r.turn(5, 1000);
		r.shell.tick(1010);
		r.shell.tick(1100);
		expect(menu::bindings::read(menu::nodes::stutter_rate, ctx)).to_equal(50);

		ctx.horizontal_menus = false;
		menu_scene().open(menu::nodes::stutter, ctx);
		r.shell.tick(2000);
		r.enter(2300);
		r.shell.tick(2310);
		expect(menu_scene().focused()).to_equal(&menu::nodes::stutter_rate);
		r.turn(-1, 2600);
		r.shell.tick(2610);
		r.shell.tick(2700);
		expect(menu::bindings::read(menu::nodes::stutter_rate, ctx)).to_equal(37);
	});

	it("the stutter direction banner is main's short option", _ {
		// `stutter::Direction::getNotificationValue` (`origin/main:src/deluge/gui/menu_item/stutter/direction.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		char buf[32];
		expect(std::string(menu::column_notification(menu::nodes::stutter_direction, ctx, 0, std::span<char>{buf, sizeof(buf)})))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_USE_SONG_SHORT)));
		expect(std::string(menu::column_notification(menu::nodes::stutter_direction, ctx, 3, std::span<char>{buf, sizeof(buf)})))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_FORWARD_PING_PONG)));
	});

	it("portamento, detune, pulse width and delay amount columns draw main's pictures", _ {
		// `voice::Portamento`, `unison::Detune`, `osc::PulseWidth` and `delay::Amount`/`Amount_Unpatched`'s
		// `renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/voice/portamento.h`,
		// `origin/main:src/deluge/gui/menu_item/unison/detune.h`,
		// `origin/main:src/deluge/gui/menu_item/osc/pulse_width.h`,
		// `origin/main:src/deluge/gui/menu_item/delay/amount.h`,
		// `origin/main:src/deluge/gui/menu_item/delay/amount_unpatched.h`), each over its 0..50 value.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		using Shape = deluge::ui::widgets::oled::DrawColumn::Shape;
		const auto drawn = [&](const Node& node, int32_t value) {
			slot = {};
			col = {};
			menu::present_column(node, ctx, value, slot, col);
			return col.render == deluge::ui::widgets::oled::draw_column;
		};
		expect(drawn(menu::nodes::portamento, 20)).to_be_true();
		expect(slot.draw.shape).to_equal(Shape::Glide);
		expect(slot.draw.norm).to_equal(0.4f);
		expect(drawn(menu::nodes::unison_detune, 10)).to_be_true();
		expect(slot.draw.shape).to_equal(Shape::Detune);
		expect(slot.draw.norm).to_equal(0.2f);
		for (const Node* pw : {&menu::nodes::osc0_pulse_width, &menu::nodes::osc1_pulse_width}) {
			expect(drawn(*pw, 31)).to_be_true();
			expect(slot.draw.shape).to_equal(Shape::PulseWidth);
			expect(static_cast<int>(slot.draw.raw)).to_equal(31);
		}
		for (const Node* amount : {&menu::nodes::delay_amount, &menu::nodes::global_delay_amount}) {
			expect(drawn(*amount, 30)).to_be_true();
			expect(slot.draw.shape).to_equal(Shape::DelayAmount);
			expect(static_cast<int>(slot.draw.raw)).to_equal(30);
		}
	});

	it("the filter route and mod FX type columns draw main's full option list under a rule", _ {
		// `FilterRouting` and `mod_fx::Type::renderInHorizontalMenu`
		// (`origin/main:src/deluge/gui/menu_item/filter_route.h`,
		// `origin/main:src/deluge/gui/menu_item/mod_fx/type.h`): `drawHorizontalLine(kScreenTitleSeparatorY, ...)` then
		// `Selection::drawPixelsForOled`'s three-row window.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open_real(menu::nodes::filter_routing_page);
		r.shell.tick(0);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::filter_routing, menu_scene().menu_context(), 0, slot, col);
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::option_list_column));
		menu::present_column(menu::nodes::mod_fx_type, menu_scene().menu_context(), 0, slot, col);
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::option_list_column));

		deluge::ui::test::Rig48 rig48;
		rig48.begin_tick(100);
		menu_scene().render_oled(uitest::SurfaceRole::Main, rig48.frame);
		bool rule = true;
		for (int32_t x = 0; x < 128; x++) {
			rule = rule && rig48.lit(x, 12 + 5);
		}
		expect(rule).to_be_true();
		// The current option's row is highlighted, its left edge inverted (`drawItemsForOled`,
		// `origin/main:src/deluge/gui/menu_item/menu_item.cpp`).
		expect(rig48.lit(1, 14 + 5 + 1)).to_be_true();
	});

	it("the recorder, file selector, loop point and clip end columns draw main's pictures and labels", _ {
		// `osc::AudioRecorder` (`origin/main:src/deluge/gui/menu_item/osc/audio_recorder.h`) overrides
		// `renderInHorizontalMenu` and no label; `FileSelector`, `sample::LoopPoint` and
		// `audio_clip::SampleMarkerEditor` override both `renderInHorizontalMenu` and `getColumnLabel`
		// (`origin/main:src/deluge/gui/menu_item/file_selector.cpp`,
		// `origin/main:src/deluge/gui/menu_item/sample/loop_point.cpp`,
		// `origin/main:src/deluge/gui/menu_item/audio_clip/sample_marker_editor.cpp`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		using Shape = deluge::ui::widgets::oled::DrawColumn::Shape;
		const auto drawn = [&](const Node& node) {
			slot = {};
			col = {};
			menu::present_column(node, ctx, 0, slot, col);
			return col.render == deluge::ui::widgets::oled::draw_column;
		};
		expect(drawn(menu::nodes::sample0_recorder)).to_be_true();
		expect(slot.draw.shape).to_equal(Shape::Recorder);
		expect(static_cast<int>(slot.draw.raw)).to_equal(0);
		expect(drawn(menu::nodes::sample1_recorder)).to_be_true();
		expect(static_cast<int>(slot.draw.raw)).to_equal(1);

		const std::string end3 = std::string(deluge::l10n::get(String::STRING_FOR_END_POINT)).substr(0, 3);
		expect(drawn(menu::nodes::sample0_start)).to_be_true();
		expect(slot.draw.shape).to_equal(Shape::LoopStart);
		expect(std::string(col.label)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_START_POINT_SHORT)));
		expect(drawn(menu::nodes::sample1_end)).to_be_true();
		expect(slot.draw.shape).to_equal(Shape::LoopEnd);
		expect(std::string(col.label)).to_equal(end3);
		expect(drawn(menu::nodes::audio_clip_waveform)).to_be_true();
		expect(slot.draw.shape).to_equal(Shape::ClipEnd);
		expect(std::string(col.label)).to_equal(end3);

		slot = {};
		menu::present_column(menu::nodes::file0_selector, ctx, 0, slot, col);
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::art_column));
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::folder_big);
		expect(static_cast<int>(slot.art.dy)).to_equal(-3);

		// `FileSelector::getLastFolderFromPath` (`origin/main:src/deluge/gui/menu_item/file_selector.cpp`).
		expect(std::string(menu::nodes::last_folder("SAMPLES/DRUMS/kick.wav"))).to_equal(std::string("DRUMS"));
		expect(std::string(menu::nodes::last_folder("kick.wav"))).to_equal(std::string(""));
		expect(std::string(menu::nodes::last_folder("/kick.wav"))).to_equal(std::string(""));
	});

	it("the compressor banners read main's display value and unit", _ {
		// `DecimalWithoutScrolling::getNotificationValue` (`origin/main:src/deluge/gui/menu_item/decimal.cpp`) over
		// each `CompressorValue`'s `getDisplayValue`, places and unit
		// (`origin/main:src/deluge/gui/menu_item/audio_compressor/compressor_values.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		char buf[32];
		const auto banner = [&](const Node& node, int32_t value) {
			return std::string(menu::column_notification(node, ctx, value, std::span<char>{buf, sizeof(buf)}));
		};
		const auto shown = [](float display, int32_t places, const char* unit) {
			std::array<char, 64> digits{};
			return std::string{deluge::base::text::format_fixed(digits, display, places, places)} + unit;
		};
		namespace fx = deluge::dsp::fixed;
		expect(banner(menu::nodes::comp_attack, 64)).to_equal(shown(fx::compressor_attack_ms(deluge::dsp::Q<31>::from_raw(64 << 24)), 2, "MS"));
		expect(banner(menu::nodes::comp_release, 30)).to_equal(shown(fx::compressor_release_ms(deluge::dsp::Q<31>::from_raw(30 << 24)), 1, "MS"));
		expect(banner(menu::nodes::comp_ratio, 10)).to_equal(shown(fx::compressor_ratio(deluge::dsp::Q<31>::from_raw(10 << 24)), 2, " : 1"));
		expect(banner(menu::nodes::comp_hpf, 0)).to_equal(shown(fx::compressor_sidechain_hz(deluge::dsp::Q<31>::from_raw(0)), 2, "HZ"));
		expect(banner(menu::nodes::comp_blend, 128))
		    .to_equal(std::to_string(fx::compressor_blend_percent(deluge::dsp::Q<31>::from_raw(std::numeric_limits<int32_t>::max()))) + " %");
	});

	it("a compressor value's screen is main's display value and unit, edited a step at a time", _ {
		// `DecimalWithoutScrolling::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/decimal.cpp`):
		// `drawDecimal(kTextHugeSpacingX, kTextHugeSizeY, 18)`, no edit cursor.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		MenuContext ctx = r.open_real(menu::nodes::audio_comp);
		ctx.horizontal_menus = false;
		menu_scene().open(menu::nodes::audio_comp, ctx);
		r.shell.tick(0);
		r.turn(3, 300); // threshold, ratio, blend, attack (`kCompChildren`)
		r.shell.tick(310);
		r.enter(5000);
		r.shell.tick(5010);
		expect(menu_scene().focused()).to_equal(&menu::nodes::comp_attack);
		const int32_t before = menu::bindings::read(menu::nodes::comp_attack, ctx);
		r.turn(1, 5300);
		r.shell.tick(5310);
		r.shell.tick(5400);
		const int32_t after = menu::bindings::read(menu::nodes::comp_attack, ctx);
		expect(after).to_equal(before + 1);

		deluge::ui::test::Rig48 rig48;
		rig48.begin_tick(6000);
		menu_scene().render_oled(uitest::SurfaceRole::Main, rig48.frame);
		std::array<char, 64> digits{};
		const std::string text =
		    std::string{deluge::base::text::format_fixed(
		        digits, deluge::dsp::fixed::compressor_attack_ms(deluge::dsp::Q<31>::from_raw(after << 24)), 2, 2)}
		    + "MS";
		deluge::ui::test::Rig48 want;
		want.reference.draw_string_centred(text.c_str(), 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
		bool same = true;
		for (int32_t y = 23; y <= 42; y++) {
			for (int32_t x = 0; x < 128; x++) {
				same = same && rig48.lit(x, y) == want.reference_lit(x, y);
			}
		}
		expect(same).to_be_true();
	});

	it("a sample transpose banner names its range on a multisample, as main's", _ {
		// `sample::Transpose::getNotificationValue` (`origin/main:src/deluge/gui/menu_item/sample/transpose.h`): "
		// (BOTTOM-C3)" and the like.
		select_language();
		Rig r;
		MenuContext ctx = r.open(horiz_page);
		::Sound& sound = *spec::menu_engine(ctx, *r.song.song).sound;
		deluge::edits::settingFor(sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
		(void)sound.getOrCreateFirstRange(0);
		sound.sourceResources[0].ranges.getElement(0)->topNote = 40;
		sound.sourceResources[0].ranges.insertMultiRange(1)->topNote = 60;
		sound.sourceResources[0].ranges.insertMultiRange(2)->topNote = 32767;
		deluge::edits::recordRanges(sound, 0);
		r.shell.tick(0);
		char buf[48];
		const auto banner = [&](int32_t value) {
			return std::string(
			    menu::column_notification(menu::nodes::source0_transpose, ctx, value, std::span<char>{buf, sizeof(buf)}));
		};
		const auto note = [](int32_t code) {
			std::array<char, deluge::music::western::kNoteTextSize> name{};
			return std::string{deluge::music::western::note_text(name, code, deluge::music::western::Spelling::Sharps,
			                                                     {.flat_sign = deluge::ui::gfx::oled::kFlatGlyph})};
		};
		ctx.source_index = 0;
		ctx.range_index = 0;
		expect(banner(150)).to_equal("1.50 (" + std::string(deluge::l10n::get(String::STRING_FOR_BOTTOM)) + "-" + note(40)
		                             + ")");
		ctx.range_index = 1;
		expect(banner(-150)).to_equal("-1.50 (" + note(41) + "-" + note(60) + ")");
		ctx.range_index = 2;
		expect(banner(0)).to_equal("0.00 (" + note(61) + "-top)");
		ctx.range_index = -1;
		expect(banner(0)).to_equal("0.00");
	});

	it("a patch cable strength's banner is its value over 100, two places", _ {
		// `PatchCableStrength::getNotificationValue` (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		char buf[32];
		const auto banner = [&](const Node& node, int32_t value) {
			return std::string(menu::column_notification(node, ctx, value, std::span<char>{buf, sizeof(buf)}));
		};
		expect(banner(menu::nodes::sidechain_volume, 3700)).to_equal(std::string("37.00"));
		expect(banner(menu::nodes::vibrato, -250)).to_equal(std::string("-2.50"));
	});

	it("the voice usage sampler keeps main's live, average and maximum", _ {
		// `cpu::VoiceUsage::sample` and `averageVoiceCount` (`origin/main:src/deluge/gui/menu_item/cpu/voice_usage.h`):
		// a whole-number average.
		menu::VoiceUsageSampler s;
		s.sample(4);
		s.sample(8);
		s.sample(3);
		expect(static_cast<int>(s.live())).to_equal(3);
		expect(static_cast<int>(s.average())).to_equal(5);
		expect(static_cast<int>(s.maximum())).to_equal(8);
		s.reset();
		expect(static_cast<int>(s.samples())).to_equal(0);
		expect(static_cast<int>(s.average())).to_equal(0);
	});

	it("VoiceUsage samples on entry and every 500 ms, and its columns refuse an edit", _ {
		// `VoiceUsage::beginSession` and `timerCallback` (`origin/main:src/deluge/gui/menu_item/cpu/voice_usage.h`),
		// `kRefreshIntervalMs` 500; `VoiceCount::selectEncoderActionIsPermitted` is false.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open_real(menu::nodes::voice_usage);
		r.shell.tick(0);
		expect(static_cast<int>(menu_scene().voice_usage().samples())).to_equal(1);
		expect(menu_scene().next_timer().has_value()).to_be_true();
		expect(menu_scene().timer_repaints().oled).to_be_true();
		for (uint32_t t = 100; t <= 1600; t += 100) {
			r.shell.tick(t);
		}
		expect(static_cast<int>(menu_scene().voice_usage().samples())).to_equal(4);
		expect(menu::bindings::read(menu::nodes::voice_usage_live, ctx))
		    .to_equal(menu_scene().voice_usage().live());
		expect(menu::nodes::voice_usage_live.bind.permitted(ctx)).to_be_false();
		expect(menu::nodes::voice_usage_average.bind.permitted(ctx)).to_be_false();
		expect(menu::nodes::voice_usage_maximum.bind.permitted(ctx)).to_be_false();
		expect(menu::nodes::voice_usage.fixed_columns).to_be_true();
		const auto& kids = menu::nodes::kSettingsRootChildren;
		const auto at = std::ranges::find(kids, &menu::nodes::voice_usage);
		expect(at).not_().to_equal(std::ranges::end(kids));
		if (at != std::ranges::end(kids)) {
			expect(*(at + 1)).to_equal(&menu::nodes::firmware_version);
		}
	});

	it("with HorizontalMenus off a voice usage counter opened as a leaf keeps sampling every 500 ms", _ {
		// `VoiceCount::beginSession` samples without a reset and starts the timer
		// (`origin/main:src/deluge/gui/menu_item/cpu/voice_usage.h`); the timer re-reads the open counter in the
		// VERTICAL style (`VoiceUsage::timerCallback`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		MenuContext ctx = r.open_real(menu::nodes::voice_usage);
		ctx.horizontal_menus = false;
		menu_scene().open(menu::nodes::voice_usage, ctx);
		r.shell.tick(0);
		expect(static_cast<int>(menu_scene().voice_usage().samples())).to_equal(1);
		r.enter(100);
		r.shell.tick(110);
		r.shell.tick(120);
		expect(menu_scene().focused()).to_equal(&menu::nodes::voice_usage_live);
		expect(static_cast<int>(menu_scene().voice_usage().samples())).to_equal(2); // the counter's own, no reset
		expect(menu_scene().next_timer().has_value()).to_be_true();
		expect(menu_scene().timer_repaints().oled).to_be_true();
		for (uint32_t t = 200; t <= 1700; t += 100) {
			r.shell.tick(t);
		}
		expect(static_cast<int>(menu_scene().voice_usage().samples())).to_equal(5);
		expect(menu_scene().state().edit_int).to_equal(menu_scene().voice_usage().live());
	});

	it("the BACK and LEARN blinks start at the open and restart together on a LEARN-blinking item", _ {
		// `blinkLed(IndicatorLED::BACK)` when the editor opens (`SoundEditor::setLedStates`) and `blinkLed(LEARN)` in
		// `SoundEditor::updatePadLightsFor` (from `beginScreen`) for an item that wants it: both reset the shared
		// `ledBlinkState[0]` and its timer, so BACK restarts with LEARN (`blinkLed` in `indicator_leds.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open_real(menu::nodes::midi_commands);
		r.shell.tick(0);
		const auto lit = [&r](ButtonId b) { return r.fake.leds().desired_on[static_cast<size_t>(b)]; };
		// Lit 250 ms from the open, then dark for 110.
		r.shell.tick(240);
		expect(lit(ButtonId::Back)).to_be_true();
		r.shell.tick(260);
		expect(lit(ButtonId::Back)).to_be_false();

		r.enter(1000);
		r.shell.tick(1010); // the press descends after this tick's render, and asks for the next
		r.shell.tick(1020);
		expect(static_cast<int>(menu::node_id(*menu_scene().focused())))
		    .to_equal(static_cast<int>(menu::node_id(menu::nodes::midi_command_play)));
		// Restarted together at 1020: both lit until 1270, where the phase from the open had them lit as well, and
		// both dark after it, where that phase had them lit still.
		r.shell.tick(1260);
		expect(lit(ButtonId::Back)).to_be_true();
		expect(lit(ButtonId::Learn)).to_be_true();
		r.shell.tick(1280);
		expect(lit(ButtonId::Back)).to_be_false();
		expect(lit(ButtonId::Learn)).to_be_false();
	});

	it("master's transpose column reads TRANSPOSE and a whole number below -9.99", _ {
		// `MasterTranspose::getColumnLabel` (`origin/main:src/deluge/gui/menu_item/master_transpose.h`);
		// `Decimal::renderInHorizontalMenu` keeps three characters of a value at or below -10.00
		// (`origin/main:src/deluge/gui/menu_item/decimal.cpp`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::master_transpose, ctx, -1200, slot, col);
		expect(std::string(col.label)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_TRANSPOSE)));
		expect(std::string(slot.text.value)).to_equal(std::string("-12"));
		menu::present_column(menu::nodes::master_transpose, ctx, -950, slot, col);
		expect(std::string(slot.text.value)).to_equal(std::string("-9.50"));
	});

	it("a sync column is labelled with its note length and draws the sync type's icon", _ {
		// `SyncLevel::getColumnLabel` / `renderInHorizontalMenu`
		// (`origin/main:src/deluge/gui/menu_item/sync_level.cpp`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::arp_sync, ctx, 0, slot, col);
		expect(std::string(col.label)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_SYNC)));
		expect(std::string(slot.art.text)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_OFF)));
		expect(slot.art.face == deluge::ui::widgets::oled::ArtColumn::Face::Row).to_equal(true);

		const int32_t sixteenth = static_cast<int32_t>(SYNC_LEVEL_16TH); // an even sync's option is its level
		menu::present_column(menu::nodes::arp_sync, ctx, sixteenth, slot, col);
		// The rig's tick magnitude makes a sixteenth level read as an eighth.
		expect(std::string(col.label)).to_equal(std::string("8th"));
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::sync_type_even);
	});

	it("the voice count column draws infinity at zero", _ {
		// `voice::VoiceCount::renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/voice/polyphony.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::voice_count, ctx, 0, slot, col);
		expect(col.render == deluge::ui::widgets::oled::art_column).to_equal(true);
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::infinity);
		menu::present_column(menu::nodes::voice_count, ctx, 8, slot, col);
		expect(col.render == deluge::ui::widgets::oled::meter_column).to_equal(true);
	});

	it("a column whose legacy item names its own label draws main's short name", _ {
		// `VoiceCount`, `delay::Amount`, `RetriggerPhase` and the compressor's `Attack` override `getColumnLabel`
		// (`origin/main:src/deluge/gui/menu_item/voice/polyphony.h`,
		// `origin/main:src/deluge/gui/menu_item/delay/amount.h`,
		// `origin/main:src/deluge/gui/menu_item/osc/retrigger_phase.h`,
		// `origin/main:src/deluge/gui/menu_item/audio_compressor/compressor_values.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		const auto label_of = [&](const Node& node, int32_t value) {
			menu::present_column(node, ctx, value, slot, col);
			return std::string(col.label);
		};
		expect(label_of(nodes::voice_count, 8)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_MAX_VOICES_SHORT)));
		expect(label_of(nodes::delay_amount, 20)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_AMOUNT_SHORT)));
		expect(label_of(nodes::osc0_phase, 0)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_RETRIGGER_PHASE_SHORT)));
		expect(label_of(nodes::comp_attack, 0)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_ATTACK_SHORT)));
	});

	it("the columns main draws without a label draw none", _ {
		// `showColumnLabel()` is false on `osc::Type` (`origin/main:src/deluge/gui/menu_item/osc/type.h`), `lfo::Type`
		// (`origin/main:src/deluge/gui/menu_item/lfo/type.h`), `mod_fx::Type`
		// (`origin/main:src/deluge/gui/menu_item/mod_fx/type.h`), `FilterRouting`
		// (`origin/main:src/deluge/gui/menu_item/filter_route.h`), `unison::Count`
		// (`origin/main:src/deluge/gui/menu_item/unison/count.h`) and `osc::AudioRecorder`
		// (`origin/main:src/deluge/gui/menu_item/osc/audio_recorder.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		for (const Node* node : {&nodes::osc0_type, &nodes::lfo1_type, &nodes::mod_fx_type, &nodes::filter_routing,
		                         &nodes::unison_count, &nodes::sample0_recorder}) {
			col = deluge::ui::widgets::oled::Column{};
			menu::present_column(*node, ctx, 0, slot, col);
			expect(col.show_label).to_equal(false);
		}
	});

	it("an LFO's shape column draws the shape's icon, and a sample's reverse column the direction arrow", _ {
		// `lfo::Type::renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/lfo/type.h`);
		// `sample::Reverse::renderInHorizontalMenu` and `getColumnLabel`
		// (`origin/main:src/deluge/gui/menu_item/sample/reverse.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(nodes::lfo1_type, ctx, static_cast<int32_t>(deluge::instruments::classic::LFOType::Saw), slot, col);
		expect(col.render == deluge::ui::widgets::oled::art_column).to_equal(true);
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::saw);
		expect(static_cast<int>(slot.art.dy)).to_equal(2);

		menu::present_column(nodes::sample0_reverse, ctx, 1, slot, col);
		expect(std::string(col.label)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_PLAY)));
		expect(col.render == deluge::ui::widgets::oled::art_column).to_equal(true);
		expect(slot.art.icon).to_equal(&deluge::ui::gfx::oled::icons::direction);
		expect(slot.art.reversed).to_equal(true);
	});

	it("a retrigger-phase column draws a slider, and OFF while free-running", _ {
		// `RetriggerPhase::getRenderingStyle()` is SLIDER, which `Decimal::renderInHorizontalMenu` hands to
		// `Number::renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/decimal.cpp`); below zero it draws
		// OFF (`RetriggerPhase::renderInHorizontalMenu` in
		// `origin/main:src/deluge/gui/menu_item/osc/retrigger_phase.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(nodes::osc0_phase, ctx, 90, slot, col);
		expect(col.render == deluge::ui::widgets::oled::meter_column).to_equal(true);
		expect(slot.meter.hint == deluge::ui::widgets::oled::Hint::Slider).to_equal(true);
		menu::present_column(nodes::osc0_phase, ctx, -1, slot, col);
		expect(col.render == deluge::ui::widgets::oled::text_column).to_equal(true);
		expect(std::string(slot.text.value)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_OFF)));
	});

	it("a column's notification spells main's getNotificationValue", _ {
		// `SyncLevel::getShortOption` (`origin/main:src/deluge/gui/menu_item/sync_level.cpp`), `Toggle` (none),
		// `Number`'s PERCENT doubling (`origin/main:src/deluge/gui/menu_item/number.cpp`), `VoiceCount`'s OFF
		// (`origin/main:src/deluge/gui/menu_item/voice/polyphony.h`), `RetriggerPhase`'s OFF
		// (`RetriggerPhase::getNotificationValue` in `origin/main:src/deluge/gui/menu_item/osc/retrigger_phase.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		char buf[32];
		const auto banner = [&](const Node& node, int32_t value) {
			return std::string(menu::column_notification(node, ctx, value, std::span<char>{buf, sizeof(buf)}));
		};
		const std::string off = deluge::l10n::get(String::STRING_FOR_OFF);
		expect(banner(nodes::arp_sync, 0)).to_equal(off);
		const int32_t sixteenth = static_cast<int32_t>(SYNC_LEVEL_16TH);
		expect(banner(nodes::arp_sync, sixteenth)).to_equal(std::string("8th-notes"));
		expect(banner(nodes::osc_sync, 1)).to_equal(std::string());
		expect(banner(nodes::note_probability, 10)).to_equal(std::string("20"));
		expect(banner(nodes::voice_count, 0)).to_equal(off);
		expect(banner(nodes::voice_count, 5)).to_equal(std::string("5"));
		expect(banner(nodes::osc0_phase, -1)).to_equal(off);
	});

	it("a setting's column reads main's own short option", _ {
		// `FilterModeSelection::getOptions(SHORT)` (`origin/main:src/deluge/gui/menu_item/filter/mode.h`) and the other
		// `getOptions(SHORT)` overrides: the setting's `short_choices`.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		std::array<std::string_view, 8> names{};
		std::array<deluge::ui::shell::TextScratch, 8> scratch{};
		const auto short_name = [&](const Node& node, size_t index) {
			const size_t n = menu::bindings::names(node, ctx, names, scratch, menu::bindings::NameForm::Short);
			return index < n ? std::string(names[index]) : std::string("<none>");
		};
		expect(short_name(menu::nodes::hpf_mode, 2)).to_equal(std::string("12dB"));
		expect(short_name(menu::nodes::lpf_mode, 1)).to_equal(std::string("24dB"));
		expect(short_name(menu::nodes::delay_type, 2))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_ANALOG_SHORT)));
		expect(short_name(menu::nodes::voice_priority, 1))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_MEDIUM_SHORT)));
	});

	it("the filters group pages LPF, HPF and FILTER ROUTE as 1/3, 2/3, 3/3", _ {
		// `filtersMenuGroup` (`origin/main:src/deluge/gui/ui/menus.cpp`); `HorizontalMenuGroup::getTitle` is the
		// current member's (`origin/main:src/deluge/gui/menu_item/horizontal_menu_group.cpp`), and CROSS_SCREEN/SCALE
		// page across members, wrapping.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(menu::nodes::filters_group);
		r.shell.tick(0);
		menu::NodeText scratch;
		const auto title = [&] { return std::string(menu_scene().page_title(scratch)); };
		expect(title()).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_LPF)));
		expect(static_cast<int>(menu_scene().horizontal_paging().total_pages)).to_equal(3);
		expect(static_cast<int>(menu_scene().horizontal_paging().page)).to_equal(0);
		r.press(kCrossScreenX, kCrossScreenY, 300);
		r.shell.tick(400);
		expect(title()).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_HPF)));
		expect(static_cast<int>(menu_scene().horizontal_paging().page)).to_equal(1);
		r.press(kCrossScreenX, kCrossScreenY, 600);
		r.shell.tick(700);
		expect(title()).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_FILTER_ROUTE)));
		r.press(kCrossScreenX, kCrossScreenY, 900);
		r.shell.tick(1000);
		expect(title()).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_LPF)));
		r.press(kScaleX, kScaleY, 1200);
		r.shell.tick(1300);
		expect(title()).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_FILTER_ROUTE)));
	});

	it("SCALE and CROSS_SCREEN light on a one-page member of a group", _ {
		// `HorizontalMenu::renderOLED` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): lit iff
		// `totalPages > 1`, the group's total on a group.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(menu::nodes::filters_group);
		r.shell.tick(0);
		deluge::ui::widgets::core::LedFrame f;
		menu_scene().leds(f);
		expect(led_on(f, ButtonId::Scale)).to_be_true();
		expect(led_on(f, ButtonId::CrossScreen)).to_be_true();
	});

	it("a group member with no relevant columns contributes no page", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(synthetic_group);
		r.shell.tick(0);
		expect(static_cast<int>(menu_scene().horizontal_paging().total_pages)).to_equal(2);
		r.press(kCrossScreenX, kCrossScreenY, 300);
		r.shell.tick(400);
		menu::NodeText scratch;
		expect(std::string(menu_scene().page_title(scratch)))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_FILTER_ROUTE)));
	});

	it("reopening a group lands on the member and column last focused", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		menu_scene().reset_process_state();
		Rig r;
		const MenuContext ctx = r.open(menu::nodes::filters_group);
		r.shell.tick(0);
		r.press(kCrossScreenX, kCrossScreenY, 300);
		r.shell.tick(400);
		const int8_t focused = menu_scene().state().columns[0].focused;
		r.button(kBackX, kBackY, true, 500);
		r.shell.tick(510);
		(void)r.open(menu::nodes::filters_group);
		r.shell.tick(600);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(static_cast<int>(focused));
		menu::NodeText scratch;
		expect(std::string(menu_scene().page_title(scratch))).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_HPF)));
		(void)ctx;
	});

	it("a select on a column that begins its own session enters it", _ {
		// `Submenu::selectButtonPress` returns the focused item when it `allowToBeginSessionFromHorizontalMenu()`
		// (`origin/main:src/deluge/gui/menu_item/submenu.cpp`), and the select arm
		// enters it (`SoundEditor::buttonAction` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`): the recorder,
		// the file selectors, the cable strengths.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(session_page);
		r.shell.tick(0);
		r.press(kKitX, kKitY, 300);
		r.shell.tick(400);
		r.enter(500);
		r.shell.tick(600);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);
		expect(static_cast<int>(menu_scene().state().depth)).to_equal(1);
		// The menu entered the column in place: no scene above it takes input (the focus's banner takes none).
		expect(&r.shell.stack().input_top()).to_equal(static_cast<deluge::ui::shell::Scene*>(&menu_scene()));
		expect(menu_scene().focused()).to_equal(&session_plain_col);
	});

	it("the VIBRATO column spells its strength in the column face; DUCK draws the ducking meter over +/-50.00", _ {
		// `Decimal::renderInHorizontalMenu` (`origin/main:src/deluge/gui/menu_item/decimal.cpp`, rendering style
		// NUMBER): the value over 100, three characters at or below -10.00. `sidechain::VolumeShortcut` renders
		// SIDECHAIN_DUCKING (`origin/main:src/deluge/gui/menu_item/sidechain/volume.h`), normalised by 5000 because its
		// maximum is over 50 (`origin/main:src/deluge/gui/menu_item/number.cpp`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open_real(menu::nodes::sound_master);
		menu::ColumnSlot slot{};
		deluge::ui::widgets::oled::Column col{};
		menu::present_column(menu::nodes::vibrato, ctx, 0, slot, col);
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::text_column));
		expect(std::string(slot.text.value)).to_equal(std::string("0.00"));
		menu::present_column(menu::nodes::vibrato, ctx, -50, slot, col);
		expect(std::string(slot.text.value)).to_equal(std::string("-0.50"));
		menu::present_column(menu::nodes::vibrato, ctx, -1050, slot, col);
		expect(std::string(slot.text.value)).to_equal(std::string("-10"));
		menu::ColumnSlot duck{};
		menu::present_column(menu::nodes::sidechain_volume, ctx, 2500, duck, col);
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::meter_column));
		expect(duck.meter.hint).to_equal(deluge::ui::widgets::oled::Hint::Ducking);
		expect(duck.meter.raw).to_equal(2500);
		expect(duck.meter.raw_max).to_equal(5000);
	});

	it("a select on the MASTER page's VIBRATO column opens its strength page, whose select opens MODULATE DEPTH", _ {
		// `Submenu::selectButtonPress` returns a column that `allowToBeginSessionFromHorizontalMenu()`
		// (`origin/main:src/deluge/gui/menu_item/submenu.cpp`), which `PatchCableStrength` answers true
		// (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.h`); only the page's own select goes on to the
		// range picker (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open_real(menu::nodes::sound_master);
		r.shell.tick(0);
		menu_scene().state_for_spec().columns[0].focused = 4; // SYNTH MODE, VOLUME, PAN, TRANSPOSE (column 3), VIBRATO
		r.shell.tick(100);
		r.enter(500);
		r.shell.tick(600);
		expect(menu_scene().focused()).to_equal(&menu::nodes::vibrato);
		expect(depth_of()).to_equal(1);
		expect(static_cast<int>(menu_scene().state().walk.patch_source))
		    .to_equal(static_cast<int>(PatchSource::LfoGlobal1));
		r.enter(700);
		r.shell.tick(800);
		expect(menu_scene().focused()).to_equal(&menu::nodes::source_selection_range);
	});

	it("a select on the SIDECHAIN page's DUCK column opens its strength page", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open_real(menu::nodes::sidechain);
		r.shell.tick(0);
		menu_scene().state_for_spec().columns[0].focused = 0; // DUCK
		r.shell.tick(100);
		r.enter(500);
		r.shell.tick(600);
		expect(menu_scene().focused()).to_equal(&menu::nodes::sidechain_volume);
		expect(depth_of()).to_equal(1);
		expect(static_cast<int>(menu_scene().state().walk.patch_source))
		    .to_equal(static_cast<int>(PatchSource::Sidechain));
	});

	it("a select turn on the VIBRATO column moves its cable 1.00 a detent, and 0.01 with SHIFT held", _ {
		// `PatchCableStrength::readCurrentValue` (`origin/main:src/deluge/gui/menu_item/patch_cable_strength.cpp`) is
		// what the column shows, and `Decimal::getNumberEditSize` on a horizontal page
		// (`origin/main:src/deluge/gui/menu_item/decimal.cpp`) the step.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open_real(menu::nodes::sound_master);
		r.shell.tick(0);
		menu_scene().state_for_spec().columns[0].focused = 4; // VIBRATO
		r.shell.tick(100);
		const int32_t before = menu::bindings::read(menu::nodes::vibrato, ctx);
		r.turn(1, 1000);
		r.shell.tick(1010);
		r.shell.tick(1020);
		expect(menu::bindings::read(menu::nodes::vibrato, ctx)).to_equal(before + 100);
		r.button(kShiftX, kShiftY, true, 3000);
		r.turn(1, 3100);
		r.shell.tick(3110);
		r.shell.tick(3120);
		r.button(kShiftX, kShiftY, false, 3200);
		expect(menu::bindings::read(menu::nodes::vibrato, ctx)).to_equal(before + 101);
	});

	it("AHorizontalMenuLeavesARefusedCableEditsErrorShowing", _ {
		// #5425 (upstream-pr/5425 9bdd98940, instrument_input_tests.cpp): a turn on the VIBRATO column whose route a
		// full set has no slot for shows TOO MANY PATCH CABLES and no value banner over it; with a slot, the turn makes
		// the route and shows its value
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		PatchCableSet& cables = *r.song.clip->paramManager.getPatchCableSet();
		const deluge::project::OwnerId owner = deluge::project::OwnerId::instrument(*r.song.instrument->id());
		for (int32_t p = 0; cables.numPatchCables < kMaxNumPatchCables && p < deluge::modulation::params::kNumParams; ++p) {
			const deluge::project::ParamAddress filler{
			    .owner = owner,
			    .space = deluge::project::ParamSpace::ENGINE,
			    .id = deluge::bridge::cable_depth(PatchSource::Velocity, deluge::synth::CableTarget::param(p)),
			    .clip_id = r.song.clip->id()};
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			(void)deluge::test::cable_stack_at(*r.song.song, filler, Polarity::Unipolar, memory);
		}
		expect(cables.numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		const MenuContext ctx = r.open_real(menu::nodes::sound_master);
		r.shell.tick(0);
		menu_scene().state_for_spec().columns[0].focused = 4; // VIBRATO
		r.shell.tick(100);
		const auto kinds = [](const PopupCapture& popups) {
			std::vector<PopupKind> out;
			for (const deluge::ui::scenes::spec::PopupEvent& event : popups.events()) {
				out.push_back(event.kind);
			}
			return out;
		};
		const auto vibrato = [&] {
			return cables.getPatchCableIndex(
			    PatchSource::LfoGlobal1, deluge::synth::CableTarget::param(static_cast<uint8_t>(deluge::modulation::params::LOCAL_PITCH_ADJUST)));
		};
		std::vector<PopupKind> refused;
		{
			PopupCapture popups;
			r.turn(1, 1000);
			r.shell.tick(1010);
			r.shell.tick(1020);
			refused = kinds(popups);
			expect(popups.last(PopupKind::ERROR_CODE))
			    .to_equal(std::optional<std::string>{std::to_string(static_cast<int32_t>(Error::TooManyPatchCables))});
		}
		expect(std::ranges::count(refused, PopupKind::NOTIFICATION)).to_equal(0);
		{
			// a slot freed: the last filler taken out of the model's list, the set rebuilt from it
			const deluge::project::ParamAddress sound{owner, deluge::project::ParamSpace::ENGINE, {}, r.song.clip->id()};
			const std::size_t last = deluge::edits::cables::list_at(*r.song.song, sound).size() - 1;
			expect(deluge::edits::cables::remove(*r.song.song, sound, last).has_value()).to_be_true();
			(void)cables.rebuildFromList();
		}
		{
			PopupCapture popups;
			r.turn(1, 2000);
			r.shell.tick(2010);
			r.shell.tick(2020);
			expect(popups.last(PopupKind::ERROR_CODE)).to_equal(std::optional<std::string>{});
		}
		expect(vibrato()).not_().to_equal(uint8_t{255});
		(void)ctx;
	});

	it("a select turn with SELECT held moves a horizontal Decimal column 0.01, on the turn's own frame", _ {
		// `Decimal::getNumberEditSize` on a horizontal page: the fine step with SELECT (or SHIFT) held. The edit is
		// staged in the frame that reads the turn, so the column draws it there.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open_real(menu::nodes::sound_master);
		r.shell.tick(0);
		r.press(kCvX, kCvY, 300); // TRAN, column 3
		r.shell.tick(400);
		const int32_t before = menu::bindings::read(menu::nodes::master_transpose, ctx);
		deluge::ui::test::Rig48 rig;
		rig.begin_tick(500);
		rig.input.turn = 1;
		rig.input.select_held = true;
		menu_scene().render_oled(deluge::ui::shell::SurfaceRole::Main, rig.frame);
		expect(menu_scene().state().edit_int).to_equal(before + 1);
		expect(static_cast<const void*>(menu_scene().state().tick.value_node))
		    .to_equal(static_cast<const void*>(&menu::nodes::master_transpose));
		expect(menu_scene().state().tick.value_changed).to_be_true();
	});

	it("a refused select turn on a horizontal column stages nothing on its frame", _ {
		// `HorizontalMenu::selectEncoderAction`'s refusal arm: `selectEncoderActionIsPermitted()` false (the voice
		// usage counters) stages no edit and raises no value notification.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open_real(menu::nodes::voice_usage);
		r.shell.tick(0);
		const int32_t staged = menu_scene().state().edit_int;
		deluge::ui::test::Rig48 rig;
		rig.begin_tick(100);
		rig.input.turn = 1;
		menu_scene().render_oled(deluge::ui::shell::SurfaceRole::Main, rig.frame);
		expect(menu_scene().state().tick.value_changed).to_be_false();
		expect(menu_scene().state().tick.value_node).to_be_null();
		expect(menu_scene().state().edit_int).to_equal(staged);
		expect(rig.ctx.claims.turn).to_be_true();
	});

	it("a select detent on a horizontal Decimal column moves 1.00, and 0.01 with Shift held", _ {
		// `Decimal::getNumberEditSize` on a horizontal page (`origin/main:src/deluge/gui/menu_item/decimal.cpp`):
		// MASTER's transpose, a semitone a detent, a cent with SELECT or SHIFT held.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open_real(menu::nodes::sound_master);
		r.shell.tick(0);
		r.press(kCvX, kCvY, 300); // TRAN, column 3
		r.shell.tick(400);
		const int32_t before = menu::bindings::read(menu::nodes::master_transpose, ctx);
		r.turn(1, 1000);
		r.shell.tick(1010);
		r.shell.tick(1020);
		expect(menu::bindings::read(menu::nodes::master_transpose, ctx)).to_equal(before + 100);
		r.button(kShiftX, kShiftY, true, 3000);
		r.turn(1, 3100);
		r.shell.tick(3110);
		r.shell.tick(3120);
		r.button(kShiftX, kShiftY, false, 3200);
		expect(menu::bindings::read(menu::nodes::master_transpose, ctx)).to_equal(before + 101);
	});

	it("retrigger phase steps 0.10 and 0.01 and restarts from OFF; the compressor steps 1", _ {
		// `osc::RetriggerPhase` (`origin/main:src/deluge/gui/menu_item/osc/retrigger_phase.h`);
		// `DecimalWithoutScrolling::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/decimal.cpp`) has no
		// edit size.
		expect(static_cast<int>(menu::nodes::osc0_phase.bind.horizontal_step.coarse)).to_equal(10);
		expect(static_cast<int>(menu::nodes::osc0_phase.bind.horizontal_step.fine)).to_equal(1);
		expect(menu::nodes::osc0_phase.bind.horizontal_step.restart_from_negative).to_be_true();
		// The FM modulators' phases are the same class (`modulator0PhaseMenu` and `modulator1PhaseMenu` in
		// `origin/main:src/deluge/gui/menu_item/generate/g_menus.inc`).
		for (const Node* phase : {&menu::nodes::modulator0_phase_node, &menu::nodes::modulator1_phase_node}) {
			expect(static_cast<int>(phase->bind.horizontal_step.coarse)).to_equal(10);
			expect(static_cast<int>(phase->bind.horizontal_step.fine)).to_equal(1);
			expect(phase->bind.horizontal_step.restart_from_negative).to_be_true();
		}
		expect(static_cast<int>(menu::nodes::comp_ratio.bind.horizontal_step.coarse)).to_equal(1);
	});

	it("the sample and audio-clip reverse turn the other way on a page; the oscillator type wraps", _ {
		// `sample::Reverse`/`audio_clip::Reverse::selectEncoderAction`
		// (`origin/main:src/deluge/gui/menu_item/sample/reverse.h`,
		// `origin/main:src/deluge/gui/menu_item/audio_clip/reverse.h`); `osc::Type::wrapAround`
		// (`origin/main:src/deluge/gui/menu_item/osc/type.h`).
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		expect(menu::nodes::sample0_reverse.bind.reverse_in_horizontal).not_().to_be_null();
		if (menu::nodes::sample0_reverse.bind.reverse_in_horizontal != nullptr) {
			expect(menu::nodes::sample0_reverse.bind.reverse_in_horizontal(ctx)).to_be_true();
		}
		expect(menu::nodes::audio_clip_reverse.bind.reverse_in_horizontal).not_().to_be_null();
		if (menu::nodes::audio_clip_reverse.bind.reverse_in_horizontal != nullptr) {
			expect(menu::nodes::audio_clip_reverse.bind.reverse_in_horizontal(ctx)).to_be_true();
		}
		expect(menu::nodes::osc0_type.bind.wrap_in_horizontal).to_be_true();
	});

	it("turns the oscillator type past its last value round to its first on a horizontal page", _ {
		// Main's `osc::Type` wraps only while its parent renders horizontally (`wrapAround`), so the type column
		// goes from the last type to the first.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		MenuContext ctx = r.open_real(menu::nodes::source0);
		const menu::IntRange range = menu::bindings::range(menu::nodes::osc0_type, ctx);
		menu::bindings::write(menu::nodes::osc0_type, ctx, range.max);
		menu_scene().open(menu::nodes::source0, ctx);
		r.shell.tick(0);
		expect(menu_scene().focused_value()).to_equal(&menu::nodes::osc0_type);
		r.turn(1, 300);
		r.shell.tick(310);
		r.shell.tick(400);
		expect(menu::bindings::read(menu::nodes::osc0_type, ctx)).to_equal(range.min);
	});

	it("with HorizontalMenus off a horizontal page is a vertical list", _ {
		// `HorizontalMenu::renderingStyle()` is VERTICAL with the feature off
		// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): the page renders and edits as a `Submenu`, the
		// select knob moving the row cursor.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		MenuContext ctx = r.open(horiz_page);
		ctx.horizontal_menus = false;
		menu_scene().open(horiz_page, ctx);
		r.shell.tick(0);
		r.turn(1, 100);
		r.shell.tick(150);
		expect(static_cast<int>(menu_scene().state().list[0].cursor)).to_equal(1);
		expect(static_cast<int>(menu_scene().horizontal_paging().total_pages)).to_equal(0);
	});

	it("with HorizontalMenus off a param row opens main's continuous number screen", _ {
		// `IntegerContinuous::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/integer.cpp`): the Big-face
		// digits over the value bar at canvas rows 35..43, columns 12..114.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		MenuContext ctx = r.open_real(menu::nodes::lpf);
		ctx.horizontal_menus = false;
		menu_scene().open(menu::nodes::lpf, ctx);
		r.shell.tick(0);
		r.turn(1, 300);
		r.shell.tick(310);
		r.enter(400);
		r.shell.tick(410);
		expect(menu_scene().focused()).to_equal(&menu::nodes::lpf_freq);

		deluge::ui::test::Rig48 rig48;
		rig48.begin_tick(500);
		menu_scene().render_oled(uitest::SurfaceRole::Main, rig48.frame);
		expect(rig48.lit(12, 38)).to_be_true();
		expect(rig48.lit(114, 38)).to_be_true();
		expect(rig48.lit(64, 35)).to_be_true();
		expect(rig48.lit(64, 43)).to_be_true();
		// The huge face's band (rows 23..42) would ink below the Big face's 20..32 between the bar's ends.
		bool any_between = false;
		for (int32_t x = 0; x < 128; x++) {
			any_between = any_between || rig48.lit(x, 33) || rig48.lit(x, 34);
		}
		expect(any_between).to_be_false();
	});

	it("select on a patched param column opens its sources where the param row does", _ {
		// `PatchedParam::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/patched_param.cpp`) records the
		// param before `SourceSelection::beginSession` (`origin/main:src/deluge/gui/menu_item/source_selection.h`)
		// lands on the first source patched to it -- from a column as from the item alone.
		select_language();
		deluge::base::notify::dirty().drain();
		int16_t vertical_cursor = -1;
		{
			Rig r;
			MenuContext ctx = r.open_real(menu::nodes::lpf);
			ctx.horizontal_menus = false;
			menu_scene().open(menu::nodes::lpf, ctx);
			r.shell.tick(0);
			r.turn(1, 300);
			r.shell.tick(310);
			r.enter(400);
			r.shell.tick(410);
			expect(static_cast<int>(menu::node_id(*menu_scene().focused()))).to_equal(static_cast<int>(menu::node_id(menu::nodes::lpf_freq)));
			r.enter(700);
			r.shell.tick(710);
			const uint8_t d = menu_scene().state().depth;
			vertical_cursor = menu_scene().state().list[d].cursor;
		}
		expect(vertical_cursor).to_be_greater_than(0); // the fixture's synth patches a source to the LPF frequency

		Rig r;
		(void)r.open_real(menu::nodes::lpf);
		r.shell.tick(0);
		r.press(kKitX, kKitY, 200); // focus column 1, the frequency
		const Node* fv = menu_scene().focused_value();
		expect(fv == nullptr ? -1 : static_cast<int>(menu::node_id(*fv))).to_equal(static_cast<int>(menu::node_id(menu::nodes::lpf_freq)));
		r.enter(400);
		r.shell.tick(410);
		expect(static_cast<int>(menu_scene().state().walk.patching_param))
		    .to_equal(static_cast<int>(deluge::modulation::params::LOCAL_LPF_FREQ));
		const uint8_t d = menu_scene().state().depth;
		expect(static_cast<int>(menu_scene().state().list[d].cursor)).to_equal(static_cast<int>(vertical_cursor));

		// `SourceSelection::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/source_selection.cpp`) draws the
		// names alone: the patched source's dot is the 7-segment display's (`shouldDrawDotOnValue`), so the highlighted
		// row has no mark.
		deluge::ui::test::Rig48 rig48;
		rig48.begin_tick(800);
		menu_scene().render_oled(uitest::SurfaceRole::Main, rig48.frame);
		bool marked = false;
		for (int32_t y = 29; y <= 35; y++) {
			for (int32_t x = 110; x <= 124; x++) {
				marked = marked || !rig48.lit(x, y);
			}
		}
		expect(marked).to_be_false();
	});

	it("a quantized stutter rate's screen has no value bar", _ {
		// `stutter::Rate::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/stutter/rate.cpp`): quantized, the
		// option label alone; otherwise `UnpatchedParam`'s continuous screen with its bar.
		select_language();
		deluge::base::notify::dirty().drain();
		for (const bool quantized : {false, true}) {
			Rig r;
			MenuContext ctx = r.open_real(menu::nodes::stutter);
			ctx.horizontal_menus = false;
			// The sound's own stutter, not the song's (`stutter::Rate::isStutterQuantized`,
			// `origin/main:src/deluge/gui/menu_item/stutter/rate.cpp`).
			menu::nodes::set_stutter_direction(ctx, 1);
			menu::nodes::set_stutter_quantize(ctx, quantized ? 1 : 0);
			menu_scene().open(menu::nodes::stutter, ctx);
			r.shell.tick(0);
			r.enter(300);
			r.shell.tick(310);
			expect(menu_scene().focused()).to_equal(&menu::nodes::stutter_rate);
			deluge::ui::test::Rig48 rig48;
			rig48.begin_tick(400);
			menu_scene().render_oled(uitest::SurfaceRole::Main, rig48.frame);
			expect(rig48.lit(12, 38)).to_equal(!quantized);
			if (quantized) {
				// `drawStringCentred(label, 18 + OLED_MAIN_TOPMOST_PIXEL, kTextHugeSpacingX, kTextHugeSizeY)`, the label of
				// the nearest of 0 12 25 37 50.
				const int32_t v = menu::bindings::read(menu::nodes::stutter_rate, ctx);
				constexpr std::array<int32_t, 5> kValues{0, 12, 25, 37, 50};
				constexpr std::array<const char*, 5> kLabels{"4ths", "8ths", "16ths", "32nds", "64ths"};
				size_t nearest = 0;
				for (size_t i = 1; i < kValues.size(); i++) {
					if (std::abs(v - kValues[i]) < std::abs(v - kValues[nearest])) {
						nearest = i;
					}
				}
				deluge::ui::test::Rig48 label;
				label.reference.draw_string_centred(kLabels[nearest], 18 + 5, deluge::ui::gfx::oled::FontId::MetricBold20);
				std::string got;
				std::string want;
				for (int32_t y = 23; y <= 42; y++) {
					for (int32_t x = 0; x < 128; x++) {
						got += rig48.lit(x, y) ? '#' : '.';
						want += label.reference_lit(x, y) ? '#' : '.';
					}
					got += '\n';
					want += '\n';
				}
				expect(got).to_equal(want);
			}
		}
	});

	it("with HorizontalMenus off a shortcut opens the item alone", _ {
		// `origin/main:src/deluge/gui/ui/sound_editor.cpp`'s `SoundEditor::getCurrentHorizontalMenusChain` answers
		// nothing with the feature off.
		select_language();
		Rig r;
		MenuContext ctx = r.open(horiz_page);
		ctx.horizontal_menus = false;
		expect(menu::shortcut_landing_page(ctx, menu::nodes::lpf_freq)).to_be_null();
		ctx.horizontal_menus = true;
		expect(menu::shortcut_landing_page(ctx, menu::nodes::lpf_freq)).to_equal(&menu::nodes::filters_group);
	});

	it("reads HorizontalMenus at each open, not once", _ {
		select_language();
		Rig r;
		const auto open_ctx = [&] {
			return spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false, false, false);
		};
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::Off);
		expect(open_ctx().horizontal_menus).to_be_false();
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
		expect(open_ctx().horizontal_menus).to_be_true();
	});

	it("the EQ page orders its columns as main's EqMenu does", _ {
		// `EqMenu::ensureCorrectItemsOrderAndGetValues` (`origin/main:src/deluge/gui/menu_item/eq/eq_menu.h`): bass,
		// bass frequency, treble frequency, treble -- the order of the graph's four handles left to right.
		expect(menu::nodes::eq.children.size()).to_equal(size_t{4});
		expect(menu::nodes::eq.children[0]).to_equal(&menu::nodes::eq_bass);
		expect(menu::nodes::eq.children[1]).to_equal(&menu::nodes::eq_bass_freq);
		expect(menu::nodes::eq.children[2]).to_equal(&menu::nodes::eq_treble_freq);
		expect(menu::nodes::eq.children[3]).to_equal(&menu::nodes::eq_treble);
		expect(menu::nodes::eq.page_present).not_().to_be_null();
	});

	it("the envelope group pages ENV1..ENV4 as 1/8..8/8, each main's envelope graph, then its settings", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open_real(menu::nodes::env_group);
		r.shell.tick(0);
		expect(static_cast<int>(menu_scene().horizontal_paging().total_pages)).to_equal(8);
		expect(menu::nodes::env1.page_present).not_().to_be_null();
		r.press(kCrossScreenX, kCrossScreenY, 300);
		r.shell.tick(400);
		expect(static_cast<int>(menu_scene().horizontal_paging().page)).to_equal(1);
	});

	it("the oscillator group reaches its last column and counts every member's pages on an FM synth", _ {
		// `HorizontalMenuGroup::preparePaging` (`origin/main:src/deluge/gui/menu_item/horizontal_menu_group.cpp`) adds
		// up each member's pages, however many columns the members list between them; an FM synth's lists seventeen.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open_real(menu::nodes::source_group);
		deluge::edits::settingFor(*spec::menu_engine(ctx, *r.song.song).sound, "mode",
		                          deluge::serialization::Value::make_text(std::string(deluge::instruments::classic::to_string(SynthMode::Fm))));
		expect(spec::menu_engine(ctx, *r.song.song).sound->getSynthMode()).to_equal(SynthMode::Fm);
		const Node* listed[menu::kMaxDynamicChildren];
		const size_t columns = menu::bindings::listed_children(menu::nodes::source_group, menu_scene().menu_context(),
		                                                       listed, menu::bindings::ListFor::Columns);
		expect(columns).to_be_greater_than(16);

		// A shortcut to the last column lands on it (`focusChild` over every member, `HorizontalMenuGroup::focusChild`).
		const Node* last = listed[columns - 1];
		const uint16_t arg = menu_scene().arm_shortcut_landing(*last);
		r.shell.init(SceneId{SceneKind::FirstApp, arg});
		r.shell.tick(0);
		expect(menu_scene().focused_value()).to_equal(last);

		const auto pages_of = [&r](const Node& page) {
			menu_scene().open(page, menu_scene().menu_context());
			r.shell.init(SceneId{SceneKind::FirstApp, menu::node_id(page)});
			r.shell.tick(0);
			return static_cast<int>(menu_scene().horizontal_paging().total_pages);
		};
		int members = 0;
		for (const Node* member : menu::nodes::source_group.children) {
			members += pages_of(*member);
		}
		expect(pages_of(menu::nodes::source_group)).to_equal(members);
	});

	it("a mod-FX knob's name and title follow the effect, its column label the short form", _ {
		// `mod_fx::Depth_Patched::getName`/`getTitle` (`origin/main:src/deluge/gui/menu_item/mod_fx/depth_patched.h`):
		// the flanger's plain "Depth".
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::bindings::write(menu::nodes::mod_fx_type, ctx, 1); // flanger
		menu::NodeText scratch;
		expect(std::string(menu::display_text(menu::nodes::mod_fx_depth, menu::ValueTextUse::Name, ctx, scratch)))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_DEPTH)));
		expect(std::string(menu::display_text(menu::nodes::mod_fx_depth, menu::ValueTextUse::Title, ctx, scratch)))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_DEPTH)));
	});

	it("the filter morph's name and title are the long morph name for its family", _ {
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::NodeText scratch;
		menu::bindings::write(menu::nodes::lpf_mode, ctx, 3); // SVF band
		expect(std::string(menu::display_text(menu::nodes::lpf_morph, menu::ValueTextUse::Title, ctx, scratch)))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_MORPH)));
		menu::bindings::write(menu::nodes::lpf_mode, ctx, 1); // 24 dB ladder
		expect(std::string(menu::display_text(menu::nodes::lpf_morph, menu::ValueTextUse::Name, ctx, scratch)))
		    .to_equal(std::string(deluge::l10n::get(String::STRING_FOR_DRIVE)));
	});

	it("the mod FX page is titled with the effect's name past its first page", _ {
		// `submenu::ModFxHorizontalMenu::getTitle` (`origin/main:src/deluge/gui/menu_item/submenu/mod_fx.h`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open_real(menu::nodes::mod_fx);
		menu::bindings::write(menu::nodes::mod_fx_type, ctx, 1); // flanger
		r.shell.tick(0);
		menu::NodeText scratch;
		expect(std::string(menu_scene().page_title(scratch))).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_MOD_FX)));
		r.press(kCrossScreenX, kCrossScreenY, 300);
		r.shell.tick(400);
		expect(std::string(menu_scene().page_title(scratch))).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_FLANGER)));
	});

	it("a group lists its members' columns, not the member pages themselves", _ {
		// `HorizontalMenuGroup::hasItem` asks each member menu's items
		// (`origin/main:src/deluge/gui/menu_item/horizontal_menu_group.cpp`): entering ARPEGGIATOR > BASIC from the
		// vertical list opens the BASIC page alone, not the arpeggiator group.
		expect(menu::page_lists(menu::nodes::arp_group, menu::nodes::arp_gate)).to_be_true();
		expect(menu::page_lists(menu::nodes::arp_group, menu::nodes::arp_basic)).to_be_false();
		expect(menu::page_lists(menu::nodes::arp_basic, menu::nodes::arp_gate)).to_be_true();
	});

	it("the LPF frequency column draws main's filter graph across FREQ and RESO", _ {
		// `filter::FilterContainer` (`origin/main:src/deluge/gui/menu_item/filter/filter_container.h`), registered over
		// {freq, res}.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::present_column(menu::nodes::lpf_freq, ctx, 25, slot, col);
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::draw_column));
		expect(slot.draw.shape).to_equal(deluge::ui::widgets::oled::DrawColumn::Shape::FilterGraph);
		expect(static_cast<int>(col.span_next)).to_equal(1);
		expect(slot.draw.filter.freq_raw).to_equal(25);
		expect(slot.draw.filter.hpf).to_be_false();
	});

	it("the LPF morph column reads DRIVE on a ladder, MORPH and a slider on an SVF", _ {
		// `filter::FilterParam` (`origin/main:src/deluge/gui/menu_item/filter/param.h`) through
		// `l10n::filter_morph_name`.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::bindings::write(menu::nodes::lpf_mode, ctx, 1); // 24 dB ladder
		menu::present_column(menu::nodes::lpf_morph, ctx, 20, slot, col);
		expect(std::string(col.label)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_DRIVE)));
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::meter_column));
		menu::bindings::write(menu::nodes::lpf_mode, ctx, 3); // SVF band
		menu::present_column(menu::nodes::lpf_morph, ctx, 20, slot, col);
		expect(std::string(col.label)).to_equal(std::string(deluge::l10n::get(String::STRING_FOR_MORPH_SHORT)));
		expect(address_of(col.render)).to_equal(address_of(deluge::ui::widgets::oled::draw_column));
		expect(slot.draw.shape).to_equal(deluge::ui::widgets::oled::DrawColumn::Shape::Slider);
		expect(slot.draw.norm).to_equal(20.f / 50.f);
	});

	it("HPF SVF morph draws 50 - v and turns the other way on its page", _ {
		select_language();
		Rig r;
		const MenuContext ctx = r.open(horiz_page);
		menu::ColumnSlot slot;
		deluge::ui::widgets::oled::Column col;
		menu::bindings::write(menu::nodes::hpf_mode, ctx, 0); // SVF band
		menu::present_column(menu::nodes::hpf_morph, ctx, 10, slot, col);
		expect(slot.draw.norm).to_equal(40.f / 50.f);
		expect(menu::nodes::hpf_morph.bind.reverse_in_horizontal(ctx)).to_be_true();
		menu::bindings::write(menu::nodes::hpf_mode, ctx, 2); // HP ladder
		expect(menu::nodes::hpf_morph.bind.reverse_in_horizontal(ctx)).to_be_false();
	});

	it("a FIXED page keeps an irrelevant column in place, drawn as a dash", _ {
		// `HorizontalMenu::Layout::FIXED` keeps irrelevant items (`HorizontalMenu::preparePaging` in
		// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`, `HorizontalMenu::renderMenuItems`); DYNAMIC drops
		// them.
		select_language();
		Rig r;
		const MenuContext ctx = r.open(fixed_page);
		std::array<const Node*, 8> kids{};
		expect(menu::bindings::listed_children(fixed_page, ctx, kids, menu::bindings::ListFor::Columns)).to_equal(size_t{6});
		expect(menu::bindings::listed_children(fixed_page, ctx, kids, menu::bindings::ListFor::Rows)).to_equal(size_t{4});
		expect(menu::bindings::listed_children(dynamic_page, ctx, kids, menu::bindings::ListFor::Columns))
		    .to_equal(size_t{4});
	});

	it("an instrument button on a FIXED page's irrelevant column does nothing", _ {
		// `HorizontalMenu::handleInstrumentButtonPress` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(fixed_page);
		r.shell.tick(0);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0);
		r.press(kKitX, kKitY, 100);
		r.shell.tick(200);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0);
		r.press(kMidiX, kMidiY, 300);
		r.shell.tick(400);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(2);
	});

	it("the page switch on a FIXED page walks the same columns as main's selectMenuItem", _ {
		// `preparePaging` keeps the irrelevant fifth column on page 1
		// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`), so the counter shows two pages;
		// `selectMenuItem` breaks on slots alone, so its page 2 starts at that column, which sits at the focused
		// position: the walk stops there with no relevant column seen and the focus stays.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(fixed_page);
		r.shell.tick(0);
		r.press(kCrossScreenX, kCrossScreenY, 300); // past the 140 ms navigation debounce from the clock's zero
		r.shell.tick(400);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0);
		expect(static_cast<int>(menu_scene().state().columns[0].page)).to_equal(0);
	});

	it("a select turn on a focused submenu column does nothing", _ {
		// `HorizontalMenu::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`):
		// `if (child->isSubmenu()) return;` -- no action at all.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		PopupCapture popups;
		r.press(kMidiX, kMidiY, 200); // focus SUBMENU_COL (column 2); `press()`'s own internal
		                              // tick (`at_ms + 5`) is where a notice would be raised
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(2);
		// `Submenu::showNotification()` is false (`origin/main:src/deluge/gui/menu_item/submenu.h`), and
		// `displayNotification` returns early for it (`HorizontalMenu::displayNotification` in
		// `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`) -- a button focus onto a submenu column raises no
		// banner, unlike every value column's own new-focus notification (see the KIT/toggle test below).
		expect(popups.seen()).to_equal(std::vector<std::string>{});
		r.shell.tick(220);

		r.turn(1, 400);
		r.shell.tick(410);

		expect(depth_of()).to_equal(0); // no descend
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(2); // no move either
	});

	it("KIT focuses column 1; pressing KIT again flips the toggle and notifies", _ {
		// `handleInstrumentButtonPress`'s new-focus tail (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`)
		// and `handleItemAction`.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		g_toggle_col = false;

		PopupCapture popups;
		r.press(kKitX, kKitY, 200); // new focus: notifies, does not flip
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);
		expect(g_toggle_col).to_be_false();
		const std::string monophonic{deluge::l10n::get(String::STRING_FOR_MONOPHONIC)};
		// The new-focus notification is main's `HorizontalMenu::handleInstrumentButtonPress`
		// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`); a `Toggle` spells no value
		// (`MenuItem::getNotificationValue` in `origin/main:src/deluge/gui/menu_item/menu_item.h`).
		{ // new-focus notification
			const Banner n = expect_one_notification(self, popups);
			expect(n.title).to_equal(monophonic);
			expect(n.value.empty()).to_be_true();
		}

		popups.clear();
		r.press(kKitX, kKitY, 500); // already focused: the column's own press
		expect(g_toggle_col).to_be_true();
		{
			const Banner n = expect_one_notification(self, popups);
			expect(n.title).to_equal(monophonic);
		}
	});

	it("a select press on a focused toggle column flips and stays -- not ascend", _ {
		// `Toggle::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/toggle.h`): toggles and returns
		// `NO_NAVIGATION` when the page, not the toggle, is the current item, so `SoundEditor::buttonAction`'s SELECT
		// arm does nothing further (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) -- no chain, no ascend.
		// `Selection::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/selection.h`) has the identical shape
		// when `isToggle()` is true -- ported as `Node::selection_is_toggle`, whose own doc names the three live
		// examples on shipped horizontal pages (`delay::PingPong`/`delay_ping_pong`,
		// `randomizer::RandomizerLock`/`randomizer_lock`, `sample::PitchSpeed`/`sample<i>_pitch_speed`); a dedicated
		// example on `randomizer_lock` covers that column kind below (`TOGGLE_COL` here is `Kind::Toggle` itself, not
		// one of the three). Every OTHER `NO_NAVIGATION`-returning `selectButtonPress` override among main's menu items
		// (`Selection` in `origin/main:src/deluge/gui/menu_item/selection.h` and its siblings) either has no ported
		// column kind (`ActiveScalesItem`, `PerformEditorItem`, `ActionItem`, `ContextMenuItem`, `SourceSelectionItem`)
		// or sits only on a vertical page in the shipped tree (`Selection::isToggle()`'s other three overriders --
		// `arpeggiator::Mode`, `arpeggiator::IncludeInKitArp`, `runtime_feature::SettingToggle`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		g_toggle_col = false;
		r.press(kKitX, kKitY, 200); // focus TOGGLE_COL (column 1)
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);

		r.enter(500);
		r.shell.tick(510);
		expect(g_toggle_col).to_be_true();
		expect(depth_of()).to_equal(0); // stayed -- no ascend
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);

		r.enter(800);
		r.shell.tick(810);
		expect(g_toggle_col).to_be_false(); // flips right back
		expect(depth_of()).to_equal(0);
	});

	it("a select press on the real randomizer_lock column flips and stays -- Selection::isToggle, "
	   "not Kind::Toggle",
	   _ {
		// `randomizer_lock` (`nodes/sound_randomizer.h`) is `Kind::Enum` with `Node::
		// selection_is_toggle` set, the port of `randomizer::RandomizerLock::isToggle() { return
		// true; }` (`RandomizerLock::isToggle`) -- one of the three live
		// examples `Node::selection_is_toggle`'s doc names, and the first column
		// (`kRandomizerChildren[0]`, SYNTH) of the real, shipped `randomizer` horizontal page.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		// Not `r.open()`: that assigns ids over this file's own local `kRoots`, not the real tree
		// `nodes::randomizer` lives in.
		const MenuContext ctx =
		    spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false, false, /*kit_global_fx=*/false);
		(void)menu::assign_node_ids(nodes::kAllRoots);
		menu_scene().open(nodes::randomizer, ctx);
		r.shell.init(SceneId{SceneKind::FirstApp, menu::node_id(nodes::randomizer)});
		r.shell.tick(0);
		spec::menu_engine(ctx, *r.song.song).arp->randomizerLock = false;
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0); // default focus

		r.enter(100);
		r.shell.tick(110);
		expect(spec::menu_engine(ctx, *r.song.song).arp->randomizerLock).to_be_true();
		expect(depth_of()).to_equal(0); // stayed -- no ascend, no chain
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0);

		r.enter(400);
		r.shell.tick(410);
		expect(spec::menu_engine(ctx, *r.song.song).arp->randomizerLock).to_be_false(); // flips right back
	});

	it("SYNTH focuses randomizer_lock; pressing SYNTH again flips it and notifies -- the "
	   "already-focused-press half",
	   _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx =
		    spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false, false, /*kit_global_fx=*/false);
		(void)menu::assign_node_ids(nodes::kAllRoots);
		menu_scene().open(nodes::randomizer, ctx);
		r.shell.init(SceneId{SceneKind::FirstApp, menu::node_id(nodes::randomizer)});
		r.shell.tick(0);
		spec::menu_engine(ctx, *r.song.song).arp->randomizerLock = false;

		r.press(kKitX, kKitY, 200); // move focus off column 0 first (spread_gate, column 1)
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);

		PopupCapture popups;
		r.press(kSynthX, kSynthY, 500); // new focus onto randomizer_lock: notifies, does not flip
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0);
		expect(spec::menu_engine(ctx, *r.song.song).arp->randomizerLock).to_be_false();
		std::string title;
		{
			const Banner n = expect_one_notification(self, popups);
			title = n.title;
			expect(title.empty()).to_be_false();
		}

		popups.clear();
		r.press(kSynthX, kSynthY, 800); // already focused: flips and notifies
		expect(spec::menu_engine(ctx, *r.song.song).arp->randomizerLock).to_be_true();
		{
			const Banner n = expect_one_notification(self, popups);
			expect(n.title).to_equal(title); // the same column, notified again
		}
	});

	it("Back at depth 0 on a horizontal page cancels its notification too", _ {
		// `SoundEditor::goUpOneLevel` runs `endScreen()` (-> `HorizontalMenu::endSession`'s cancel)
		// **before** its depth-0 arm's `exitCompletely()` (`SoundEditor::goUpOneLevel`) -- the one
		// path `descend_to`/`ascend`'s own cancels do not cover, since neither runs for a Back that
		// closes the whole menu. Ships for real: `reroot_to_scene_opener_page()` lands a claimed
		// file selector's browser back at depth 0.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);

		r.turn(1, 100); // a select turn on ENUM_COL (column 0) notifies unconditionally
		r.shell.tick(110); // pump_input raises the notice (queued, not yet drained --
		                   // `Shell::tick` drains what a PRIOR tick queued)
		r.shell.tick(120); // this tick's step 2 drains it, pushing `SceneKind::Notification` (no sink)
		expect(r.shell.state_lines()).to_contain("scene Notification");
		expect(r.shell.state_lines()).not_().to_contain("scene Console");

		r.button(kBackX, kBackY, true, 200);
		r.button(kBackX, kBackY, false, 220);
		r.shell.tick(230); // pump_input runs the depth-0 Back arm, queuing `CancelNotification`
		r.shell.tick(240); // this tick's step 2 drains it, removing `SceneKind::Notification`
		expect(r.shell.state_lines()).not_().to_contain("scene Notification");
	});

	it("Back closing a horizontal page takes a knob's value popup down, main's notification-typed popup", _ {
		// main's knob value under a menu is the display's notification (`View::displayModEncoderValuePopup`), so the
		// close's guarded cancel (`HorizontalMenu::endSession`) takes it down with the page.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		const auto popup_up = [&] {
			return std::ranges::any_of(r.shell.stack().scenes(), [](const deluge::ui::shell::Scene* scene) {
				return scene->kind() == deluge::ui::scenes::overlay::kParamPopupSceneKind;
			});
		};

		(void)deluge::ui::scenes::overlay::param_popup_scene().show(
		    deluge::ui::scenes::spec::plugin_param(deluge::modulation::params::Kind::UnpatchedGlobal,
		                                           deluge::modulation::params::UNPATCHED_VOLUME),
		    0, deluge::synth::PatchSource::None, deluge::synth::PatchSource::None, 100);
		r.shell.stack().push(SceneId{deluge::ui::scenes::overlay::kParamPopupSceneKind, 0});
		r.shell.tick(110);
		r.shell.tick(120);
		expect(popup_up()).to_equal(true);

		r.button(kBackX, kBackY, true, 200);
		r.button(kBackX, kBackY, false, 220);
		r.shell.tick(230); // the depth-0 Back arm closes the page
		r.shell.tick(240);
		r.shell.tick(250);
		expect(popup_up()).to_equal(false);
	});

	it("an unrelated Console notice survives a menu cancel", _ {
		// Undo/Redo (`ActionLogger::undo`, `ActionLogger::redo`) and the startup banner are `Kind::Console`
		// lines, and legacy's cancel of the menu's notification never touches the console:
		// `cancelPopup` -> `removePopup` clears only the popup slot (`oled.h`,
		// `oled.cpp`). The menu's notification is its own `Notification` banner, so
		// cancelling it must take the banner down and leave the unrelated line, and its scene, up.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);

		(void)deluge::base::notify::notice_text("UNRELATED", deluge::base::notify::Notice::Kind::Console);
		r.shell.tick(50); // queues it
		r.shell.tick(60); // drains it -- pushes `SceneKind::Console`
		expect(r.shell.state_lines()).to_contain("scene Console");

		r.turn(1, 100); // the menu's own notification
		r.shell.tick(110);
		r.shell.tick(120);
		expect(r.shell.state_lines()).to_contain("scene Notification");

		r.button(kBackX, kBackY, true, 200);
		r.button(kBackX, kBackY, false, 220);
		r.shell.tick(230); // queues `CancelNotification`
		r.shell.tick(240); // drains it -- the banner goes, "UNRELATED" does not
		expect(r.shell.state_lines()).not_().to_contain("scene Notification");
		expect(r.shell.state_lines()).to_contain("scene Console");
	});

	it("two navigation presses inside 140 ms: the second is ignored", _ {
		// `HorizontalMenu::buttonAction` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`), one debounce
		// shared by all six buttons.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);

		r.press(kKitX, kKitY, 200); // accepted: focus -> column 1
		r.shell.tick(220);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);

		r.press(kSynthX, kSynthY, 250); // 50 ms later: inside the 140 ms window, ignored
		r.shell.tick(270);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1); // unchanged

		r.press(kSynthX, kSynthY, 450); // 200 ms after the accepted press: outside the window
		r.shell.tick(470);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0);
	});

	it("CROSS_SCREEN / SCALE page forward and back with wrap", _ {
		// `HorizontalMenu::switchVisiblePage`, reached from main's `HorizontalMenu::buttonAction`
		// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		expect(static_cast<int>(menu_scene().state().columns[0].page)).to_equal(0);

		r.press(kCrossScreenX, kCrossScreenY, 200); // page forward: page 1 (RANGE_COL/FILLER_COL)
		r.shell.tick(220);
		expect(static_cast<int>(menu_scene().state().columns[0].page)).to_equal(1);

		r.press(kCrossScreenX, kCrossScreenY, 500); // forward again: wraps back to page 0
		r.shell.tick(520);
		expect(static_cast<int>(menu_scene().state().columns[0].page)).to_equal(0);

		r.press(kScaleX, kScaleY, 800); // backward: wraps to page 1
		r.shell.tick(820);
		expect(static_cast<int>(menu_scene().state().columns[0].page)).to_equal(1);
	});

	it("SHIFT+CROSS_SCREEN at depth 0 moves to the next chained menu, SHIFT+SCALE back", _ {
		// `HorizontalMenu::buttonAction` -> `switchHorizontalMenu`
		// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`) over `horizontalMenusChainForSound`
		// (`origin/main:src/deluge/gui/ui/menus.cpp`): FILTERS is followed by EQ.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open_real(menu::nodes::filters_group);
		r.shell.tick(0);
		r.button(kShiftX, kShiftY, true, 250);
		r.press(kCrossScreenX, kCrossScreenY, 300);
		r.shell.tick(400);
		expect(menu_scene().focused()).to_equal(&menu::nodes::eq);
		r.press(kScaleX, kScaleY, 600);
		r.shell.tick(700);
		expect(menu_scene().focused()).to_equal(&menu::nodes::filters_group);
		r.button(kShiftX, kShiftY, false, 800);
	});

	it("switching onto mod FX lands on its page 1", _ {
		// `switchHorizontalMenu`'s `desired_page` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		const MenuContext ctx = r.open_real(menu::nodes::eq);
		menu::bindings::write(menu::nodes::mod_fx_type, ctx, 1); // an effect, so the page has its controls' page
		r.shell.tick(0);
		r.button(kShiftX, kShiftY, true, 250);
		r.press(kCrossScreenX, kCrossScreenY, 300);
		r.shell.tick(400);
		r.button(kShiftX, kShiftY, false, 450);
		expect(menu_scene().focused()).to_equal(&menu::nodes::mod_fx);
		expect(static_cast<int>(menu_scene().horizontal_paging().page)).to_equal(1);
	});

	it("select on FILTER ROUTE in Sound > FILTERS opens the filters group on its routing page, and BACK returns", _ {
		// `SoundEditor::buttonAction`'s select arm (`origin/main:src/deluge/gui/ui/sound_editor.cpp`):
		// `maybeGetParentMenu` finds the chained group that lists the item, and it is entered focused on it.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open_real(menu::nodes::sound_filters);
		r.shell.tick(0);
		r.turn(2, 100);
		r.shell.tick(150);
		r.enter(300);
		r.shell.tick(400);
		expect(menu_scene().focused()).to_equal(&menu::nodes::filters_group);
		expect(static_cast<int>(menu_scene().horizontal_paging().page)).to_equal(2);
		r.button(kBackX, kBackY, true, 500);
		r.shell.tick(510);
		r.button(kBackX, kBackY, false, 520);
		r.shell.tick(530);
		expect(menu_scene().focused()).to_equal(&menu::nodes::sound_filters);
	});

	it("a select press on a value column follows its select_chain -- no notification either way",
	   _ {
		// `Submenu::selectButtonPress` (`origin/main:src/deluge/gui/menu_item/submenu.cpp`) forwarded through
		// `SoundEditor::buttonAction`'s SELECT arm (`origin/main:src/deluge/gui/ui/sound_editor.cpp`); no
		// `displayNotification` on this arm at all.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);
		r.press(kCvX, kCvY, 200); // focus CHAIN_COL (column 3), which has a select_chain
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(3);

		PopupCapture popups;
		r.enter(500);
		r.shell.tick(510);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&chain_target);
		// The descent takes the page's banner down; it raises none.
		expect(popups.count(PopupKind::NOTIFICATION)).to_equal(size_t{0});
		expect(popups.last_popup().empty()).to_be_true();

		// Back to the page. Column focus at depth 0 is untouched by the descent -- `ascend()`
		// restores the level's own cursor, and nothing wrote `columns[0]` while depth 1 was on
		// screen -- so CHAIN_COL is still focused; a select press here would just re-enter the
		// same chain. Move to ENUM_COL (no chain) with SYNTH before testing the ascend arm.
		r.button(kBackX, kBackY, true, 600);
		r.button(kBackX, kBackY, false, 620);
		r.shell.tick(630);
		expect(depth_of()).to_equal(0);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(3);

		r.press(kSynthX, kSynthY, 800); // ENUM_COL, no select_chain
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(0);

		popups.clear();
		r.enter(1000);
		r.shell.tick(1010);
		// ENUM_COL has no chain: `Selection::selectButtonPress` from the page stays (`stays_on_page`); the claim here
		// is only that nothing entered and nothing notified.
		expect(depth_of()).to_equal(0);
		expect(popups.seen()).to_equal(std::vector<std::string>{});
	});

	it("a select press on a plain choice column stays on the page, as Selection::selectButtonPress from the page does",
	   _ {
		// `Submenu::selectButtonPress` forwards to the focused column; `Selection`'s answers NO_NAVIGATION from the
		// page whatever the selection is, after a `toggleValue()` that changes nothing on a non-toggle.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(stay_parent);
		r.shell.tick(0);
		r.enter(100);
		r.shell.tick(110);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&stay_page);
		expect(static_cast<int>(menu_scene().state().columns[1].focused)).to_equal(0);

		g_enum_col = 1;
		PopupCapture popups;
		r.enter(300);
		r.shell.tick(310);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&stay_page);
		expect(g_enum_col).to_equal(1);
		expect(popups.seen()).to_equal(std::vector<std::string>{});
	});

	it("a select press on an Int column with no chain goes up, as MenuItem::selectButtonPress's null does", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(stay_parent);
		r.shell.tick(0);
		r.enter(100);
		r.shell.tick(110);
		r.press(kKitX, kKitY, 200); // FILLER_COL
		expect(static_cast<int>(menu_scene().state().columns[1].focused)).to_equal(1);
		r.enter(400);
		r.shell.tick(410);
		expect(depth_of()).to_equal(0);
	});

	it("a choice column whose chain answers nothing stays when it falls back to Selection, and goes up when it does not",
	   _ {
		// `voice::PolyphonyType` returns `Selection::selectButtonPress()` outside POLY (stays); `osc::Type` returns
		// null outside DX7 (goes up). With a target, both enter it.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(stay_parent);
		r.shell.tick(0);
		r.enter(100);
		r.shell.tick(110);

		r.press(kMidiX, kMidiY, 200); // the fallback column
		g_fallback_chain_open = false;
		r.enter(400);
		r.shell.tick(410);
		expect(depth_of()).to_equal(1);
		expect(menu_scene().focused()).to_equal(&stay_page);

		g_fallback_chain_open = true;
		r.enter(500);
		r.shell.tick(510);
		expect(depth_of()).to_equal(2);
		expect(menu_scene().focused()).to_equal(&chain_target);
		r.button(kBackX, kBackY, true, 600);
		r.button(kBackX, kBackY, false, 620);
		r.shell.tick(630);
		expect(depth_of()).to_equal(1);

		r.press(kCvX, kCvY, 800); // the null-chain column
		g_fallback_chain_open = false;
		r.enter(1000);
		r.shell.tick(1010);
		expect(depth_of()).to_equal(0);
	});

	it("marks the polyphony column's chain as falling back to Selection, and not the oscillator type's or arp preset's",
	   _ {
		expect(menu::nodes::polyphony.chain_falls_back_to_selection).to_be_true();
		expect(menu::nodes::osc0_type.chain_falls_back_to_selection).to_be_false();
		expect(menu::nodes::arp_preset.chain_falls_back_to_selection).to_be_false();
	});

	it("button focus onto a range-specific column runs the MustSelectRange check", _ {
		// main's `HorizontalMenu::handleInstrumentButtonPress`
		// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`): its `MUST_SELECT_RANGE` arm after
		// `initializeItem`, ported through `enter_range_picker_if_needed`.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1); // two ranges: MustSelectRange, not Yes
		deluge::edits::recordRanges(*sound, 0); // recorded, as a gesture records them
		(void)r.open(horiz_page);
		r.shell.tick(0);

		r.press(kCrossScreenX, kCrossScreenY, 200); // page forward: `switchVisiblePage` keeps the
		                                            // on-page position, which lands focus on
		                                            // RANGE_COL (page 1, position 0) directly
		expect(static_cast<int>(menu_scene().state().columns[0].page)).to_equal(1);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(4);

		// Move off RANGE_COL first, so the SYNTH press below is a genuine new-focus transition, not
		// `handleItemAction`'s already-focused arm (the leg below).
		r.press(kKitX, kKitY, 500); // FILLER_COL, page 1 position 1
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(5);

		r.press(kSynthX, kSynthY, 800); // back onto RANGE_COL: a new focus this time

		// The picker opened instead of the column itself -- a real descent, one level deeper.
		expect(depth_of()).to_equal(1);
		expect(menu_scene().state().walk.range_picker_pending).to_be_true();
		// And the page's own focus was still assigned to RANGE_COL first, exactly as
		// `handleInstrumentButtonPress` assigns `current_item_` before the range check.
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(4);
	});

	it("an already-focused range-specific column pressed with no range chosen opens the range picker (main #4996)", _ {
		// main's `HorizontalMenu::handleItemAction` (#4996): a value column that needs a range, focused with none
		// chosen -- by a page switch, or coming back to the page -- asks for one when pressed again, as the first
		// press does, instead of showing and editing the first range.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1); // two ranges: MustSelectRange, not Yes
		deluge::edits::recordRanges(*sound, 0);
		(void)r.open(horiz_page);
		r.shell.tick(0);

		r.press(kCrossScreenX, kCrossScreenY, 200); // page forward: focus lands on RANGE_COL, no picker
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(4);
		expect(depth_of()).to_equal(0);

		r.press(kSynthX, kSynthY, 500); // RANGE_COL again: already focused

		expect(depth_of()).to_equal(1);
		expect(menu_scene().state().walk.range_picker_pending).to_be_true();
		expect(menu_scene().state().walk.pending_after_range).to_equal(&range_col);
	});

	it("a page switch landing on oscillator 2's file browser makes oscillator 2's first range, as main's "
	   "switchVisiblePage",
	   _ {
		// `HorizontalMenu::switchVisiblePage` runs `initializeItem` on the landed item, whose
		// `FileSelector::checkPermissionToBeginSession` (`origin/main:src/deluge/gui/menu_item/file_selector.cpp`) asks
		// `checkPermissionToBeginSessionForRangeSpecificParam` about its own `sourceId_`: that makes the source's first
		// range. The menu's source stays oscillator 1, which nothing re-resolves on the way into oscillator 2's page,
		// and gets no range.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		SoundInstrument* sound = r.without_ranges();
		(void)r.open(other_source_page);
		r.shell.tick(0);

		r.press(kCrossScreenX, kCrossScreenY, 300); // page 2, its first column
		r.press(kKitX, kKitY, 600);                 // page 2's second column, which has no range rule
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(5);
		r.press(kScaleX, kScaleY, 900); // back to page 1 at the same position: the file browser
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);
		expect(depth_of()).to_equal(0);
		expect(sound->sourceResources[1].ranges.size()).to_equal(size_t{1});
		expect(sound->sourceResources[0].ranges.size()).to_equal(size_t{0});
	});

	it("a refused first range on entering a range-specific item says INSUFFICIENT_RAM and stays on the list", _ {
		// `Submenu::selectButtonPress` asks `checkPermissionToBeginSession`, whose `getOrCreateFirstRange` failure is
		// `displayError(INSUFFICIENT_RAM)` and `MenuPermission::NO`: nothing is entered. A sound port that
		// refuses is one whose range request is refused.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		SoundInstrument* sound = r.without_ranges();
		r.open_refusing_ranges(range_submenu_page, /*list=*/true); // a list, entered row by row
		r.shell.tick(0);
		r.turn(1, 100); // onto the range-specific item's row
		r.shell.tick(110);
		PopupCapture popups;
		r.enter(200);
		r.shell.tick(205); // the press is handled at the tick
		r.shell.tick(215);
		expect(std::ranges::any_of(popups.events(), [](const deluge::ui::scenes::spec::PopupEvent& e) {
			return is_popup_of(e, String::STRING_FOR_ERROR_INSUFFICIENT_RAM);
		})).to_be_true();
		expect(depth_of()).to_equal(0);
		for (const SourceResources& source : sound->sourceResources) {
			expect(source.ranges.size()).to_equal(size_t{0}); // no range was made
		}
	});

	it("a refused first range on the focused column's button says INSUFFICIENT_RAM and enters the item, as main's "
	   "handleItemAction",
	   _ {
		// `handleItemAction`'s else-path reads only `MUST_SELECT_RANGE` from `initializeItem`: a `NO` after
		// `displayError(INSUFFICIENT_RAM)` still reaches `soundEditor.enterSubmenu(menuItem)`.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		SoundInstrument* sound = r.without_ranges();
		r.open_refusing_ranges(range_submenu_page);
		r.shell.tick(0);
		r.button(kKitX, kKitY, true, 300); // focus the range-specific item
		r.shell.tick(305);
		r.button(kKitX, kKitY, false, 310);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);
		expect(depth_of()).to_equal(0);
		PopupCapture popups;
		r.button(kKitX, kKitY, true, 700); // its button again, past the buttons' debounce, on the focused column
		r.shell.tick(705);
		r.button(kKitX, kKitY, false, 710);
		r.shell.tick(720);
		expect(std::ranges::any_of(popups.events(), [](const deluge::ui::scenes::spec::PopupEvent& e) {
			return is_popup_of(e, String::STRING_FOR_ERROR_INSUFFICIENT_RAM);
		})).to_be_true();
		expect(depth_of()).to_equal(1);
		for (const SourceResources& source : sound->sourceResources) {
			expect(source.ranges.size()).to_equal(size_t{0}); // no range was made
		}
	});

	it("a refused first range on a button focus says INSUFFICIENT_RAM, then the column's notification, as main's "
	   "handleInstrumentButtonPress",
	   _ {
		// `initializeItem` answers `NO` after `displayError(INSUFFICIENT_RAM)`, and `handleInstrumentButtonPress` reads
		// only `MUST_SELECT_RANGE`: the item stays focused and `displayNotification` runs.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.without_ranges();
		r.open_refusing_ranges(other_source_page);
		r.shell.tick(0);
		PopupCapture popups;
		r.button(kKitX, kKitY, true, 300); // onto the file browser
		r.shell.tick(305);
		const std::vector<deluge::ui::scenes::spec::PopupEvent> raised = popups.events();
		r.button(kKitX, kKitY, false, 310);
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(1);
		expect(depth_of()).to_equal(0);
		const auto error = std::ranges::find_if(raised, [](const deluge::ui::scenes::spec::PopupEvent& e) {
			return is_popup_of(e, String::STRING_FOR_ERROR_INSUFFICIENT_RAM);
		});
		expect(std::ranges::distance(raised.begin(), error)).to_be_less_than(std::ranges::ssize(raised));
		expect(std::any_of(error, raised.end(), [](const deluge::ui::scenes::spec::PopupEvent& e) {
			return e.kind == PopupKind::NOTIFICATION;
		})).to_be_true();
	});

	it("allow_session_from_horizontal: new focus skips MustSelectRange, an already-focused press "
	   "does not",
	   _ {
		// `Node::allow_session_from_horizontal`'s two call sites, both read on SESSION_COL --
		// identical to RANGE_COL except for this one bit:
		//   * `handleInstrumentButtonPress`'s new-focus tail
		//     (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`):
		//     `MUST_SELECT_RANGE && !allowToBeginSessionFromHorizontalMenu()` -- the bit suppresses the picker
		//     entirely, so a first press onto this column just focuses it.
		//   * `handleItemAction`'s already-focused press: the bit does NOT suppress
		//     the same check here -- permission is read unconditionally, and `MUST_SELECT_RANGE`
		//     still opens the picker, exactly as it would for an ordinary range-dependent column.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		auto* sound = static_cast<SoundInstrument*>(r.song.instrument);
		sound->sourceResources[0].ranges.insertMultiRange(0);
		sound->sourceResources[0].ranges.insertMultiRange(1); // two ranges: MustSelectRange, not Yes
		deluge::edits::recordRanges(*sound, 0); // recorded, as a gesture records them
		(void)r.open(horiz_page);
		r.shell.tick(0);

		r.press(kCrossScreenX, kCrossScreenY, 200); // page 1: RANGE_COL, FILLER_COL, SESSION_COL
		r.press(kKitX, kKitY, 500); // FILLER_COL first, so the MIDI press below is a genuine
		                           // new-focus transition onto SESSION_COL
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(5);

		r.press(kMidiX, kMidiY, 800); // new focus onto SESSION_COL: picker suppressed
		expect(depth_of()).to_equal(0);
		expect(menu_scene().state().walk.range_picker_pending).to_be_false();
		expect(static_cast<int>(menu_scene().state().columns[0].focused)).to_equal(6);

		r.press(kMidiX, kMidiY, 1100); // already focused: permission checked unconditionally
		expect(depth_of()).to_equal(1);
		expect(menu_scene().state().walk.range_picker_pending).to_be_true();
	});

	it("LEDs: SYNTH/KIT/MIDI/CV light the focused column's slots", _ {
		// `HorizontalMenu::updateSelectedMenuItemLED` (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(horiz_page);
		r.shell.tick(0);

		deluge::ui::widgets::core::LedFrame f;
		menu_scene().leds(f);
		expect(led_on(f, ButtonId::Synth)).to_be_true(); // ENUM_COL is focused, column 0
		expect(led_on(f, ButtonId::Kit)).to_be_false();
		expect(led_on(f, ButtonId::Midi)).to_be_false();
		expect(led_on(f, ButtonId::Cv)).to_be_false();
	});

	it("LEDs: SCALE and CROSS_SCREEN light only with more than one page", _ {
		// `HorizontalMenu::renderOLED`'s own two-line LED update
		// (`origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`).
		select_language();
		deluge::base::notify::dirty().drain();
		{
			Rig r;
			(void)r.open(horiz_page); // two pages
			r.shell.tick(0);
			deluge::ui::widgets::core::LedFrame f;
			menu_scene().leds(f);
			expect(led_on(f, ButtonId::Scale)).to_be_true();
			expect(led_on(f, ButtonId::CrossScreen)).to_be_true();
		}
		{
			Rig r;
			(void)r.open(wide_page); // one page, one wide column
			r.shell.tick(0);
			deluge::ui::widgets::core::LedFrame f;
			menu_scene().leds(f);
			expect(led_on(f, ButtonId::Scale)).to_be_false();
			expect(led_on(f, ButtonId::CrossScreen)).to_be_false();
		}
	});

	it("LEDs: a single four-slot value item lights none of SYNTH/KIT/MIDI/CV", _ {
		// `updateSelectedMenuItemLED`'s own single-item exception: `page_items.size() > 1 ||
		// page_items[0]->isSubmenu() || page_items[0]->getOccupiedSlots() < 4` is false here, so
		// `led_states` stays all-false.
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(wide_page);
		r.shell.tick(0);

		deluge::ui::widgets::core::LedFrame f;
		menu_scene().leds(f);
		expect(led_on(f, ButtonId::Synth)).to_be_false();
		expect(led_on(f, ButtonId::Kit)).to_be_false();
		expect(led_on(f, ButtonId::Midi)).to_be_false();
		expect(led_on(f, ButtonId::Cv)).to_be_false();
	});

	it("LEDs: all six off on a vertical page", _ {
		select_language();
		deluge::base::notify::dirty().drain();
		Rig r;
		(void)r.open(vertical_page);
		r.shell.tick(0);

		deluge::ui::widgets::core::LedFrame f;
		menu_scene().leds(f);
		for (ButtonId b : {ButtonId::Synth, ButtonId::Kit, ButtonId::Midi, ButtonId::Cv, ButtonId::CrossScreen,
		                   ButtonId::Scale}) {
			expect(led_on(f, b)).to_be_false();
		}
	});
});
// clang-format on
DELUGE_SPEC(menu_horizontal_controls_spec, menu_horizontal_controls)
