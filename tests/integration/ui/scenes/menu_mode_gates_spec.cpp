/// @file
/// @brief `SoundEditor`'s UI-mode arms under the menu: the keyboard's horizontal turn while one of its notes is
///        held (`SoundEditor::horizontalEncoderAction`), and the UI-mode gates on LEARN, SELECT and BACK
///        (`SoundEditor::buttonAction`).
///
/// The menu is opened on the global guest over a real root, through the entry the firmware uses, and every input
/// arrives through the `Guest` hook the firmware calls. The gestures are staged as the forwarded pads would
/// leave them.

#include "app/composition.h"
#include "app/guest.h"
#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/lane_owner.h"
#include "model/settings/runtime_feature_settings.h"
#include "playback/playback_handler.h"
#include "ports/instrument_clip_view.h"
#include "ports/shell_automation_glue.h"
#include "ports/shell_guest_services.h"
#include "ports/view.h"
#include "processing/sound/sound.h"
#include "support/root_input.h"
#include "support/root_view_is.h"

#include "project/device_settings.h"
#include "project/keyboard_state.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "support/held_gestures.h"
#include "support/shell_drive.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/menu/shortcuts.h"
#include "ui/scenes/registry.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

#include "storage/flash_storage.h"
#include "support/feature_setting.h"
#include "support/global_guest_menu.h"
#include "support/menu_over_root.h"
#include "support/shortcut_layout.h"
#include "support/song_fixture.h"
#include "support/ui_mode_guard.h"

#include <algorithm>
#include <cstdint>
#include <optional>

#include "cppspec.hpp"

#include "support/spec_main.h"

namespace {

namespace menu = deluge::ui::scenes::menu;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace spec = deluge::ui::scenes::spec;
using deluge::ui::scenes::menu_scene;

/// @brief The isomorphic keyboard on @p clip, scrolled to 60 with rows a fourth apart: a turn of 1 makes it 61.
void seat_isomorphic(InstrumentClip* clip) {
	clip->keyboardState.layout = deluge::project::KeyboardLayout::Isomorphic;
	clip->keyboardState.isomorphic.row_interval = 5;
	clip->keyboardState.isomorphic.scroll_offset = 60;
}

/// @brief A record count-in under way for a scope: playback's own fact, no UI mode.
struct CountIn {
	int32_t saved = playbackHandler.ticksLeftInCountIn;
	CountIn() { playbackHandler.ticksLeftInCountIn = 96; }
	~CountIn() { playbackHandler.ticksLeftInCountIn = saved; }
	CountIn(const CountIn&) = delete;
	CountIn& operator=(const CountIn&) = delete;
};

int32_t keyboard_scroll(InstrumentClip* clip) {
	return clip->keyboardState.isomorphic.scroll_offset;
}

/// @brief The LPF page (SHIFT + its frequency's pad) over @p root, on the guest, ticked once.
bool open_lpf_page_over(deluge::ports::view::RootKind root, InstrumentClip* clip) {
	if (!spec::open_shortcut_over(root, clip, 8, 7)) {
		return false;
	}
	deluge::ui::test::root_input::tick();
	return true;
}

/// @brief The Settings node @p node on the guest over the clip view, ticked once.
bool open_settings_node(spec::SongFixture& fx, const menu::Node& node) {
	deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	(void)menu::assign_node_ids(nodes::kAllRoots);
	menu_scene().open(node, spec::menu_context_at(fx, menu::MenuContext::Root::Settings));
	deluge::app::guest().set_initial_scene(
	    deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp, menu::node_id(node)});
	if (!deluge::app::open_guest()) {
		return false;
	}
	deluge::ui::test::root_input::tick();
	return true;
}

/// @brief The MIDI follow CHANNEL list (Settings) on the guest over the clip view: a vertical list at depth 0 whose
///        first row, CHANNEL A, opens a leaf that allows learn (`select_turn_gate_spec.cpp`'s page).
bool open_follow_list(spec::SongFixture& fx) {
	return open_settings_node(fx, nodes::midi_follow_channel);
}

/// @brief A press and release of @p b on the board, and the ticks that act on them.
void tap(deluge::ui::shell::ButtonId b) {
	deluge::ui::test::root_input::button(b, true);
	deluge::ui::test::root_input::button(b, false);
}

uint8_t depth() {
	return menu_scene().state().depth;
}

bool menu_on_guest() {
	for (const deluge::ui::shell::Scene* scene : deluge::app::legacy_app().shell().stack().scenes()) {
		if (scene == &menu_scene()) {
			return true;
		}
	}
	return false;
}

} // namespace

// clang-format off
describe menu_mode_gates_horizontal("the guest's horizontal turn -- the keyboard's arm", $ {
	it("with a keyboard note held, a turn on a horizontal page scrolls the keyboard", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::FeatureSetting horizontal(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
		spec::SongFixture fx = spec::make_synth_song();
		seat_isomorphic(fx.clip);
		expect(open_lpf_page_over(deluge::ui::scenes::root_kind::kKeyboard, fx.clip)).to_be_true();
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		deluge::ui::test::root_input::horizontal(1);
		expect(keyboard_scroll(fx.clip)).to_equal(61);
		// The forward answers with the keyboard's own result, so the guest returns it and does not feed the menu.
		const std::optional<ActionResult> taken = deluge::gui::ui::forwardMenuHorizontal(1, 0);
		expect(taken.has_value()).to_be_true();
		expect(taken.value_or(ActionResult::NOT_DEALT_WITH)).to_equal(ActionResult::DEALT_WITH);
		expect(keyboard_scroll(fx.clip)).to_equal(62);
	});

	it("with no note held, the turn stays with the menu", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::FeatureSetting horizontal(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
		spec::SongFixture fx = spec::make_synth_song();
		seat_isomorphic(fx.clip);
		expect(open_lpf_page_over(deluge::ui::scenes::root_kind::kKeyboard, fx.clip)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		deluge::ui::test::root_input::horizontal(1);
		expect(keyboard_scroll(fx.clip)).to_equal(60);
	});

	it("only the audition alone: with the horizontal encoder's button also held, the turn stays with the menu", _ {
		// `currentUIMode == UI_MODE_AUDITIONING` (`origin/main:src/deluge/gui/ui/ui.h`), an equality.
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::FeatureSetting horizontal(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
		spec::SongFixture fx = spec::make_synth_song();
		seat_isomorphic(fx.clip);
		expect(open_lpf_page_over(deluge::ui::scenes::root_kind::kKeyboard, fx.clip)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::XEncoderHeld});
		deluge::ui::test::root_input::horizontal(1);
		expect(keyboard_scroll(fx.clip)).to_equal(60);
	});

	it("over the clip view an audition leaves the keyboard alone", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::FeatureSetting horizontal(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
		spec::SongFixture fx = spec::make_synth_song();
		seat_isomorphic(fx.clip);
		expect(open_lpf_page_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		deluge::ui::test::root_input::horizontal(1);
		expect(keyboard_scroll(fx.clip)).to_equal(60);
	});
});

describe menu_mode_gates_decimal("the guest's horizontal turn -- a Decimal keeps its horizontal turn", $ {
	it("moves a transpose's cursor a place a detent, clamped at both ends, and a select turn then steps by that place", _ {
		// `Transpose` takes `Decimal::horizontalEncoderAction`; only `Param::horizontalEncoderAction` hands the turn to
		// the root, so the guest feeds this one to the menu.
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)menu::assign_node_ids(nodes::kAllRoots);
		menu_scene().open(nodes::source0_transpose, spec::menu_context_at(fx, menu::MenuContext::Root::Sound));
		deluge::app::guest().set_initial_scene(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp,
		                                                       menu::node_id(nodes::source0_transpose)});
		expect(deluge::app::open_guest()).to_be_true();
		deluge::ui::test::root_input::tick();
		const auto pos = [] { return menu_scene().state().decimal_pos; };
		const auto edit = [] { return menu_scene().state().edit_int; };
		const auto horizontal = [](int32_t detents) {
			deluge::ui::test::root_input::horizontal(detents);
			deluge::ui::test::root_input::tick();
		};
		expect(static_cast<int>(pos())).to_equal(2); // the place a transpose opens on
		for (int i = 0; i < 4; i++) {
			horizontal(1); // right, towards the units: places go down, and stop at 0
		}
		expect(static_cast<int>(pos())).to_equal(0);
		const int32_t before = edit();
		deluge::ui::test::root_input::select(1);
		deluge::ui::test::root_input::tick();
		expect(edit()).to_equal(before + 1);

		int32_t top = 0; // the highest place the range reaches: 10^(place + 1) must not pass its top
		int32_t step = 1;
		const int32_t max = menu::bindings::range(nodes::source0_transpose, menu_scene().menu_context()).max;
		while (step * 10 <= max) {
			step *= 10;
			top++;
		}
		for (int i = 0; i < top + 3; i++) {
			horizontal(-1); // left, away from the units, and stop at the top
		}
		expect(static_cast<int>(pos())).to_equal(top);
		const int32_t at_top = edit();
		deluge::ui::test::root_input::select(1);
		deluge::ui::test::root_input::tick();
		expect(edit()).to_equal(at_top + step);
	});

	it("a turn fed just before a direct close does not reach the next menu opened", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)menu::assign_node_ids(nodes::kAllRoots);
		const auto open_transpose = [&fx] {
			menu_scene().open(nodes::source0_transpose, spec::menu_context_at(fx, menu::MenuContext::Root::Sound));
			deluge::app::guest().set_initial_scene(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp,
			                                                       menu::node_id(nodes::source0_transpose)});
			return deluge::app::open_guest();
		};
		expect(open_transpose()).to_be_true();
		deluge::ui::test::root_input::tick();
		expect(static_cast<int>(menu_scene().state().decimal_pos)).to_equal(2);
		// A turn, then the long-press close before any tick routes it.
		deluge::ui::test::root_input::horizontal(1);
		(void)deluge::app::guest().exit();
		expect(deluge::app::guest().is_open()).to_be_false();

		expect(open_transpose()).to_be_true();
		deluge::ui::test::root_input::tick();
		expect(static_cast<int>(menu_scene().state().decimal_pos)).to_equal(2);
		(void)deluge::app::guest().exit();
	});

	it("a select turn fed just before a long-BACK close is applied to the closing menu, as main applies it at once", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)menu::assign_node_ids(nodes::kAllRoots);
		menu_scene().open(nodes::source0_transpose, spec::menu_context_at(fx, menu::MenuContext::Root::Sound));
		deluge::app::guest().set_initial_scene(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp,
		                                                       menu::node_id(nodes::source0_transpose)});
		expect(deluge::app::open_guest()).to_be_true();
		deluge::ui::test::root_input::tick();
		expect(static_cast<int>(menu_scene().state().decimal_pos)).to_equal(2); // a turn steps one semitone
		auto* sound = deluge::model::effects_owner_of(deluge::model::owner_of(*fx.instrument))->sound;
		const int32_t before = sound->config().sources[0].transpose;
		deluge::ui::test::root_input::select(1);
		(void)deluge::app::guest().exit();
		expect(deluge::app::guest().is_open()).to_be_false();
		expect(sound->config().sources[0].transpose).to_equal(before + 1);
	});

	it("a shortcuts VERSION turn fed just before a long-BACK close is applied whole", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		const uint8_t saved_byte = FlashStorage::shortcutsVersion;
		// Seeded on the current layout so the turn lands on V1.
		FlashStorage::shortcutsVersion = FlashStorage::kShortcutsVersion3;
		expect(open_settings_node(fx, nodes::shortcuts_version)).to_be_true();
		const uint8_t before = FlashStorage::shortcutsVersion;
		expect(static_cast<int>(before)).to_equal(FlashStorage::kShortcutsVersion3);
		deluge::ui::test::root_input::select(-1); // to V1
		(void)deluge::app::guest().exit();
		expect(deluge::app::guest().is_open()).to_be_false();
		// The turn writes flash byte 60, which the menu tables select on and the close then saves.
		expect(static_cast<int>(FlashStorage::shortcutsVersion)).to_equal(FlashStorage::kShortcutsVersion1);
		expect(spec::shortcut_layout()).to_equal(deluge::project::ShortcutsVersion::V1);
		FlashStorage::shortcutsVersion = saved_byte;
	});

	it("a BACK fed just before a long-BACK close closes the menu once", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)menu::assign_node_ids(nodes::kAllRoots);
		menu_scene().open(nodes::sound_root, spec::menu_context_at(fx, menu::MenuContext::Root::Sound));
		deluge::app::guest().set_initial_scene(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp, 0});
		expect(deluge::app::open_guest()).to_be_true();
		deluge::ui::test::root_input::tick();
		static int closes = 0;
		closes = 0;
		const deluge::app::Guest::CloseHook saved = deluge::app::Guest::close_hook();
		deluge::app::Guest::set_close_hook([](uint32_t now_ms, bool popups_stay) {
			closes++;
			deluge::gui::ui::handOffGuestOverlays(now_ms, popups_stay);
		});
		// The BACK at the root closes the menu when it is routed; the long press then has nothing left to close.
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Back, true);
		{
			deluge::test::ShellDrive::run(500); // past the shell's long-BACK hold
		}
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Back, false);
		deluge::app::Guest::set_close_hook(saved);
		expect(closes).to_equal(1);
		expect(deluge::app::guest().is_open()).to_be_false();
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kInstrumentClip)).to_be_true();
	});

	it("a Shift + pad fed before a teardown that skips the close does not jump the next menu opened", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)menu::assign_node_ids(nodes::kAllRoots);
		const auto open_transpose = [&fx] {
			menu_scene().open(nodes::source0_transpose, spec::menu_context_at(fx, menu::MenuContext::Root::Sound));
			deluge::app::guest().set_initial_scene(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp,
			                                                       menu::node_id(nodes::source0_transpose)});
			return deluge::app::open_guest();
		};
		expect(open_transpose()).to_be_true();
		deluge::ui::test::root_input::tick();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, true);
		deluge::ui::test::root_input::tick();
		deluge::ui::test::root_input::pad(9, 7, 64); // HPF frequency's shortcut, queued
		deluge::app::take_down_uis();                          // a song load takes every UI down with no close
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);

		expect(open_transpose()).to_be_true();
		deluge::ui::test::root_input::tick();
		deluge::ui::test::root_input::tick();
		expect(menu_scene().focused_value()).to_equal(&nodes::source0_transpose);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, false);
		deluge::ui::test::root_input::pad(9, 7, 0);
		(void)deluge::app::guest().exit();
	});

	it("nor does one fed before a teardown that skips the close: the next open starts with nothing pending", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)menu::assign_node_ids(nodes::kAllRoots);
		const auto open_transpose = [&fx] {
			menu_scene().open(nodes::source0_transpose, spec::menu_context_at(fx, menu::MenuContext::Root::Sound));
			deluge::app::guest().set_initial_scene(deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp,
			                                                       menu::node_id(nodes::source0_transpose)});
			return deluge::app::open_guest();
		};
		expect(open_transpose()).to_be_true();
		deluge::ui::test::root_input::tick();
		deluge::ui::test::root_input::horizontal(1);
		deluge::app::take_down_uis(); // a song load takes every UI down with no close
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);

		expect(open_transpose()).to_be_true();
		deluge::ui::test::root_input::tick();
		expect(static_cast<int>(menu_scene().state().decimal_pos)).to_equal(2);
		(void)deluge::app::guest().exit();
	});
});

describe menu_mode_gates_buttons("the board's buttons under the menu -- SoundEditor::buttonAction's UI-mode gates", $ {
	it("LEARN with a note auditioning enters no learn mode", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_lpf_page_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, true);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().learn_mode()).to_be_false();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, false);
		deluge::ui::test::root_input::tick();
	});

	it("LEARN with no UI mode enters learn mode", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_lpf_page_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, true);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().learn_mode()).to_be_true();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, false);
		deluge::ui::test::root_input::tick();
	});

	it("SHIFT + LEARN with a note auditioning forgets nothing", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_lpf_page_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip)).to_be_true();
		const std::optional<deluge::project::OwnerParamTarget> target = menu_scene().learn_target();
		expect(target.has_value()).to_be_true();
		if (!target) {
			return;
		}
		const menu::MenuContext& ctx = menu_scene().menu_context();
		expect(ctx.ports.learn->learn(*target, deluge::project::MidiCommand{.channel_or_zone = 18, .note_or_cc = 20},
		                              std::nullopt))
		    .to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, true);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, true);
		deluge::ui::test::root_input::tick();
		expect(ctx.model->mappings.find(*target)).not_().to_be_null();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, false);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, false);
		deluge::ui::test::root_input::tick();
	});

	it("SHIFT + LEARN with a shortcut pad held still unlearns: a pad fed to the menu sets no UI mode on main", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_lpf_page_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip)).to_be_true();
		const std::optional<deluge::project::OwnerParamTarget> target = menu_scene().learn_target();
		expect(target.has_value()).to_be_true();
		if (!target) {
			return;
		}
		const menu::MenuContext& ctx = menu_scene().menu_context();
		expect(ctx.ports.learn->learn(*target, deluge::project::MidiCommand{.channel_or_zone = 18, .note_or_cc = 20},
		                              std::nullopt))
		    .to_be_true();
		deluge::ui::scenes::spec::stage({});
		spec::ShiftHeld shift_held; // legacy's side of the Shift the shortcut pad's gate reads
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, true);
		deluge::ui::test::root_input::pad(8, 7, 127);
		deluge::ui::test::root_input::tick();
		// Precondition: the pad reached the shell, so the stand-in would see it held.
		expect(std::ranges::any_of(deluge::app::legacy_app().shell().lowering().held_pads().cols,
		                           [](uint32_t col) { return col != 0; }))
		    .to_be_true();
		expect(deluge::ports::view::none_held()).to_be_true();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, true);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().menu_context().model->mappings.find(*target)).to_be_null();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, false);
		deluge::ui::test::root_input::pad(8, 7, 0);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, false);
		deluge::ui::test::root_input::tick();
	});

	it("SELECT with the horizontal encoder's button held does not enter the row", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::XEncoderHeld});
		tap(deluge::ui::shell::ButtonId::SelectEnc);
		expect(depth()).to_equal(uint8_t{0});
		deluge::ui::scenes::spec::stage({});
		tap(deluge::ui::shell::ButtonId::SelectEnc);
		expect(depth()).to_equal(uint8_t{1});
	});

	it("BACK below the root with the horizontal encoder's button held stays", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		tap(deluge::ui::shell::ButtonId::SelectEnc);
		expect(depth()).to_equal(uint8_t{1});
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::XEncoderHeld});
		tap(deluge::ui::shell::ButtonId::Back);
		expect(depth()).to_equal(uint8_t{1});
		deluge::ui::scenes::spec::stage({});
		tap(deluge::ui::shell::ButtonId::Back);
		expect(depth()).to_equal(uint8_t{0});
	});

	it("BACK at the root with the horizontal encoder's button held leaves the menu open", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::XEncoderHeld});
		tap(deluge::ui::shell::ButtonId::Back);
		expect(menu_on_guest()).to_be_true();
		deluge::ui::scenes::spec::stage({});
		tap(deluge::ui::shell::ButtonId::Back);
		expect(menu_on_guest()).to_be_false();
	});

	it("two listed modes at once are not one of them: BACK below the root stays", _ {
		// Legacy compares `currentUIMode ==` (`origin/main:src/deluge/gui/ui/ui.h`) each of the five; auditioning with
		// notes pressed is neither.
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		tap(deluge::ui::shell::ButtonId::SelectEnc);
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::NotesHeld});
		tap(deluge::ui::shell::ButtonId::Back);
		expect(depth()).to_equal(uint8_t{1});
	});

	it("BACK below the root in learn mode stays: legacy's UI_MODE_MIDI_LEARN is not among the five", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		tap(deluge::ui::shell::ButtonId::SelectEnc); // CHANNEL A's own screen, which allows learn
		expect(depth()).to_equal(uint8_t{1});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, true);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().learn_mode()).to_be_true();
		tap(deluge::ui::shell::ButtonId::Back);
		expect(depth()).to_equal(uint8_t{1});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, false);
		deluge::ui::test::root_input::tick();
	});

	it("a BACK the mode refuses is not the menu's below the root: it owns no BACK, and tapping it goes nowhere", _ {
		// `owned_input` drops the BACK claim in a refused mode, so the press reaches `handle()` (which swallows it) and
		// not a render that would go up; with the mode clear the same BACK is claimed.
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		tap(deluge::ui::shell::ButtonId::SelectEnc);
		expect(depth()).to_equal(uint8_t{1});
		const auto back = deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button,
		                                             .on = true,
		                                             .button = deluge::ui::shell::ButtonId::Back};
		deluge::ui::scenes::spec::stage({});
		expect(menu_scene().owns(back)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::NotesHeld});
		expect(menu_scene().owns(back)).to_be_false();
	});

	it("BACK, SELECT, LEARN and a select turn do nothing during a record count-in, as main's count-in mode refused them", _ {
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_equal(true);
		const auto back = deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button,
		                                             .on = true,
		                                             .button = deluge::ui::shell::ButtonId::Back};
		deluge::ui::scenes::spec::stage({});
		const CountIn count_in;
		expect(menu_scene().owns(back)).to_equal(false, "BACK");
		const int32_t before = menu_scene().state().list[depth()].cursor;
		deluge::ui::test::root_input::select(1);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().state().list[depth()].cursor).to_equal(before, "the select turn");
		tap(deluge::ui::shell::ButtonId::SelectEnc);
		expect(depth()).to_equal(uint8_t{0}, "SELECT's press");
	});

	it("a select turn still moves the list in a mode that refuses SELECT's press", _ {
		// The turn's gate is `selectEncoderUIModes`, a range test: auditioning with notes pressed passes it.
		spec::GlobalGuestGuard guest_guard;
		spec::UiStackGuard ui_guard;
		spec::UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::NotesHeld});
		tap(deluge::ui::shell::ButtonId::Back); // refused; sets the menu's gates for this mode
		const int32_t before = menu_scene().state().list[depth()].cursor;
		deluge::ui::test::root_input::select(1);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().state().list[depth()].cursor).to_equal(before + 1);
	});
});
// clang-format on

DELUGE_SPEC(menu_mode_gates_spec, menu_mode_gates_horizontal, menu_mode_gates_decimal, menu_mode_gates_buttons)
