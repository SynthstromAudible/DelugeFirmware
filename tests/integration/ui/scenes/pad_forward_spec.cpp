/// @file
/// @brief Where a pad the menu claims no part of goes (`MenuScene::hand_on`): `SoundEditor::padAction`'s root switch
///        (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) and its tail, and the menu's pad gestures around it.
///
/// The switch is pinned as a property: the scene `hand_on` names over each root scene, with the menu opened on a bare
/// node (`open_menu_node`) or on the global guest's own stack where the note modes need it there. What a decision
/// does is driven through the board's pads with the root's scene at the bottom of the shared stack: the menu closing,
/// the firmware version page's diagnostics, the root's own pads.

#include "app/composition.h"
#include "app/hosts.h"
#include "app/root_view.h"
#include "app/ui_host.h"
#include "board_layout.hpp"
#include "gui/l10n/strings.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/param_selection.h"
#include "model/settings/runtime_feature_settings.h"
#include "plugin/types/param.h"
#include "ports/drum_selection.h"
#include "ports/menu_view_of.h"
#include "ports/note_edit_seam.h"
#include "ports/shell_automation_glue.h"
#include "ports/shell_guest_services.h"
#include "ports/shell_pad_forward.h"
#include "ports/view.h"
#include "processing/sound/sound_drum.h"
#include "support/grid_redraws.h"
#include "support/root_view_is.h"
#include "support/shell_drive.h"
#include "support/shell_frame.h"
#include "ui/shell/profile.h"

#include "app/guest.h"         // deluge::app::guest()
#include "definitions_cxx.hpp" // kDisplayWidth
#include "model/edits/setting_edit.h"
#include "ports/automation_view.h"
#include "ports/instrument_clip_view.h"
#include "processing/sound/sound_instrument.h"
#include "project/topology/ids.h"
#include "serialization/value.h"
#include "support/held_gestures.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/browser/browser_kind.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/performance/performance_scene.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "extern.h" // picFirmwareVersion
#include "memory/heaps.h"
#include "modulation/params/param.h" // params::Kind, LOCAL_LPF_FREQ, UNPATCHED_BASS -- the param nodes
#include "processing/engines/audio_engine.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/marker/marker_scene.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/groups.h"
#include "ui/scenes/menu/nodes/multi_range.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_master.h"
#include "ui/scenes/menu/nodes/sound_osc.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/recorder/recorder_scene.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/scenes/save/save_scene.h"
#include "ui/scenes/slicing/slicer_scene.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h" // SceneKind

#include "support/global_guest_menu.h"
#include "support/menu_over_root.h"
#include "support/popup_capture.h"
#include "support/root_input.h"
#include "support/song_fixture.h"

#include "support/printers/color_printer.h"
#include "synth/modulation/cable.h" // CableTarget -- a cable's id in the automation view's numbering
#include "ui/views/grid/note_keyboard.h"
#include "util/sound_menu_open.h"

#include "ui/scenes/session/session_scene.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

using namespace deluge::ui::scenes;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace params = deluge::modulation::params;
using deluge::ui::scenes::spec::GlobalGuestGuard;
using deluge::ui::scenes::spec::open_menu_on_global_guest_at;
using deluge::ui::scenes::spec::open_shortcut_over;
using deluge::ui::scenes::spec::open_shortcut_over_automation;
using deluge::ui::scenes::spec::ShiftHeld;
using deluge::ui::scenes::spec::UiStackGuard;
namespace root_input = deluge::ui::test::root_input;

namespace {

/// @brief SAVE pressed and let go on the board with SHIFT held.
void shift_save() {
	deluge::ui::scenes::spec::ShiftHeld shift;
	deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Save, true);
	deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Save, false);
}

/// @brief Whether @p button's LED is lit on the board once the shell has ticked.
bool led_on(deluge::ui::shell::ButtonId button) {
	deluge::ui::scenes::spec::tick_shell();
	return deluge::ui::scenes::spec::led_lit(button);
}

/// The vibrato page's cable, LFO 1 onto pitch, in the automation view's numbering: the cable's descriptor word.
constexpr int32_t kVibratoCableId = static_cast<int32_t>(
    deluge::synth::CableTarget::depth_of(params::LOCAL_PITCH_ADJUST, PatchSource::LfoGlobal1).word);

/// @brief Open a real `MenuScene` at `nodes::root_song` on the global guest's OWN scene stack --
///        `menu_actions_spec.cpp`'s `open_global_guest`, narrowed to the one root this file needs.
///
/// `root_song` needs no clip (the view names none: `menuViewOf(nullptr)`), so this needs nothing
/// from `spec::SongFixture` but the `Song&` itself -- unlike `sound_root`, which the spec fixture
/// resolves a clip and instrument for.
///
/// No `deluge::app::open_guest` here, deliberately, matching `open_global_guest`'s own note: this only needs the menu
/// on the guest's *scene* stack, not the guest open -- the root view for the one example that calls this is
/// seated separately, with `deluge::app::seat_root`.
bool open_menu_on_global_guest(Song& song) {
	const MenuContext ctx = spec::ctx_of(song, deluge::gui::menuViewOf(nullptr), 0, false,
	                                     /*session_or_arranger_root=*/true, /*session_view_root=*/true,
	                                     /*kit_global_fx=*/false);
	static const Node* const roots[] = {&nodes::root_song};
	(void)menu::assign_node_ids(roots);
	menu_scene().open(nodes::root_song, ctx);
	deluge::app::guest().set_initial_scene(SceneId{SceneKind::FirstApp, menu::node_id(nodes::root_song)});
	return deluge::app::guest().opened();
}

/// @brief `open_shortcut_over` with the instrument clip root opened first, so its scene holds the clip under the menu.
bool open_shortcut_over_clip(InstrumentClip* clip, int32_t x, int32_t y) {
	root_input::open();
	return spec::open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, clip, x, y);
}

using deluge::ui::shell::Scene;

/// @brief The scene the menu hands the pad at (@p x, @p y), pressed at @p velocity or let go at 0, over @p root.
Scene* pad_taker(Scene& root, int32_t x, int32_t y, int32_t velocity) {
	return menu_scene().hand_on(deluge::app::pad_event(x, y, velocity), &root);
}
Scene* scene_of(Scene& scene) {
	return &scene;
}
Scene& keyboard_root() {
	return keyboard::keyboard_scene();
}
Scene& clip_root() {
	return instrument_clip::instrument_clip_scene();
}
Scene& automation_root() {
	return automation::automation_scene();
}
Scene& performance_root() {
	return performance::performance_scene();
}
/// The session view: a root no arm names.
Scene& session_root() {
	return session::session_scene();
}
Scene* the_menu() {
	return &menu_scene();
}
/// @brief Whether the menu is on the guest's stack.
bool menu_stacked() {
	for (const Scene* scene : deluge::app::legacy_app().shell().stack().scenes()) {
		if (scene == the_menu()) {
			return true;
		}
	}
	return false;
}

/// @brief `open_menu_on_global_guest`, at @p node over @p clip rather than at the song's root, the clip view beneath.
bool open_node_on_global_guest(Song& song, InstrumentClip* clip, const Node& node) {
	const MenuContext ctx =
	    spec::ctx_of(song, deluge::gui::menuViewOf(clip), 0, false, /*session_or_arranger_root=*/false,
		             /*session_view_root=*/false, /*kit_global_fx=*/false);
	const Node* const roots[] = {&node};
	(void)menu::assign_node_ids(roots);
	menu_scene().open(node, ctx);
	// Over the clip view, as the device always has a root beneath a menu.
	deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	deluge::app::guest().set_initial_scene(SceneId{SceneKind::FirstApp, menu::node_id(node)});
	return deluge::app::open_guest();
}

/// @brief `menu_scene_spec.cpp`'s `Rig::open`, narrowed to a bare node rather than a root: the
///        four `menuShowsAutomationParam` examples below need `menu_scene().focused()` to answer a
///        specific node, not a working menu tree, so this skips `assign_node_ids` and the shell
///        stack entirely -- none of them asks `Scene::grid_pad_claim()` of these nodes.
void open_menu_node(Song& song, InstrumentClip* clip, const Node& node) {
	const MenuContext ctx =
	    spec::ctx_of(song, deluge::gui::menuViewOf(clip), 0, false, /*session_or_arranger_root=*/false,
		             /*session_view_root=*/false, /*kit_global_fx=*/false);
	menu_scene().open(node, ctx);
}

/// @brief A `Kind::Toggle` leaf: `bind.param` stays default-constructed (`ParamRef{}`, invalid), so
///        this is "a node with no param binding" for the sidebar example.
bool g_toggle_state = false;
constexpr Node no_param_node = menu::toggle_item(
    static_cast<uint16_t>(deluge::l10n::String::STRING_FOR_ENABLED),
    [](const MenuContext&) { return static_cast<int32_t>(g_toggle_state); },
    [](const MenuContext&, int32_t v) { g_toggle_state = v != 0; });

/// @brief An ordinary patched param -- `bindings_spec.cpp`'s `lpf_freq_node`. Used both as the
///        "matches" node (paired with a clip set to the same kind/index) and the "does not match"
///        one (paired with a clip left at its default `Kind::NONE` / `kNoParamID`, or explicitly
///        set to a different param).
constexpr Node param_node = menu::param(
    static_cast<uint16_t>(deluge::l10n::String::STRING_FOR_FREQUENCY),
    deluge::ui::scenes::menu::sound_param(deluge::plugin::ParamId{static_cast<uint32_t>(params::LOCAL_LPF_FREQ)}));

} // namespace

// clang-format off
describe pad_forward("MenuScene::hand_on -- where SoundEditor::padAction sends a pad the menu leaves", $ {
	// `SoundEditor::padAction`'s root switch and its tail (`origin/main:src/deluge/gui/ui/sound_editor.cpp`): which
	// scene the menu hands a pad it claims no part of, over each root. The root takes it; the menu keeps it to close
	// on (or, on the firmware version page, to show a diagnostic); or it goes nowhere.

	it("hands every pad to the keyboard root, press and release", _ {
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		open_menu_node(*fx.song, fx.clip, no_param_node);
		expect(pad_taker(keyboard_root(), 3, 4, 64)).to_equal(scene_of(keyboard_root()));
		expect(pad_taker(keyboard_root(), kDisplayWidth + 1, 4, 0)).to_equal(scene_of(keyboard_root()));
	});

	it("hands the clip root its audition column, and closes on a main-grid press", _ {
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		open_menu_node(*fx.song, fx.clip, no_param_node);
		deluge::ui::scenes::spec::stage({});
		expect(pad_taker(clip_root(), kDisplayWidth + 1, 4, 64)).to_equal(scene_of(clip_root()));
		expect(pad_taker(clip_root(), 3, 4, 64)).to_equal(the_menu());
	});

	it("hands every pad to the performance root", _ {
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		open_menu_node(*fx.song, fx.clip, no_param_node);
		expect(pad_taker(performance_root(), 3, 4, 64)).to_equal(scene_of(performance_root()));
	});

	it("closes on a press with no UI mode on, and hands a release or a press under a UI mode nowhere", _ {
		// The tail's `currentUIMode == UI_MODE_NONE && on` (`origin/main:src/deluge/gui/ui/ui.h`). Load-bearing: a
		// swallowed release leaves legacy's audition state latched after a handed audition-column press.
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		open_menu_node(*fx.song, fx.clip, no_param_node);
		deluge::ui::scenes::spec::stage({});
		expect(pad_taker(session_root(), 3, 4, 64)).to_equal(the_menu());
		expect(pad_taker(session_root(), 3, 4, 0)).to_be_null();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		expect(pad_taker(session_root(), 3, 4, 64)).to_be_null();
		deluge::ui::scenes::spec::stage({});
	});

	it("pops up the diagnostic each firmware version pad names, and stays open", _ {
		// The tail's firmware-version arm: (13, 7), (14, 7) and (15, 7) pop up the PIC version, the voice count and the
		// internal memory's size, without falling to `exitCompletely()`.
		UiStackGuard ui_guard;
		GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_node_on_global_guest(*fx.song, fx.clip, nodes::firmware_version)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		deluge::ui::scenes::spec::PopupCapture popups;
		const auto popped = [&popups](int32_t x) {
			deluge::base::notify::Notice n;
			while (deluge::base::notify::notices().pop(n)) {} // what was queued before
			popups.clear();
			deluge::ui::test::root_input::pad(x, 7, 64);
			deluge::ui::test::root_input::pad(x, 7, 0);
			return popups.seen();
		};
		const auto popup = [](int64_t number) { return std::vector<std::string>{"popup: " + std::to_string(number)}; };
		expect(popped(15)).to_equal(popup(deluge::memory::sram_size()));
		expect(popped(14)).to_equal(popup(AudioEngine::getNumVoices() + AudioEngine::getNumAudio()));
		expect(popped(13)).to_equal(popup(picFirmwareVersion));
		expect(menu_stacked()).to_be_true();
		expect(menu_scene().focused()).to_equal(&nodes::firmware_version);

		// Control: a pad the carve-out does not name closes the menu.
		deluge::ui::test::root_input::pad(12, 7, 64);
		deluge::ui::test::root_input::tick();
		expect(menu_stacked()).to_be_false();
	});

	it("closes on the three diagnostic pads when another page is focused", _ {
		// The carve-out is keyed on the page, not on the coordinate alone.
		UiStackGuard ui_guard;
		GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_node_on_global_guest(*fx.song, fx.clip, no_param_node)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		deluge::ui::test::root_input::pad(15, 7, 64);
		deluge::ui::test::root_input::tick();
		expect(menu_stacked()).to_be_false();
	});

	// ---- the note modes (`SoundEditor::padAction` in `origin/main:src/deluge/gui/ui/sound_editor.cpp`)
	// ----------------------------------------------

	it("under the note editor over the clip root, hands a main-grid pad to the clip and closes on a sidebar pad", _ {
		// The note arm tests neither `on` nor `currentUIMode` (`origin/main:src/deluge/gui/ui/ui.h`), and its exit is
		// unconditional -- so a release and a UI mode take the same arms, and the audition column is the note arm's,
		// not the audition column arm's.
		UiStackGuard ui_guard;
		GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, MenuContext::Root::NoteEditor)).to_be_true();
		deluge::ui::scenes::spec::stage({});

		expect(pad_taker(clip_root(), 3, 4, 64)).to_equal(scene_of(clip_root()));
		expect(pad_taker(clip_root(), kDisplayWidth - 1, 7, 0)).to_equal(scene_of(clip_root()));
		expect(pad_taker(clip_root(), kDisplayWidth, 4, 64)).to_equal(the_menu());
		expect(pad_taker(clip_root(), kDisplayWidth + 1, 4, 64)).to_equal(the_menu());
		expect(pad_taker(clip_root(), kDisplayWidth, 4, 0)).to_equal(the_menu());
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		expect(pad_taker(clip_root(), kDisplayWidth + 1, 2, 64)).to_equal(the_menu());
		deluge::ui::scenes::spec::stage({});
	});

	it("under the note-row editor over the clip root, hands every pad to the clip", _ {
		// No coordinate, `on` or mode test: the clip decides.
		UiStackGuard ui_guard;
		GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, MenuContext::Root::NoteRowEditor)).to_be_true();
		deluge::ui::scenes::spec::stage({});

		for (const auto& [x, v] : {std::pair{3, 64}, std::pair{kDisplayWidth, 64}, std::pair{kDisplayWidth + 1, 64},
		                           std::pair{3, 0}}) {
			expect(pad_taker(clip_root(), x, 4, v)).to_equal(scene_of(clip_root()));
		}
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		expect(pad_taker(clip_root(), 3, 4, 64)).to_equal(scene_of(clip_root()));
		deluge::ui::scenes::spec::stage({});
	});

	it("takes the note arms only while the menu is on the guest's stack", _ {
		// The same menu, root and clip, with the menu off the stack: `menu_context().root` still reads `NoteEditor`;
		// the arms must not.
		UiStackGuard ui_guard;
		GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, MenuContext::Root::NoteEditor)).to_be_true();
		expect(deluge::app::legacy_app().shell().stack().remove(SceneKind::FirstApp)).to_be_true();
		expect(menu_scene().menu_context().root).to_equal(MenuContext::Root::NoteEditor);
		deluge::ui::scenes::spec::stage({});

		expect(pad_taker(clip_root(), 3, 4, 64)).to_equal(the_menu()); // the tail
		expect(pad_taker(clip_root(), kDisplayWidth + 1, 4, 64)).to_equal(scene_of(clip_root()));
	});

	it("keeps the note arms inside the clip root's case: another root takes its own arm", _ {
		UiStackGuard ui_guard;
		GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_menu_on_global_guest_at(fx, MenuContext::Root::NoteRowEditor)).to_be_true();
		deluge::ui::scenes::spec::stage({});

		expect(pad_taker(keyboard_root(), 3, 4, 64)).to_equal(scene_of(keyboard_root()));
		expect(pad_taker(performance_root(), 3, 4, 64)).to_equal(scene_of(performance_root()));
		expect(pad_taker(session_root(), 3, 4, 64)).to_equal(the_menu());
	});

	it("through the guest, leaves the note editor open on a main-grid pad and closes it on a sidebar pad", _ {
		UiStackGuard ui_guard;
		GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_synth_song();
		root_input::open(); // the clip root's scene, under the menu
		expect(open_menu_on_global_guest_at(fx, MenuContext::Root::NoteEditor)).to_be_true();
		deluge::ui::scenes::spec::stage({});

		deluge::ui::test::root_input::pad(3, 4, 64);
		deluge::ui::test::root_input::pad(3, 4, 0);
		root_input::tick();
		expect(menu_stacked()).to_be_true();

		deluge::ui::test::root_input::pad(kDisplayWidth, 4, 64);
		deluge::ui::test::root_input::tick();
		expect(menu_stacked()).to_be_false();
	});

	it("hands a sidebar pad to the automation root whatever the param", _ {
		// `SoundEditor::handleAutomationViewPadAction`: `(x >= kDisplayWidth) || editingParamInAutomationView`.
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		open_menu_node(*fx.song, fx.clip, no_param_node);
		expect(pad_taker(automation_root(), kDisplayWidth, 2, 64)).to_equal(scene_of(automation_root()));
	});

	it("hands a main-grid pad to the automation root only while the menu edits the param it shows", _ {
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		open_menu_node(*fx.song, fx.clip, param_node);
		deluge::ui::scenes::spec::stage({});

		fx.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_LPF_FREQ);
		expect(pad_taker(automation_root(), 3, 2, 64)).to_equal(scene_of(automation_root()));
		fx.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::UnpatchedSound, params::UNPATCHED_BASS);
		expect(pad_taker(automation_root(), 3, 2, 64)).to_equal(the_menu());
	});

	it("reads a horizontal page's focused column and a cable's page as the param they edit", _ {
		// `getCurrentMenuItem()->getParamKind()` answers for a horizontal page's focused column
		// (`Submenu::getParamKind`), and a cable's kind is `PATCH_CABLE` with its descriptor word as id.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		fx.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_LPF_FREQ);
		expect(open_shortcut_over_automation(fx.clip, 8, 7)).to_be_true();
		expect(menu_scene().focused()).to_equal(&nodes::filters_group);
		deluge::ui::scenes::spec::stage({});
		expect(pad_taker(automation_root(), 3, 2, 64)).to_equal(scene_of(automation_root()));

		GlobalGuestGuard::empty_guest_stack();
		fx.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::PatchCable, kVibratoCableId);
		expect(open_shortcut_over_automation(fx.clip, 6, 2)).to_be_true();
		expect(menu_scene().focused_value()).to_equal(&nodes::vibrato);
		expect(pad_taker(automation_root(), 3, 2, 64)).to_equal(scene_of(automation_root()));

		fx.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::PatchCable, static_cast<int32_t>(
		    deluge::synth::CableTarget::depth_of(params::LOCAL_PITCH_ADJUST, PatchSource::LfoGlobal2).word));
		expect(pad_taker(automation_root(), 3, 2, 64)).to_equal(the_menu());
	});

	it("leaves Shift + (0,6) and (0,7) to the automation root on its param, and closes on them off it", _ {
		// `SoundEditor::potentialShortcutPadAction` exempts the interpolation and pad-selection pads from the
		// shortcuts while the automation view is the root; on the view's param they reach the view, off it the tail.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		fx.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::Patched, params::LOCAL_LPF_FREQ);
		expect(open_shortcut_over_automation(fx.clip, 8, 7)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		ShiftHeld shift;
		expect(pad_taker(automation_root(), 0, 6, 64)).to_equal(scene_of(automation_root()));
		deluge::ui::test::root_input::pad(0, 6, 64);
		deluge::ui::test::root_input::pad(0, 6, 0);
		deluge::ui::test::root_input::pad(0, 7, 64);
		deluge::ui::test::root_input::pad(0, 7, 0);
		deluge::ui::test::root_input::tick();
		expect(menu_stacked()).to_be_true();
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq);

		fx.clip->selectedParam = deluge::bridge::pluginParamOf(params::Kind::UnpatchedSound, params::UNPATCHED_BASS);
		deluge::ui::test::root_input::pad(0, 6, 64);
		deluge::ui::test::root_input::tick();
		expect(menu_stacked()).to_be_false();
	});

	it("still claims Shift + (0,6) as a shortcut over any other root", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		ShiftHeld shift;
		deluge::ui::test::root_input::pad(0, 6, 64);
		deluge::ui::test::root_input::tick();
		expect(menu_stacked()).to_be_true();
	});

	it("closes the menu on a mute pad over the clip root with SHIFT held and no UI mode", _ {
		// `potentialShortcutPadAction` declines a sidebar pad, the clip arm takes only the audition column, so the mute
		// column reaches the tail.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		ShiftHeld shift;
		deluge::ui::test::root_input::pad(kDisplayWidth, 2, 64);
		deluge::ui::test::root_input::tick();
		expect(menu_stacked()).to_be_false();
	});

	it("does not read a null clip's param", _ {
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
		open_menu_node(*fx.song, fx.clip, param_node);
		fx.song->setCurrentClip(nullptr);
		deluge::ui::scenes::spec::stage({});
		expect(pad_taker(automation_root(), 3, 2, 64)).to_equal(the_menu());
	});

	it("takes SAVE under the menu as the sound editor's arm: Shift deletes the picker's range, a plain press saves", _ {
		// `SoundEditor::buttonAction`'s SAVE arm (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), through the
		// guest's `forwardMenuSaveButton`: only with no UI mode up and an instrument clip's view at the root.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		auto* sound = static_cast<SoundInstrument*>(fx.instrument);
		deluge::edits::settingFor(*sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
		for (int32_t i = 0; i < 3; i++) {
			(void)sound->sourceResources[0].ranges.insertMultiRange(i);
		}
		sound->sourceResources[0].ranges.getElement(0)->topNote = 40;
		sound->sourceResources[0].ranges.getElement(1)->topNote = 60;
		sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		// BROWSE, OSC1's file selector: range-dependent, so on a source of several ranges the picker opens first.
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 0, 5)).to_be_true();
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);

		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning}); // under a UI mode SAVE does nothing, and is still the menu's
		shift_save();
		expect(static_cast<int32_t>(std::ssize(sound->sourceResources[0].ranges))).to_equal(3);
		deluge::ui::scenes::spec::stage({});
		shift_save();
		expect(static_cast<int32_t>(std::ssize(sound->sourceResources[0].ranges))).to_equal(2);

		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Save, true);
		// The save browser over the menu, on the synth preset's row.
		auto& stack = deluge::app::legacy_app().shell().stack();
		expect(stack.input_top().kind()).to_equal(deluge::ui::scenes::save::kSaveSceneKind);
		std::optional<deluge::ui::shell::SceneId> save_id;
		for (size_t i = 0; i < stack.depth(); ++i) {
			if (stack.scenes()[i] == &stack.input_top()) {
				save_id = stack.id_at(i);
			}
		}
		expect(save_id.has_value()).to_be_true();
		expect(save_id.value_or(deluge::ui::shell::SceneId{}).arg)
		    .to_equal(std::to_underlying(deluge::ui::scenes::save::SaveTarget::Synth));
	});

	it("swaps the clip view and the keyboard screen under the menu on KEYBOARD, and lights KEYBOARD", _ {
		// `SoundEditor::buttonAction`'s KEYBOARD arm: on a press with no UI mode, over an instrument clip's view.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		fx.clip->onAutomationClipView = false;
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		deluge::ui::scenes::spec::stage({});
deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kKeyboard});
		expect(led_on(deluge::ui::shell::ButtonId::Keyboard)).to_be_true();
		expect(std::to_underlying(menu_scene().menu_context().root_view)).to_equal(std::to_underlying(deluge::ui::scenes::menu::RootView::Keyboard)); // the root facts were re-read
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, false); // the release changes nothing
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kKeyboard});
deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		expect(led_on(deluge::ui::shell::ButtonId::Keyboard)).to_be_false();
		expect(deluge::app::legacy_app().shell().stack().depth()).to_be_greater_than(0u); // the menu stays open throughout
	});

	it("takes KEYBOARD from the keyboard screen back to the automation view when the clip was on it", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		fx.clip->onAutomationClipView = true;
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kKeyboard, fx.clip, 8, 7)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		fx.clip->onAutomationClipView = false;
	});

	it("swallows KEYBOARD under the menu with a UI mode up, and leaves the root", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Keyboard, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		deluge::ui::scenes::spec::stage({});
	});

	it("leaves the menu for the session view on SESSION, or for the arranger when a clip instance was entered", _ {
		// `SoundEditor::buttonAction`'s SESSION_VIEW arm: `exitCompletely()`, then `changeRootUI`.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		fx.song->persistentView.lastClipInstanceEnteredStartPos = -1;
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		const bool open = deluge::app::open_guest() || deluge::app::guest().is_open();
		expect(open).to_be_true("deluge::app::guest() neither opened nor was open");
		deluge::ui::scenes::spec::stage({});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Session, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
		expect(deluge::app::guest().is_open()).to_be_false();
		// The menu closed now, not at the next tick: the session's scene is all the shell holds, its root.
		expect(deluge::app::legacy_app().shell().stack().depth()).to_equal(1u);
		expect(deluge::app::legacy_app().shell().stack().top().kind()).to_equal(deluge::ui::scenes::session::kSessionSceneKind);

		GlobalGuestGuard::empty_guest_stack();
		fx.song->persistentView.lastClipInstanceEnteredStartPos = 0;
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Session, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
		fx.song->persistentView.lastClipInstanceEnteredStartPos = -1;
	});

	it("refuses SESSION with a UI mode up, except the note-row editor's own audition", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		fx.song->persistentView.lastClipInstanceEnteredStartPos = -1;
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Session, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		expect(deluge::app::guest().is_open()).to_be_true();
		deluge::ui::scenes::spec::stage({});

		GlobalGuestGuard::empty_guest_stack();
		deluge::app::take_down_uis();
		// the row the editor holds, and nothing else
		deluge::ports::note_edit::audition_press(0, deluge::project::ClipId{fx.clip->id()}, std::nullopt, std::nullopt);
		expect(spec::open_note_mode_over_clip_view(fx, MenuContext::Root::NoteRowEditor)).to_be_true();
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning)).to_be_true("the editor's row");
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Session, true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
		// `exitCompletely` exits the note-row editor before its close, which ends the row's audition: the guest's own
		// close (`closeNow`), not a bare removal of the menu.
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning)).to_be_false();
		deluge::ui::scenes::spec::stage({});
	});

	it("holds fill on SYNC-SCALING under the menu when its action is Fill, on the press and the release", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		const uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::SyncScalingAction);
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();

		runtimeFeatureSettings.set(RuntimeFeatureSettingType::SyncScalingAction,
		                           RuntimeFeatureStateSyncScalingAction::SyncScaling);
		expect(deluge::gui::ui::forwardMenuViewButton(deluge::ui::shell::ButtonId::SyncScaling, true).has_value()).to_be_false();
		expect(fx.song->runtimeView.fillModeActive).to_be_false();

		runtimeFeatureSettings.set(RuntimeFeatureSettingType::SyncScalingAction,
		                           RuntimeFeatureStateSyncScalingAction::Fill);
deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::SyncScaling, true);
		expect(fx.song->runtimeView.fillModeActive).to_be_true();
		// The LED is the global controls' declaration from the fill (global_controls_spec), not a legacy write.
deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::SyncScaling, false);
		expect(fx.song->runtimeView.fillModeActive).to_be_false();
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::SyncScalingAction, saved);
	});

	it("leaves KEYBOARD, SESSION and SYNC-SCALING to a scene over the menu", _ {
		// Legacy's arms are `SoundEditor`'s, reached only while it is the current UI: under a browser it opened they
		// are the browser's. With nothing taking input but the menu, `menuTakesInput` is what is false here.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		deluge::ui::scenes::spec::stage({});
		expect(deluge::gui::ui::forwardMenuViewButton(deluge::ui::shell::ButtonId::Keyboard, true).has_value()).to_be_false();
		expect(deluge::gui::ui::forwardMenuViewButton(deluge::ui::shell::ButtonId::Session, true).has_value()).to_be_false();
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
	});

	it("opens the shortcut gate on shift or on an audition over the clip view, and swallows outside its two modes", _ {
		// `potentialShortcutPadAction`: without shift, only `deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning)` over the instrument
		// clip view; past that, only within {AUDITIONING, HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR}, else `DEALT_WITH`.
		using deluge::gui::ui::ShortcutPadGate;
		using deluge::gui::ui::shortcutPadGate;
		UiStackGuard ui_guard;
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		deluge::ui::scenes::spec::stage({});
		expect(shortcutPadGate(false)).to_equal(ShortcutPadGate::Forward);
		expect(shortcutPadGate(true)).to_equal(ShortcutPadGate::Shift);
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		expect(shortcutPadGate(false)).to_equal(ShortcutPadGate::Audition);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		expect(shortcutPadGate(false)).to_equal(ShortcutPadGate::Forward);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kAutomation);
		expect(shortcutPadGate(false)).to_equal(ShortcutPadGate::Forward);
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::AffectEntireHeld});
		expect(shortcutPadGate(true)).to_equal(ShortcutPadGate::Shift);
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
		expect(shortcutPadGate(true)).to_equal(ShortcutPadGate::Swallow);
		deluge::ui::scenes::spec::stage({});
	});

	it("claims an audition-held main-grid press over the clip view, and the menu jumps on it", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		root_input::open(); // the clip root's scene, under the menu: the audition gate is the clip root's
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 2, 0)).to_be_true(); // OSC1 level: any page but the filters
		deluge::ui::test::root_input::tick();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		deluge::ui::test::root_input::pad(8, 7, 64);
		deluge::ui::test::root_input::pad(8, 7, 0);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().focused_value()).to_equal(&nodes::lpf_freq); // the menu's, not handed on
		deluge::ui::scenes::spec::stage({});
	});

	it("swallows a shift-held main-grid press under the menu while notes are pressed", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 2, 0)).to_be_true();
		deluge::ui::test::root_input::tick();
		const Node* before = menu_scene().focused_value();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
		ShiftHeld shift;
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, true); // the guest's shell holds SHIFT too
		deluge::ui::test::root_input::pad(8, 7, 64);
		deluge::ui::test::root_input::tick();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Shift, false);
		expect(menu_stacked()).to_be_true();
		expect(menu_scene().focused_value()).to_equal(before);
		deluge::ui::scenes::spec::stage({});
	});

	it("opens the note-row editor on PLAY DIRECTION from the open menu on audition + the sequence-direction pad", _ {
		// `potentialShortcutPadAction`'s special case: an instrument clip, OLED, HorizontalMenus on, one row auditioning.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_shortcut_over_clip(fx.clip, 8, 7)).to_be_true();
		deluge::app::legacy_app().shell().tick(1);
		root_input::pad(kDisplayWidth + 1, 3, 64);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning)).to_be_true();
		expect(deluge::ports::note_edit::auditioned_count()).to_equal(uint8_t{1});
		root_input::pad(4, 7, 64);
		expect(menu_scene().menu_context().root).to_equal(MenuContext::Root::NoteRowEditor);
		expect(menu_scene().focused_value()).to_equal(&nodes::sequence_direction);
		expect(deluge::app::legacy_app().shell().stack().depth()).to_equal(2u); // the opened root and one menu: re-rooted, not stacked twice
		expect(deluge::app::guest().is_open()).to_be_true();
		root_input::pad(4, 7, 0);
		root_input::pad(kDisplayWidth + 1, 3, 0);
	});

	it("jumps rather than entering the note-row editor when two rows audition", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_shortcut_over_clip(fx.clip, 8, 7)).to_be_true();
		deluge::app::legacy_app().shell().tick(1);
		root_input::pad(kDisplayWidth + 1, 3, 64);
		root_input::pad(kDisplayWidth + 1, 4, 64);
		root_input::pad(4, 7, 64);
		expect(menu_scene().menu_context().root).to_equal(MenuContext::Root::Sound);
		expect(menu_scene().focused_value()).to_equal(&nodes::sequence_direction);
		root_input::pad(4, 7, 0);
		root_input::pad(kDisplayWidth + 1, 3, 0);
		root_input::pad(kDisplayWidth + 1, 4, 0);
	});

	it("keeps the kit's selected drum while the menu scene is current, as while the sound editor is", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_kit_song();
		auto* a = spec::add_drum<SoundDrum>(fx);
		auto* b = spec::add_drum<SoundDrum>(fx);
		auto* kit = static_cast<Kit*>(fx.instrument);
		kit->select_drum(a);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		deluge::ports::select_drum(b, false); // no menu: the selection moves
		expect(kit->selected_drum()).to_equal(b);
		kit->select_drum(a);
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		expect(deluge::gui::ui::menuCurrent()).to_be_true();
		deluge::ports::select_drum(b, false);
		expect(kit->selected_drum()).to_equal(a);
	});

	it("freezes the selection under exactly the scenes that stand in for main's three UIs", _ {
		// `setSelectedDrum`'s `currentUI != &sampleBrowser && != &sampleMarkerEditor && != &renameDrumUI`.
		namespace browser = deluge::ui::scenes::browser;
		namespace rename = deluge::ui::scenes::rename;
		const auto id = [](auto e) { return static_cast<uint16_t>(e); };
		const auto drumSelectionFrozenBy = [](SceneKind kind, uint16_t which) {
			return deluge::gui::ui::drumSelectionFrozenBy(static_cast<uint8_t>(kind), which);
		};
		expect(drumSelectionFrozenBy(browser::kBrowserSceneKind, id(browser::BrowserId::Sample))).to_be_true();
		expect(drumSelectionFrozenBy(browser::kBrowserSceneKind, id(browser::BrowserId::DxSyx))).to_be_false();
		expect(drumSelectionFrozenBy(browser::kBrowserSceneKind, id(browser::BrowserId::MidiDeviceDefinition)))
		    .to_be_false();
		expect(drumSelectionFrozenBy(deluge::ui::scenes::marker::kMarkerSceneKind, 0)).to_be_true();
		expect(drumSelectionFrozenBy(rename::kRenameSceneKind, id(rename::TargetId::Drum))).to_be_true();
		expect(drumSelectionFrozenBy(rename::kRenameSceneKind, id(rename::TargetId::Clip))).to_be_false();
		expect(drumSelectionFrozenBy(rename::kRenameSceneKind, id(rename::TargetId::Output))).to_be_false();
		expect(drumSelectionFrozenBy(deluge::ui::scenes::slicing::kSlicerSceneKind, 0)).to_be_false();
		expect(drumSelectionFrozenBy(deluge::ui::scenes::recorder::kRecorderSceneKind, 0)).to_be_false();
		expect(drumSelectionFrozenBy(deluge::ui::shell::SceneKind::FirstApp, 0)).to_be_false();
	});

	it("keeps the kit's selected drum while the drum rename scene is over the menu, and not under a clip rename", _ {
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_kit_song();
		auto* a = spec::add_drum<SoundDrum>(fx);
		auto* b = spec::add_drum<SoundDrum>(fx);
		auto* kit = static_cast<Kit*>(fx.instrument);
		fx.clip->affectEntire = false;
		kit->select_drum(a);
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true();
		namespace rename = deluge::ui::scenes::rename;
		rename::rename_scene().open(menu_scene().menu_context());
		expect(deluge::app::legacy_app().shell().stack().push(
		           SceneId{rename::kRenameSceneKind, static_cast<uint16_t>(rename::TargetId::Drum)}))
		    .to_be_true();
		expect(deluge::gui::ui::menuCurrent()).to_be_false();
		deluge::ports::select_drum(b, false);
		expect(kit->selected_drum()).to_equal(a);

		deluge::app::legacy_app().shell().stack().pop(deluge::ui::shell::SceneKind::Null);
		rename::rename_scene().open(menu_scene().menu_context());
		expect(deluge::app::legacy_app().shell().stack().push(
		           SceneId{rename::kRenameSceneKind, static_cast<uint16_t>(rename::TargetId::Clip)}))
		    .to_be_true();
		deluge::ports::select_drum(b, false);
		expect(kit->selected_drum()).to_equal(b);
	});

	it("on a kit row's item that uses it, AFFECT ENTIRE holds; elsewhere it toggles the clip's affect-entire", _ {
		// `SoundEditor::buttonAction`'s AFFECT_ENTIRE arm: the hold mode on `editingKitRow() && usesAffectEntire()`,
		// otherwise the clip minder's `buttonAction`.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_kit_song();
		auto* a = spec::add_drum<SoundDrum>(fx);
		(void)spec::add_drum<SoundDrum>(fx);
		static_cast<Kit*>(fx.instrument)->select_drum(a);
		fx.clip->affectEntire = false;
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 8, 7)).to_be_true(); // the row's FILTER page
		deluge::ui::test::root_input::tick();
		deluge::ui::scenes::spec::stage({});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::AffectEntire, true);
		expect(deluge::ports::view::held_only(deluge::ui::shell::Gesture::AffectEntireHeld)).to_be_true();
		expect(menu::bindings::writes_whole_kit(menu_scene().menu_context())).to_be_true();
		expect(fx.clip->affectEntire).to_be_false();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::AffectEntire, false);
		expect(deluge::ports::view::none_held()).to_be_true();
		expect(menu::bindings::writes_whole_kit(menu_scene().menu_context())).to_be_false();
		// The hold starts only with no UI mode up
		// (`currentUIMode == UI_MODE_NONE` (`origin/main:src/deluge/gui/ui/ui.h`)).
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::AffectEntire, true);
		expect(menu::bindings::writes_whole_kit(menu_scene().menu_context())).to_be_false();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::AffectEntire, false);
		deluge::ui::scenes::spec::stage({});

		GlobalGuestGuard::empty_guest_stack();
		deluge::app::take_down_uis();
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 2, 0)).to_be_true(); // the OSC page; walk up to the root
		menu_scene().open(nodes::root_drum, menu_scene().menu_context());
		deluge::ui::test::root_input::tick();
		expect(menu_scene().takes_affect_entire()).to_be_false();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::AffectEntire, true);
		expect(fx.clip->affectEntire).to_be_true();
		expect(menu_scene().menu_context().affect_entire).to_be_true();
		expect(deluge::ports::view::none_held()).to_be_true();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::AffectEntire, false);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::AffectEntire, true);
		expect(fx.clip->affectEntire).to_be_false();
	});

	it("re-renders the clip view's sidebar on every screen change, as beginScreen does", _ {
		// `SoundEditor::beginScreen` -> `possibleChangeToCurrentRangeDisplay`: the sidebar redraws on each new screen,
		// which is when a kit's selected-drum pad goes dark under affect-entire (`drawAuditionSquare`).
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kInstrumentClip, fx.clip, 2, 0)).to_be_true();
		deluge::ui::test::root_input::tick();
		deluge::gui::ui::refreshShellRangeDisplay();
		(void)deluge::ui::scenes::spec::take_grid_redraws();
		deluge::gui::ui::refreshShellRangeDisplay(); // the same screen: nothing
		expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_false();
		menu_scene().open(nodes::sound_root, menu_scene().menu_context());
		deluge::ui::test::root_input::tick();
		deluge::gui::ui::refreshShellRangeDisplay(); // a new screen: the sidebar
		expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_true();
	});

	it("selects the played note's range under the picker, highlights the range's notes, and re-renders the root", _ {
		// `InstrumentClipView::potentiallyUpdateMultiRangeMenu` -> `noteOnToChangeRange`, `drawAuditionSquare`'s
		// selecting-ranges test (`isUntransposedNoteWithinRange`), and `possibleChangeToCurrentRangeDisplay`, each
		// asking the guest when the menu is up.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		auto* sound = static_cast<SoundInstrument*>(fx.instrument);
		deluge::edits::settingFor(*sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
		for (int32_t i = 0; i < 3; i++) {
			(void)sound->sourceResources[0].ranges.insertMultiRange(i);
		}
		const int32_t row0 = fx.clip->getYNoteFromYDisplay(0, fx.song) + sound->getTranspose();
		// Row 0's note and the one above it; two more; the rest (the clip's rows step through its scale).
		sound->sourceResources[0].ranges.getElement(0)->topNote = static_cast<int16_t>(row0 + 1);
		sound->sourceResources[0].ranges.getElement(1)->topNote = static_cast<int16_t>(row0 + 3);
		sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		expect(deluge::gui::ui::rangeDependentMenuOpen()).to_be_false(); // no menu: legacy's own answer
		expect(open_shortcut_over_clip(fx.clip, 0, 5)).to_be_true();
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		deluge::app::legacy_app().shell().tick(1);
		expect(deluge::gui::ui::rangePickerOpen()).to_be_true();
		expect(deluge::gui::ui::rangeDependentMenuOpen()).to_be_true();
		expect(static_cast<int>(menu_scene().menu_context().range_index)).to_equal(1);
		deluge::ui::scenes::spec::stage({});
		(void)deluge::ui::scenes::spec::take_grid_redraws();
		deluge::gui::ui::refreshShellRangeDisplay(); // the range is new to the root: a sidebar render
		expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_true();
		(void)deluge::ui::scenes::spec::take_grid_redraws();
		deluge::gui::ui::refreshShellRangeDisplay(); // unchanged: none
		expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_false();
		{
			// The same range, on the oscillator's page, which is not range-dependent: the highlight goes.
			const deluge::ui::scenes::menu::MenuContext ctx = menu_scene().menu_context();
			menu_scene().open(nodes::source0, ctx);
			deluge::app::legacy_app().shell().tick(1);
			expect(deluge::gui::ui::rangeDependentMenuOpen()).to_be_false();
			deluge::gui::ui::refreshShellRangeDisplay();
			expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_true();
			(void)deluge::ui::scenes::spec::take_grid_redraws();
			menu_scene().open(nodes::multi_range, ctx);
			deluge::app::legacy_app().shell().tick(1);
			deluge::gui::ui::refreshShellRangeDisplay(); // and comes back
			expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_true();
			// `MenuItem::isRangeDependent` (`origin/main:src/deluge/gui/menu_item/menu_item.h`) is true for the
			// transposes and the loop points only. The file selector and the recorder open their own scene over the
			// menu, and the range shows while that scene is up, as the clip view's sidebar shows it under main's
			// sample browser and audio recorder (`InstrumentClipView::renderSidebar`).
			for (const Node* item : {&nodes::file0_selector, &nodes::sample0_recorder}) {
				menu_scene().open(*item, ctx);
				deluge::app::legacy_app().shell().tick(1);
				expect(&deluge::app::legacy_app().shell().stack().input_top()).not_().to_equal(&menu_scene());
				expect(deluge::gui::ui::rangeDependentMenuOpen()).to_be_true();
				deluge::app::legacy_app().shell().stack().pop();
				expect(&deluge::app::legacy_app().shell().stack().input_top()).to_equal(&menu_scene());
			}
			for (const Node* item : {&nodes::source0_transpose, &nodes::sample0_start, &nodes::sample0_end}) {
				menu_scene().open(*item, ctx);
				deluge::app::legacy_app().shell().tick(1);
				expect(deluge::gui::ui::rangeDependentMenuOpen()).to_be_true();
			}
			menu_scene().open(nodes::multi_range, ctx);
			deluge::app::legacy_app().shell().tick(1);
			deluge::gui::ui::refreshShellRangeDisplay();
			(void)deluge::ui::scenes::spec::take_grid_redraws();
		}
		{
			// A range deleted under the same index: the root re-renders, as `deletePress` has it do.
			(void)deluge::ui::scenes::spec::take_grid_redraws();
			deluge::gui::ui::refreshShellRangeDisplay();
			expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_false();
			const int32_t before = menu_scene().menu_context().range_index;
			sound->deleteMultiRange(0, 2);
			deluge::edits::recordRanges(*sound, 0);
			expect(static_cast<int32_t>(menu_scene().menu_context().range_index)).to_equal(before);
			deluge::gui::ui::refreshShellRangeDisplay();
			expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_true();
			(void)sound->sourceResources[0].ranges.insertMultiRange(2);
			sound->sourceResources[0].ranges.getElement(1)->topNote = static_cast<int16_t>(row0 + 3);
			sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
			deluge::edits::recordRanges(*sound, 0);
			deluge::gui::ui::refreshShellRangeDisplay();
			(void)deluge::ui::scenes::spec::take_grid_redraws();
		}
		{
			// An edge moved under the same range and count: `MultiRange::selectEncoderAction`'s edge arm re-renders the
			// keyboard only, so the clip view's sidebar keeps its highlight.
			const int32_t top = sound->sourceResources[0].ranges.getElement(1)->topNote;
			sound->sourceResources[0].ranges.getElement(1)->topNote = static_cast<int16_t>(top + 1);
			deluge::edits::recordRanges(*sound, 0);
			deluge::gui::ui::refreshShellRangeDisplay();
			expect(deluge::ui::scenes::spec::take_grid_redraws().sidebar).to_be_false();
			sound->sourceResources[0].ranges.getElement(1)->topNote = static_cast<int16_t>(top);
			deluge::edits::recordRanges(*sound, 0);
			deluge::gui::ui::refreshShellRangeDisplay();
			(void)deluge::ui::scenes::spec::take_grid_redraws();
		}

		// The clip view's own audition pad, as the menu hands it on.
		(void)deluge::base::notify::dirty().drain(deluge::base::notify::DirtyConsumer::Shell);
		{
			deluge::test::ShellDrive::queue_pad(kDisplayWidth + 1, 5, 64); // an audition note in range 2
			deluge::test::ShellDrive::pass();
		}
		root_input::tick(); // the tick that sounds the note
		// The note arrives between the guest's ticks: the picker has moved and the shell owes a frame for it.
		expect(static_cast<int>(menu_scene().menu_context().range_index)).to_equal(2);
		expect(deluge::app::legacy_app().shell().next_wake().has_value()).to_equal(true);
		root_input::pad(kDisplayWidth + 1, 5, 0);
		deluge::app::legacy_app().shell().tick(2);
		expect(static_cast<int>(menu_scene().menu_context().range_index)).to_equal(2);
		{
			// `drawAuditionSquare`'s selecting-ranges arm: +30 on the audition squares whose notes are in the range.
			std::array<std::array<Color, kDisplayWidth + kSideBarWidth>, kDisplayHeight> image{};
			deluge::ui::scenes::spec::shell_pads(image);
			expect(image[3][kDisplayWidth + 1]).to_equal(Color{30, 30, 30}); // in range 2
			expect(image[1][kDisplayWidth + 1]).to_equal(Color{0, 0, 0});    // in range 1
		}
		expect(deluge::gui::ui::noteWithinCurrentRange(fx.clip->getYNoteFromYDisplay(6, fx.song))).to_be_true();
		expect(deluge::gui::ui::noteWithinCurrentRange(fx.clip->getYNoteFromYDisplay(1, fx.song))).to_be_false();

		root_input::pad(kDisplayWidth + 1, 0, 64); // and one in range 0
		root_input::pad(kDisplayWidth + 1, 0, 0);
		deluge::app::legacy_app().shell().tick(3);
		expect(static_cast<int>(menu_scene().menu_context().range_index)).to_equal(0);
		expect(deluge::gui::ui::noteWithinCurrentRange(fx.clip->getYNoteFromYDisplay(0, fx.song))).to_be_true();
		expect(deluge::gui::ui::noteWithinCurrentRange(fx.clip->getYNoteFromYDisplay(1, fx.song))).to_be_false();

		// `scrollVertical_potentiallySwitchOnAuditionedNotes`: scrolling with row 0 held sounds its new note, which moves
		// the picker too.
		root_input::pad(kDisplayWidth + 1, 0, 64);
		root_input::vertical(4);
		deluge::app::legacy_app().shell().tick(4);
		expect(static_cast<int>(menu_scene().menu_context().range_index)).to_equal(2);
		root_input::pad(kDisplayWidth + 1, 0, 0);
	});

	it("selects a keyboard note's range under the picker and highlights the range on the isomorphic keyboard", _ {
		// `KeyboardScreen::updateActiveNotes`' `noteOnToChangeRange` arm and `KeyboardLayoutIsomorphic::renderPads`'
		// +35, each asking the guest when the menu is up over the keyboard.
		GlobalGuestGuard guest_guard;
		UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		auto* sound = static_cast<SoundInstrument*>(fx.instrument);
		deluge::edits::settingFor(*sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
		for (int32_t i = 0; i < 2; i++) {
			(void)sound->sourceResources[0].ranges.insertMultiRange(i);
		}
		sound->sourceResources[0].ranges.getElement(0)->topNote = 59; // below middle C
		sound->sourceResources[0].ranges.getElement(1)->topNote = 32767;
		deluge::edits::recordRanges(*sound, 0);
		fx.clip->onKeyboardScreen = true;
		// The pads with no menu up: nothing highlighted, so every lit difference later is the +35.
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		(void)deluge::app::open_root_view(deluge::ui::scenes::root_kind::kKeyboard); // the scene opens with the view, as `deluge::app::change_root` opens it
		const deluge::ui::views::grid::NoteKeyboardPads plain =
		    deluge::ui::scenes::keyboard::keyboard_scene().transition_pads();
		expect(open_shortcut_over(deluge::ui::scenes::root_kind::kKeyboard, fx.clip, 0, 5)).to_be_true();
		expect(menu_scene().focused()).to_equal(&nodes::multi_range);
		deluge::ui::test::root_input::tick();
		deluge::ui::scenes::spec::stage({});
		const int32_t start = static_cast<int32_t>(menu_scene().menu_context().range_index);

		// The pad whose note is lowest on the keyboard, then its range's other half.
		int32_t pressed = -1;
		for (int32_t y = 0; y < kDisplayHeight && pressed < 0; y++) {
			for (int32_t x = 0; x < kDisplayWidth && pressed < 0; x++) {
				deluge::ui::test::root_input::pad(x, y, 64);
				deluge::ui::test::root_input::pad(x, y, 0);
				deluge::app::legacy_app().shell().tick(static_cast<uint32_t>(2 + y * kDisplayWidth + x));
				if (static_cast<int32_t>(menu_scene().menu_context().range_index) != start) {
					pressed = y * kDisplayWidth + x;
				}
			}
		}
		to_be_at_least(expect(pressed), 0); // some pad's note fell in the other range, and moved the picker
		const int32_t now = static_cast<int32_t>(menu_scene().menu_context().range_index);

		const deluge::ui::views::grid::NoteKeyboardPads image =
		    deluge::ui::scenes::keyboard::keyboard_scene().transition_pads();
		int32_t brighter = 0;
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			for (int32_t x = 0; x < kDisplayWidth; x++) {
				brighter += image.colour[x][y].r > plain.colour[x][y].r ? 1 : 0;
			}
		}
		expect(brighter).to_be_greater_than(0);
		expect(now).not_().to_equal(start);

		// An edge moved: `MultiRange::selectEncoderAction`'s edge arm re-renders the keyboard.
		deluge::gui::ui::refreshShellRangeDisplay();
		(void)deluge::ui::scenes::spec::take_grid_redraws();
		sound->sourceResources[0].ranges.getElement(0)->topNote = 60;
		deluge::edits::recordRanges(*sound, 0);
		deluge::gui::ui::refreshShellRangeDisplay();
		expect(deluge::ui::scenes::spec::take_grid_redraws().main_pads).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(pad_forward_spec, pad_forward)
