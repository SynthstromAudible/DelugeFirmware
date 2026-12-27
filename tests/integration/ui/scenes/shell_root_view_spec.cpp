/// @file
/// @brief `ShellRootView`, a legacy root view whose body is a scene, over the firmware's one shell: the scene is the
///        root of the shared stack, a menu the guest opens over it goes on top and closes back to it, and the input
///        the menu leaves reaches the root scene.
///
/// The instance here is the firmware's one root view, `shellRootView`, hosting each root scene in turn.

// Before the audio clip rig, which brings in cppspec and its `context` macro.
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/button.h"
#include "hid/display/oled.h"
#include "hid/encoder_input.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "host/chains/params.h"
#include "io/midi/midi_transpose.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/take_facts.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "ports/automation_facts.h"
#include "ports/engine_host.h"
#include "ports/host_ports.h"
#include "ports/keyboard_facts.h"
#include "ports/knob_focus.h"
#include "ports/note_edit_seam.h"
#include "ports/root_views.h"
#include "ports/view.h"
#include "ports/view_leds.h"
#include "processing/engines/audio_engine.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "storage/flash_storage.h"
#include "storage/load/instrument_load.h"
#include "support/arranger_rig.h"
#include "support/automation_rig.h"
#include "support/held_gestures.h"
#include "support/keyboard_rig.h"
#include "support/menu_context.h"
#include "support/root_view_is.h"
#include "support/scene_steps.h"
#include "support/session_rig.h"
#include "support/session_song.h"
#include "support/shell_reach.h"
#include "support/slicer_host_open.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/scenes/slicing/slicer_scene.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/mode_column.h"
#include "unit/ui/widgets/support/frames.h"
#include "util/menu_entry.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <etl/string.h>
#include <format>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_steps.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/view_leds.h"

#include <span>

#include "support/audio_clip_rig.h"
#include "support/spec_main.h"

import deluge.music.core;

#include "cppspec.hpp"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace menu = deluge::ui::scenes::menu;
using deluge::gui::ui::shellRuntime;
using deluge::ui::scenes::performance::default_layout;
using deluge::ui::scenes::performance::kPerformanceSceneKind;
using deluge::ui::scenes::performance::performance_scene;

void setUIForLoadedSong(Song* song);
void setUIForNewSong(Song* song);

namespace {

/// @brief Which of the menu's note modes owns note edits, as `inNoteEditor()` / `inNoteRowEditor()` answer.
enum class MenuNoteMode : uint8_t { None, NoteEditor, NoteRowEditor };

/// @return The note mode the note-edit owner says is on.
MenuNoteMode note_mode() {
	return deluge::ports::note_edit::note_editor_open()       ? MenuNoteMode::NoteEditor
	       : deluge::ports::note_edit::note_row_editor_open() ? MenuNoteMode::NoteRowEditor
	                                                          : MenuNoteMode::None;
}

/// @brief The host's half of the root views' steps, counting the audio clip view's focus.
class CountingRootSteps final : public deluge::ui::scenes::bind::RootSteps {
public:
	int audio_clip_focuses = 0;

	void session_focus(bool /*clip_held*/) override {}
	void session_frame() override {}
	void arranger_focus(bool /*instance_held*/) override {}
	void arranger_frame_begin(bool /*song_screen_rendered*/) override {}
	void arranger_tempo_readout(bool /*holding_instance_alone*/) override {}
	void keyboard_focus() override {}
	void audio_clip_focus() override { ++audio_clip_focuses; }
};

/// @brief The runtime's stack, emptied and its root host forgotten, whichever way an example ends; the legacy UI
///        stack put back to nothing open; the guest's timer unset.
struct Guard {
	Guard(const Guard&) = delete;
	Guard& operator=(const Guard&) = delete;
	Guard() = default;
	~Guard() {
		nullifyUIs();
		shellRuntime().shell().stack().reset();
		deluge::gui::ui::ShellRuntime::cancelWake();
	}
};

/// @brief The root's routine as the device runs it: the automation view's tick (its scene runs the arranger's frame
///        in its arrangement context), or the arranger's graphics routine.
void root_tick() {
	if (deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kAutomation)) {
		(void)deluge::gui::ui::shellRootView.timerCallback();
	}
	else {
		deluge::gui::ui::shellRootView.graphicsRoutine();
	}
}

/// @brief Seat the audio clip view as the root and open it.
bool open_root(Rig& r) {
	r.seed(Sentinel{});
	seat_root(deluge::ui::scenes::root_kind::kAudioClip);
	return deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kAudioClip);
}

/// @brief Open the song's menu on the guest over the root view, as legacy's `openUI` does.
bool open_menu_over(Rig& r) {
	static const menu::Node* const roots[] = {&menu::nodes::root_song};
	(void)menu::assign_node_ids(roots);
	deluge::ui::scenes::menu_scene().open(
	    menu::nodes::root_song,
	    deluge::ui::scenes::spec::ctx_of(*r.f.song, deluge::gui::menuViewOf(r.f.clip), 0, false, false, false, false));
	shellHostUI.setInitialScene(SceneId{SceneKind::FirstApp, menu::node_id(menu::nodes::root_song)});
	return openUI(&shellHostUI);
}

deluge::ui::shell::SceneStack& stack() {
	return shellRuntime().shell().stack();
}

} // namespace

// clang-format off
describe shell_root_view_spec_body("gui::ui::ShellRootView over the shared shell", $ {
	it("opens its scene as the root of the shared shell, on the current clip, and runs the View half of its focus", _ {
		Guard guard;
		Rig r;
		CountingRootSteps steps;
		const deluge::ui::scenes::bind::Ports* const kept = audio_clip_scene().ports();
		deluge::ui::scenes::bind::Ports ports = kept != nullptr ? *kept : deluge::ui::scenes::bind::Ports{};
		ports.root_steps = &steps;
		audio_clip_scene().set_ports(&ports);
		expect(open_root(r)).to_be_true();
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(deluge::ui::scenes::audio_clip::kAudioClipSceneKind);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAudioClip});
		expect(steps.audio_clip_focuses).to_equal(1);
		audio_clip_scene().set_ports(kept);
	});

	it("keeps its scene under a menu the guest opens over it, and the guest closes back to it", _ {
		Guard guard;
		Rig r;
		expect(open_root(r)).to_be_true();
		expect(open_menu_over(r)).to_be_true();
		expect(getCurrentUI() == &shellHostUI).to_equal(true);
		expect(stack().depth()).to_equal(size_t{2});
		expect(stack().root()->kind()).to_equal(deluge::ui::scenes::audio_clip::kAudioClipSceneKind);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		shellHostUI.closeNow();
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(deluge::ui::scenes::audio_clip::kAudioClipSceneKind);
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kAudioClip)).to_be_true();
	});

	it("closes the guest when the menu goes and only the root scene is left", _ {
		Guard guard;
		Rig r;
		expect(open_root(r)).to_be_true();
		expect(open_menu_over(r)).to_be_true();
		// A long BACK takes the menu off; nothing above the root takes input any more.
		(void)shellHostUI.exitUI();
		expect(isUIOpen(&shellHostUI)).to_equal(false);
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(deluge::ui::scenes::audio_clip::kAudioClipSceneKind);
	});

	it("leaves the guest only the menu's pad regions while the menu is open, and the root's when it is not", _ {
		Guard guard;
		Rig r;
		expect(open_root(r)).to_be_true();
		const deluge::ui::shell::PadRegions root_only = shellRuntime().surfaces().owned_regions();
		expect(root_only == audio_clip_scene().pad_regions()).to_equal(true);
		expect(open_menu_over(r)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions() == deluge::ui::scenes::menu_scene().pad_regions()).to_equal(true);
		shellHostUI.closeNow();
		expect(shellRuntime().surfaces().owned_regions() == root_only).to_equal(true);
	});

	it("hands input the menu passes down to the root scene alone, and stays under the menu", _ {
		Guard guard;
		Rig r;
		expect(open_root(r)).to_be_true();
		expect(open_menu_over(r)).to_be_true();
		// A button the guest hands on to the root view (`rootViewButtonAction`), which is not the current UI: X held
		// reaches the scene, whose mode word shows it, and the menu stays on top.
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::X_ENC, true);
		expect(audio_clip_scene().ui_mode()).to_equal(deluge::ui::scenes::audio_clip::kUiModeHoldingHorizontalEncoder);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		expect(getCurrentUI() == &shellHostUI).to_equal(true);
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::X_ENC, false);
		expect(audio_clip_scene().ui_mode()).to_equal(deluge::ui::scenes::audio_clip::kUiModeNone);
	});

	it("answers the legacy view's own traits: a clip screen with the clip's knobs, no triplets", _ {
		Guard guard;
		Rig r;
		expect(open_root(r)).to_be_true();
		expect(deluge::gui::ui::shellRootView.toClipMinder()).not_().to_be_null();
		expect(rootUIIsClipMinderScreen()).to_be_true();
		expect(deluge::gui::ui::shellRootView.getUIModControllableContext()).to_equal(UIModControllableContext::CLIP);
		expect(deluge::gui::ui::shellRootView.supportsTriplets()).to_be_false();
		expect(deluge::gui::ui::shellRootView.getUIType()).to_equal(UIType::AUDIO_CLIP);
	});

	it("binds its scene to the current clip again when its focus comes back on another", _ {
		Guard guard;
		Rig r;
		expect(open_root(r)).to_be_true();
		const std::optional<deluge::project::ClipAddress> shown = audio_clip_scene().clip();
		expect(shown.has_value()).to_be_true();
		// Undo returns to the view on another clip through `focusRegained`, not `opened`.
		audio_clip_scene().open(std::nullopt, &r.f.song->project);
		deluge::gui::ui::shellRootView.focusRegained();
		expect(audio_clip_scene().clip() == shown).to_equal(true);
	});

	it("answers the root scene's greyout while it is the current UI, and leaves it to the menu over it", _ {
		Guard guard;
		Rig r;
		const uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShortcutOverlay);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay,
		                           static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::MenuAndClip));
		expect(open_root(r)).to_be_true();
		uint32_t cols = 0;
		uint32_t rows = 0;
		expect(deluge::gui::ui::shellRootView.getGreyoutColsAndRows(&cols, &rows)).to_be_false();
		// SHIFT through the view's own feed: the overview greys every column.
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SHIFT, true);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(audio_clip_scene().overview_shown()).to_be_true();
		expect(deluge::gui::ui::shellRootView.getGreyoutColsAndRows(&cols, &rows)).to_be_true();
		expect(cols).to_equal(0xFFFFFFFFu);
		expect(rows).to_equal(0u);
		// With the menu over it, the view is not the current UI and answers nothing.
		expect(open_menu_over(r)).to_be_true();
		expect(deluge::gui::ui::shellRootView.getGreyoutColsAndRows(&cols, &rows)).to_be_false();
		shellHostUI.closeNow();
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SHIFT, false);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay, saved);
	});

	it("loses its root scene, and its root host, when the UIs are taken down for a new song", _ {
		Guard guard;
		Rig r;
		expect(open_root(r)).to_be_true();
		shellHostUI.uisTakenDown();
		expect(stack().depth()).to_equal(size_t{0});
		expect(shellRuntime().rootHost() == nullptr).to_equal(true);
	});
});
// clang-format on

/// @brief A layout file that arrives late: pending until `arrive`, then the layout it was given.
struct LateLayouts final : deluge::ui::scenes::bind::PerformanceLayouts {
	deluge::ui::scenes::bind::PerformanceLayout layout{};
	bool arrived = false;
	bool absent = false; ///< the card has no layout file: the read ends Absent at the first poll
	int requests = 0;
	void request_read() override { requests++; }
	[[nodiscard]] deluge::ui::scenes::bind::LayoutRead poll(deluge::ui::scenes::bind::PerformanceLayout& out) override {
		if (absent) {
			return deluge::ui::scenes::bind::LayoutRead::Absent;
		}
		if (!arrived) {
			return deluge::ui::scenes::bind::LayoutRead::Pending;
		}
		out = layout;
		return deluge::ui::scenes::bind::LayoutRead::Ready;
	}
	bool refuse = false; ///< the card refuses the write
	bool write(const deluge::ui::scenes::bind::PerformanceLayout&) override { return !refuse; }
};

/// @brief The performance scene's ports for a spec: the app's, with @p layouts for the layout file. Put back at scope
/// end.
struct PerformancePorts {
	explicit PerformancePorts(deluge::ui::scenes::bind::PerformanceLayouts& layouts)
	    : ports(deluge::ports::host_ports()) {
		ports.performance_layouts = &layouts;
		performance_scene().set_ports(&ports);
		performance_scene().reset();
	}
	~PerformancePorts() {
		performance_scene().set_ports(&deluge::ports::host_ports());
		performance_scene().reset();
	}
	PerformancePorts(const PerformancePorts&) = delete;
	PerformancePorts& operator=(const PerformancePorts&) = delete;
	deluge::ui::scenes::bind::Ports ports;
};

/// @brief Seat the performance view's scene as legacy's root and open it.
bool open_performance_root(Rig& r) {
	r.seed(Sentinel{});
	seat_root(deluge::ui::scenes::root_kind::kPerformance);
	return deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance);
}

// clang-format off
describe shell_root_view_performance("gui::ui::ShellRootView over the performance scene", $ {
	it("opens the scene as the root of the shared shell, a menu over it closing back to it", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		PerformancePorts ports{layouts};
		expect(open_performance_root(r)).to_be_true();
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kPerformanceSceneKind);
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
		expect(open_menu_over(r)).to_be_true();
		expect(stack().root()->kind()).to_equal(kPerformanceSceneKind);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		shellHostUI.closeNow();
		expect(stack().depth()).to_equal(size_t{1});
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
	});

	it("shows its own display again when a menu over it closes, an FX display from a pad under the menu gone", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		PerformancePorts ports{layouts};
		expect(open_performance_root(r)).to_be_true();
		expect(open_menu_over(r)).to_be_true();
		// A pad the menu hands on (`SoundEditor::padAction`'s performance-view arm): the root scene's alone.
		(void)deluge::gui::ui::shellRootView.padAction(0, 4, 64);
		expect(performance_scene().state().fx_display.has_value()).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(0, 4, 0);
		shellHostUI.closeNow();
		expect(performance_scene().state().fx_display.has_value()).to_be_false();
	});

	it("leaves the sidebar's grid-mode pads to the menu over it, so no transition waits for the menu to close", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		PerformancePorts ports{layouts};
		r.seed(Sentinel{});
		r.f.song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		r.f.song->persistentView.lastClipInstanceEnteredStartPos = -1;
		seat_root(deluge::ui::scenes::root_kind::kPerformance);
		expect(deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
		expect(open_menu_over(r)).to_be_true();
		// The pad the menu hands on: a grid-mode pad of the sidebar's second column.
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth + 1, GridMode::GREEN, 64);
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth + 1, GridMode::GREEN, 0);
		shellHostUI.closeNow();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
	});

	it("leaves the guest the scene's pad regions, and the menu's while the menu is open", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		PerformancePorts ports{layouts};
		expect(open_performance_root(r)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions() == performance_scene().pad_regions()).to_equal(true);
		expect(open_menu_over(r)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions() == deluge::ui::scenes::menu_scene().pad_regions()).to_equal(true);
		shellHostUI.closeNow();
		expect(shellRuntime().surfaces().owned_regions() == performance_scene().pad_regions()).to_equal(true);
	});

	it("answers the performance view's own traits: the song's knobs, no clip screen, the view's type", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		PerformancePorts ports{layouts};
		expect(open_performance_root(r)).to_be_true();
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIModControllableContext())).to_equal(static_cast<int>(UIModControllableContext::SONG));
		expect(deluge::gui::ui::shellRootView.toClipMinder()).to_be_null();
		expect(rootUIIsClipMinderScreen()).to_be_false();
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIType())).to_equal(static_cast<int>(UIType::PERFORMANCE));
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
		expect(r.f.song->persistentView.affectEntire).to_be_true();
	});

	it("opens on the default layout before the layout file is read, and takes the file's once it arrives", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		namespace gp = deluge::host::chains::param;
		for (auto& column : layouts.layout.columns) {
			column.param = gp::kReverbAmount;
		}
		PerformancePorts ports{layouts};
		expect(open_performance_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(layouts.requests).to_equal(1);
		expect(performance_scene().state().layout[0].param.value_or(deluge::plugin::ParamId{}).value)
		    .to_equal(default_layout()[0].param.value_or(deluge::plugin::ParamId{}).value);
		layouts.arrived = true;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(performance_scene().state().layout[0].param.value_or(deluge::plugin::ParamId{}).value)
		    .to_equal(gp::kReverbAmount.value);
	});

	it("keeps a column's default row values for the rows its layout file does not give", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		namespace gp = deluge::host::chains::param;
		layouts.layout.columns[0].param = gp::kLpfFrequency;
		layouts.layout.columns[0].row_values[2] = 11; // the file gives row 3 alone
		layouts.layout.columns[0].rows_read[2] = true;
		PerformancePorts ports{layouts};
		expect(open_performance_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		const auto defaults = performance_scene().state().layout[0].row_values;
		layouts.arrived = true;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		const auto read = performance_scene().state().layout[0].row_values;
		expect(read[2]).to_equal(11);
		expect(read[5]).to_equal(defaults[5]);
		expect(read[0]).to_equal(defaults[0]);
	});

	it("keeps its changes to save when the card refuses the layout file's write", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		PerformancePorts ports{layouts};
		expect(open_performance_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.padAction(0, 4, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.padAction(0, 4, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback(); // latched: a change to save
		expect(performance_scene().state().any_changes_to_save).to_be_true();
		const auto chord = [] {
			(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SAVE, true);
			(void)deluge::gui::ui::shellRootView.timerCallback();
			(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::KEYBOARD, true);
			(void)deluge::gui::ui::shellRootView.timerCallback();
			(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::KEYBOARD, false);
			(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SAVE, false);
			(void)deluge::gui::ui::shellRootView.timerCallback();
		};
		layouts.refuse = true;
		chord();
		expect(performance_scene().state().any_changes_to_save).to_be_true();
		layouts.refuse = false;
		chord();
		expect(performance_scene().state().any_changes_to_save).to_be_false();
	});

	it("gives a quantized stutter column its length rows when the knobs reach the song only at the view's focus", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts;
		layouts.absent = true;
		PerformancePorts ports{layouts};
		r.seed(Sentinel{});
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::changeEffects(*r.f.song->live.master_channel.effectsOwner(),
			                             [](deluge::effects::EffectStates& e) { e.stutter.quantized = true; });
		}
		deluge::ports::focus_knobs_on(r.f.clip); // the knobs on a clip until the view's focus
		seat_root(deluge::ui::scenes::root_kind::kPerformance);
		expect(deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		size_t stutter = 16;
		for (size_t x = 0; x < 16; x++) {
			if (performance_scene().state().layout[x].param == deluge::host::chains::param::kStutterRate) {
				stutter = x;
			}
		}
		expect(stutter).to_be_less_than(size_t{16});
		if (stutter < 16) {
			expect(performance_scene().state().layout[stutter].row_values[0])
			    .to_equal(deluge::ui::scenes::performance::kQuantizedStutterRowValues[0]);
		}
	});

	it("keeps its columns across a visit, and reads the file once", _ {
		Guard guard;
		Rig r;
		LateLayouts layouts; // never arrives: the default layout's columns
		PerformancePorts ports{layouts};
		expect(open_performance_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.padAction(0, 4, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.padAction(0, 4, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(performance_scene().state().press[0].latched).to_be_true();
		expect(deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(layouts.requests).to_equal(1);
		expect(performance_scene().state().press[0].latched).to_be_true();
	});
});
/// @brief A synth clip current and the keyboard scene's root view open on it as legacy's root.
bool open_keyboard_root(deluge::ui::test::keyboard::Rig& r) {
	r.reseed(deluge::ui::test::keyboard::SongKind::Synth);
	deluge::gui::ui::wireShellGuestServices();
	deluge::ui::scenes::keyboard::keyboard_scene().reset();
	seat_root(deluge::ui::scenes::root_kind::kKeyboard);
	const bool opened = deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kKeyboard);
	(void)deluge::gui::ui::shellRootView.timerCallback(); // the first frame, as the firmware's timer draws it
	return opened;
}

/// @brief A button on the keyboard root as the board sends it: the hardware state first, then the view's handler.
void keyboard_button(deluge::ui::shell::ButtonId b, bool on) {
	namespace kb = deluge::ui::test::keyboard;
	kb::legacy_hold(b, on);
	(void)deluge::gui::ui::shellRootView.buttonAction(kb::legacy_button(b), on);
	(void)deluge::gui::ui::shellRootView.timerCallback();
}

/// @brief Ten pads on the keyboard root, along rows 2 and 3, pressed (@p on) or let go.
void ten_pads(bool on) {
	for (int32_t i = 0; i < 10; ++i) {
		(void)deluge::gui::ui::shellRootView.padAction(i % 5, 2 + (i / 5), on ? 64 : 0);
	}
	(void)deluge::gui::ui::shellRootView.timerCallback();
}

/// @brief The song's menu over the keyboard's root view, as legacy's `openUI` opens it.
bool open_menu_over_keyboard(deluge::ui::test::keyboard::Rig& r) {
	static const menu::Node* const roots[] = {&menu::nodes::root_song};
	(void)menu::assign_node_ids(roots);
	deluge::ui::scenes::menu_scene().open(
	    menu::nodes::root_song,
	    deluge::ui::scenes::spec::ctx_of(*r.f.song, deluge::gui::menuViewOf(r.f.clip), 0, false, false, false, false));
	shellHostUI.setInitialScene(SceneId{SceneKind::FirstApp, menu::node_id(menu::nodes::root_song)});
	return openUI(&shellHostUI);
}

describe shell_root_view_keyboard("gui::ui::ShellRootView over the keyboard scene", $ {
	using deluge::ui::scenes::keyboard::keyboard_scene;
	using deluge::ui::scenes::keyboard::kKeyboardSceneKind;

	it("opens the scene as the root of the shared shell, a menu over it closing back to it", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kKeyboardSceneKind);
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kKeyboard)).to_be_true();
		expect(open_menu_over_keyboard(r)).to_be_true();
		expect(stack().root()->kind()).to_equal(kKeyboardSceneKind);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		shellHostUI.closeNow();
		expect(stack().depth()).to_equal(size_t{1});
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kKeyboard)).to_be_true();
	});

	it("plays a pad at once, and plays a pad the menu over it hands on with the menu staying on top", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(3, 3, 64);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(1);
		(void)deluge::gui::ui::shellRootView.padAction(3, 3, 0);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
		expect(open_menu_over_keyboard(r)).to_be_true();
		// A pad the menu hands on (`SoundEditor::padAction`'s keyboard arm): the root scene plays it under the menu.
		(void)deluge::gui::ui::shellRootView.padAction(3, 3, 64);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(1);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		(void)deluge::gui::ui::shellRootView.padAction(3, 3, 0);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
		shellHostUI.closeNow();
	});

	it("hands the clip view's own audition pad and row scroll to the clip view's scene, as main's UIs drive it by name", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		expect(open_menu_over_keyboard(r)).to_be_true();
		// `LoadInstrumentPresetUI::padAction`'s audition arm: the clip view's `padAction`, over the keyboard too
		instrumentClipAuditionPad(2, 64);
		expect(deluge::ports::note_edit::row_auditioned(2)).to_equal(true);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
		instrumentClipAuditionPad(2, 0);
		expect(deluge::ports::note_edit::row_auditioned(2)).to_equal(false);
		// The marker editor's and the preset browser's clip view `verticalEncoderAction`: the clip's rows
		const int32_t y_scroll = r.f.clip->yScroll;
		instrumentClipVertical(1);
		expect(r.f.clip->yScroll).to_equal(y_scroll + 1);
		expect(stack().root()->kind()).to_equal(kKeyboardSceneKind);
		shellHostUI.closeNow();
	});

	it("draws the current clip's sidebar under the keyboard, whatever the clip view's scene was open on", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		deluge::ui::scenes::instrument_clip::instrument_clip_scene().open(std::nullopt, nullptr);
		static Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth];
		static uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth];
		expect(instrumentClipRenderSidebar(0xFFFFFFFF, image, occupancy)).to_equal(true);
	});

	it("leaves the guest the scene's pad regions, and the menu's while the menu is open", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions() == keyboard_scene().pad_regions()).to_equal(true);
		expect(open_menu_over_keyboard(r)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions() == deluge::ui::scenes::menu_scene().pad_regions()).to_equal(true);
		shellHostUI.closeNow();
		expect(shellRuntime().surfaces().owned_regions() == keyboard_scene().pad_regions()).to_equal(true);
	});

	it("answers the keyboard view's own traits: a clip screen with the clip's knobs, an instrument clip's context", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIModControllableContext())).to_equal(static_cast<int>(UIModControllableContext::CLIP));
		expect(deluge::gui::ui::shellRootView.toClipMinder()).not_().to_be_null();
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIType())).to_equal(static_cast<int>(UIType::KEYBOARD_SCREEN));
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIContextType())).to_equal(static_cast<int>(UIType::INSTRUMENT_CLIP));
		expect(r.f.clip->onKeyboardScreen).to_be_true();
	});

	it("lets go of a button released while another view was the root, when it opens again", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		deluge::ui::test::keyboard::legacy_hold(deluge::ui::shell::ButtonId::Shift, true);
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SHIFT, true);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(shellRuntime().shell().lowering().shift()).to_be_true();
		// SHIFT goes up under the clip view, which feeds the shell nothing.
		seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		deluge::ui::test::keyboard::legacy_hold(deluge::ui::shell::ButtonId::Shift, false);
		seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		expect(deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kKeyboard)).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(shellRuntime().shell().lowering().shift()).to_be_false();
	});

	it("shows the menu's SHIFT overlay over the keyboard while SHIFT is held, and the keyboard once it is let go", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		// SELECT on the keyboard: the clip's own menu.
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SELECT_ENC, true);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SELECT_ENC, false);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(isUIOpen(&shellHostUI)).to_be_true();
		(void)shellHostUI.timerCallback();
		// What the pads show under the menu: the menu owns none, so the root view's copy of the shell's grid.
		Color before[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)deluge::gui::ui::shellRootView.renderMainPads(0xFF, before, occupancy, true);
		(void)shellHostUI.buttonAction(deluge::hid::button::SHIFT, true);
		(void)shellHostUI.timerCallback();
		Color shifted[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)shellHostUI.renderMainPads(0xFF, shifted, occupancy, true);
		int32_t changed = 0;
		for (int32_t y = 0; y < kDisplayHeight; ++y) {
			for (int32_t x = 0; x < kDisplayWidth; ++x) {
				changed += shifted[y][x] == before[y][x] ? 0 : 1;
			}
		}
		expect(changed).to_be_greater_than(0);
		// Let go: the menu hands the pads back, and the keyboard is what they show again.
		(void)shellHostUI.buttonAction(deluge::hid::button::SHIFT, false);
		(void)shellHostUI.timerCallback();
		(void)shellHostUI.timerCallback();
		Color after[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)deluge::gui::ui::shellRootView.renderMainPads(0xFF, after, occupancy, true);
		int32_t still = 0;
		for (int32_t y = 0; y < kDisplayHeight; ++y) {
			for (int32_t x = 0; x < kDisplayWidth; ++x) {
				still += after[y][x] == before[y][x] ? 0 : 1;
			}
		}
		expect(still).to_equal(0);
		shellHostUI.closeNow();
	});

	it("ends a held note when the code outside asks, and does nothing while another view is the root", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(3, 3, 64);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(1);
		seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		keyboardExitAuditionMode();
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(1);
		seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		keyboardExitAuditionMode();
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
	});

	it("ends a note played before the menu opened when its pad is let go under the menu, leaving no live mark", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(3, 3, 64);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(1);
		expect(open_menu_over_keyboard(r)).to_be_true();
		(void)getCurrentUI()->padAction(3, 3, 0);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
		expect(shellRuntime().shell().live_pad_open(3, 3, false)).to_equal(false);
	});

	it("ends a note played before a screen taking every pad opened, and that screen never sees the release", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(3, 3, 64);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(1);
		auto* sample = new (deluge::memory::alloc_fast(sizeof(Sample))) Sample();
		sample->byteDepth = 2;
		sample->numChannels = 1;
		sample->sampleRate = 44100;
		sample->lengthInSamples = 16000;
		{
			const deluge::ui::scenes::spec::SliceHeld held{sample, "SAMPLES/KEYS.WAV"};
			held.open();
			// The guest over the keyboard, its input top a scene that takes every pad.
			expect(open_menu_over_keyboard(r)).to_be_true();
			expect(shellRuntime().shell().stack().push(SceneId{deluge::ui::scenes::slicing::kSlicerSceneKind, 0}))
			    .to_be_true();
			expect(getCurrentUI() == &shellHostUI).to_equal(true);
			// Region mode: every pad but the audition column, so (3, 3) is the slicer's.
			expect(shellRuntime().shell().stack().input_top().grid_pad_claim()
			       == deluge::ui::shell::GridPadClaim::AllButAudition)
			    .to_equal(true);
			(void)getCurrentUI()->padAction(3, 3, 0);
			expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
			expect(shellRuntime().shell().lowering().held_pads().test(3, 3)).to_equal(false);
			nullifyUIs();
		}
		sample->~Sample();
		deluge::memory::dealloc(sample);
	});

	it("redraws for an incoming note's highlight only while the keyboard is the root", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		{
			const deluge::ui::scenes::spec::RootAs clip_root{deluge::ui::scenes::instrument_clip::kInstrumentClipSceneKind};
			seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
			(void)deluge::base::notify::dirty().drain();
			deluge::ports::highlight_incoming_note(60, 100);
			expect(deluge::base::notify::dirty().drain().has(deluge::base::notify::Dirty::GridMain)).to_be_false();
		}
		seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		deluge::ports::highlight_incoming_note(60, 0);
		expect(deluge::base::notify::dirty().drain().has(deluge::base::notify::Dirty::GridMain)).to_be_true();
	});

	it("keeps the clip it was opened on when the shell enters it, so a focus coming back does not open it again", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		const std::optional<deluge::project::ClipAddress> opened_on = keyboard_scene().clip();
		expect(opened_on.has_value()).to_be_true();
		(void)keyboard_scene().on_enter(SceneId{kKeyboardSceneKind, 0});
		expect(keyboard_scene().clip() == opened_on).to_equal(true);
	});

	it("ends its held notes on the clip they were played on when the current clip is no longer one it can show", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(3, 3, 64);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(1);
		Clip* const played_on = currentSong->getCurrentClip();
		currentSong->setCurrentClip(nullptr);
		keyboardExitAuditionMode();
		currentSong->setCurrentClip(played_on);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
	});

	it("leaves nothing sounding after ten held pads see the layout change and are let go", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		ten_pads(true);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(10);
		auto* const clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const auto layout_before = clip->keyboardState.layout;
		keyboard_button(deluge::ui::shell::ButtonId::Keyboard, true);
		deluge::gui::ui::shellRootView.selectEncoderAction(1);
		keyboard_button(deluge::ui::shell::ButtonId::Keyboard, false);
		expect(clip->keyboardState.layout != layout_before).to_equal(true);
		(void)deluge::gui::ui::shellRootView.padAction(0, 2, 0);
		ten_pads(false);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
		expect(deluge::ui::test::keyboard::sounding()).to_equal(std::string{"sounding="});
	});

	it("goes back to the automation view on KEYBOARD's release when the clip was there, as CLIP's arm opens it", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		static_cast<InstrumentClip*>(currentSong->getCurrentClip())->onAutomationClipView = true;
		(void)deluge::gui::ui::shellRootView.timerCallback(); // the scene reads the clip's facts again
		keyboard_button(deluge::ui::shell::ButtonId::Keyboard, true);
		keyboard_button(deluge::ui::shell::ButtonId::Keyboard, false);
		// The root's tick dispatches the open it asked for.
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		expect(automation_on_arranger_view()).to_be_false();
		expect(automation_in_note_editor()).to_be_false();
	});

	it("goes back to the instrument clip view on KEYBOARD's release otherwise, its colours worked out again", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		keyboard_button(deluge::ui::shell::ButtonId::Keyboard, true);
		keyboard_button(deluge::ui::shell::ButtonId::Keyboard, false);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
	});

	it("refuses a preset step while ten pads are held, as legacy's audition mode does, and leaves nothing sounding", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		ten_pads(true);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(10);
		auto* const before = static_cast<MelodicInstrument*>(currentSong->getCurrentClip()->output);
		deluge::gui::ui::shellRootView.selectEncoderAction(1);
		(void)deluge::gui::ui::shellRootView.timerCallback(); // the shell's tick routes the turn to the scene
		for (int32_t i = 0; i < 20000 && deluge::storage::load::instrumentLoad.inFlight(); ++i) {
			deluge::storage::load::instrumentLoad.routine();
		}
		(void)deluge::gui::ui::shellRootView.timerCallback();
		// `View::navigateThroughPresetsForInstrumentClip` takes no step outside UI_MODE_NONE: the instrument stays.
		expect(currentSong->getCurrentClip()->output == before).to_equal(true);
		ten_pads(false);
		expect(static_cast<int>(keyboard_scene().notes().count)).to_equal(0);
		expect(deluge::ui::test::keyboard::sounding()).to_equal(std::string{"sounding="});
	});

	it("draws its screen without asking for another draw, so an idle keyboard leaves the main loop idle", _ {
		Guard guard;
		deluge::ui::test::keyboard::Rig r;
		expect(open_keyboard_root(r)).to_be_true();
		(void)deluge::base::notify::dirty().drain();
		deluge::gui::ui::shellRootView.renderOLED(deluge::hid::display::OLED::main);
		expect(deluge::base::notify::dirty().drain().has(deluge::base::notify::Dirty::Oled)).to_be_false();
	});
});
// clang-format on

namespace {

/// @brief The root view, hosting the instrument clip scene.
deluge::gui::ui::ShellRootView& clip_root() {
	return deluge::gui::ui::shellRootView;
}

/// @brief Seat the instrument clip scene's root view as the root and open it on the keyboard rig's synth clip, as the
///        clip view opens.
bool open_instrument_clip_root(deluge::ui::test::keyboard::Rig& r) {
	r.reseed(deluge::ui::test::keyboard::SongKind::Synth);
	r.f.clip->onKeyboardScreen = false;
	deluge::gui::ui::wireShellGuestServices();
	deluge::ui::scenes::instrument_clip::instrument_clip_scene().reset();
	seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	const bool opened = clip_root().open(deluge::ui::scenes::root_kind::kInstrumentClip);
	(void)clip_root().timerCallback(); // the first frame, as the firmware's timer draws it
	return opened;
}

/// @brief The instrument clip scene as it was, at scope end.
struct ClipHostGuard {
	ClipHostGuard(const ClipHostGuard&) = delete;
	ClipHostGuard& operator=(const ClipHostGuard&) = delete;
	ClipHostGuard() = default;
	~ClipHostGuard() { deluge::ui::scenes::instrument_clip::instrument_clip_scene().reset(); }
};

/// @brief The audition column's pad on pad row @p y, pressed (@p on) or let go, through the current UI.
void audition_pad(uint8_t y, bool on) {
	(void)getCurrentUI()->padAction(kDisplayWidth + 1, y, on ? 64 : 0);
	(void)clip_root().timerCallback();
}

} // namespace

// clang-format off
describe shell_root_view_instrument_clip("gui::ui::ShellRootView over the instrument clip scene", $ {
	using deluge::ui::scenes::instrument_clip::instrument_clip_scene;
	using deluge::ui::scenes::instrument_clip::kInstrumentClipSceneKind;
	using deluge::ports::note_edit::auditioned_count;

	it("reassesses the held auditions as playback begins and as it ends", _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		expect(open_instrument_clip_root(r)).to_equal(true);
		audition_pad(2, true);
		expect(deluge::ports::note_edit::row_velocity(2)).to_have_value();
		// A row that stopped sounding under a held pad sounds again at each edge
		// (`PlaybackState` reaching the scene, as the shell's dirty fan-out hands it on).
		const uint8_t saved_state = playbackHandler.playbackState;
		deluge::base::notify::DirtySet playback;
		playback.raise(deluge::base::notify::Dirty::PlaybackState);
		deluge::ports::note_edit::set_row_velocity(2, std::nullopt);
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		instrument_clip_scene().on_model_changed(playback);
		expect(deluge::ports::note_edit::row_velocity(2)).to_have_value();
		deluge::ports::note_edit::set_row_velocity(2, std::nullopt);
		playbackHandler.playbackState = 0;
		instrument_clip_scene().on_model_changed(playback);
		expect(deluge::ports::note_edit::row_velocity(2)).to_have_value();
		// No edge, no reassessment: the row stays silent.
		deluge::ports::note_edit::set_row_velocity(2, std::nullopt);
		instrument_clip_scene().on_model_changed(playback);
		expect(deluge::ports::note_edit::row_velocity(2)).not_().to_have_value();
		playbackHandler.playbackState = saved_state;
		audition_pad(2, false);
	});

	it("opens the scene as the root of the shared shell, a menu over it closing back to it", _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		expect(open_instrument_clip_root(r)).to_be_true();
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kInstrumentClipSceneKind);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		expect(open_menu_over_keyboard(r)).to_be_true();
		expect(stack().root()->kind()).to_equal(kInstrumentClipSceneKind);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		shellHostUI.closeNow();
		expect(stack().depth()).to_equal(size_t{1});
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kInstrumentClip)).to_be_true();
	});

	it("answers the instrument clip view's own traits: a clip screen with the clip's knobs, triplets, its type", _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		r.reseed(deluge::ui::test::keyboard::SongKind::Synth);
		r.f.clip->onAutomationClipView = true;
		expect(open_instrument_clip_root(r)).to_be_true();
		expect(clip_root().toClipMinder()).not_().to_be_null();
		expect(clip_root().getUIModControllableContext()).to_equal(UIModControllableContext::CLIP);
		expect(clip_root().supportsTriplets()).to_be_true();
		expect(deluge::gui::ui::rootIsTimelineView()).to_equal(true);
		expect(clip_root().getUIType()).to_equal(UIType::INSTRUMENT_CLIP);
		// The song, keyboard and automation views come back here for the clip.
		expect(r.f.clip->onKeyboardScreen).to_be_false();
		expect(r.f.clip->onAutomationClipView).to_be_false();
	});

	it("leaves the guest the scene's pad regions, and the menu's while the menu is open", _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		expect(open_instrument_clip_root(r)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(instrument_clip_scene().pad_regions());
		expect(open_menu_over_keyboard(r)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(deluge::ui::scenes::menu_scene().pad_regions());
		shellHostUI.closeNow();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(instrument_clip_scene().pad_regions());
	});

	it("auditions a row at the press, and leaves the pads to the menu over it, not the live path", _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		expect(open_instrument_clip_root(r)).to_be_true();
		audition_pad(2, true);
		expect(static_cast<int>(auditioned_count())).to_equal(1);
		audition_pad(2, false);
		expect(static_cast<int>(auditioned_count())).to_equal(0);
		expect(open_menu_over_keyboard(r)).to_be_true();
		expect(shellRuntime().shell().live_pad_open(kDisplayWidth + 1, 2, true)).to_be_false();
		expect(shellRuntime().shell().live_pad_open(3, 2, true)).to_be_false();
		shellHostUI.closeNow();
		expect(shellRuntime().shell().live_pad_open(kDisplayWidth + 1, 2, true)).to_be_true();
	});

	it("keeps a row auditioned under the note-row editor when its pad is let go, the editor's row chosen by the press",
	   _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		expect(open_instrument_clip_root(r)).to_be_true();
		audition_pad(2, true);
		expect(static_cast<int>(auditioned_count())).to_equal(1);
		expect(deluge::gui::ui::openShellNoteRowEditor(r.f.clip, false)).to_be_true();
		expect(getCurrentUI()).to_equal(&shellHostUI);
		audition_pad(2, false);
		expect(static_cast<int>(auditioned_count())).to_equal(1);
		expect(shellRuntime().shell().live_pad_open(kDisplayWidth + 1, 2, false)).to_be_false();
		shellHostUI.closeNow();
	});

	it("opens as the first root, with no view before it, as a boot opens the saved root", _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		nullifyUIs();
		stack().reset();
		expect(open_instrument_clip_root(r)).to_be_true();
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kInstrumentClipSceneKind);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		expect(instrument_clip_scene().clip().has_value()).to_be_true();
	});

	it("ends a held audition and loses its root scene when the UIs are taken down for a new song, and comes back", _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		expect(open_instrument_clip_root(r)).to_be_true();
		audition_pad(2, true);
		expect(static_cast<int>(auditioned_count())).to_equal(1);
		shellHostUI.uisTakenDown();
		expect(stack().depth()).to_equal(size_t{0});
		expect(shellRuntime().rootHost()).to_be_null();
		expect(static_cast<int>(auditioned_count())).to_equal(0);
		matrixDriver.padStates[kDisplayWidth + 1][2] = false;
		expect(open_instrument_clip_root(r)).to_be_true();
		expect(stack().top().kind()).to_equal(kInstrumentClipSceneKind);
		expect(static_cast<int>(auditioned_count())).to_equal(0);
	});
});
// clang-format on

/// @brief The side rows legacy has yet to draw (`uiNeedsRendering`, `gui/ui/ui.cpp`).
extern uint32_t whichSideRowsNeedRendering;

namespace {

/// @brief The session's root view as the shared shell's root, over the eight-clip song.
bool open_session_root() {
	seat_root(deluge::ui::scenes::root_kind::kSession);
	return deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kSession);
}

/// @brief Whether the eight-clip song's audio clip (row 7) plays when nothing solos.
bool audio_clip_plays() {
	return currentSong->live.clips.session_clips[7]->activeIfNoSolo;
}

} // namespace

// clang-format off
describe shell_root_view_session("gui::ui::ShellRootView over the session scene", $ {
	using deluge::ui::scenes::session::kSessionSceneKind;
	using deluge::ui::scenes::session::session_scene;

	it("opens the scene as the root of the shared shell, a menu over it closing back to it", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kSessionSceneKind);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		expect(stack().root()->kind()).to_equal(kSessionSceneKind);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		shellHostUI.closeNow();
		expect(stack().depth()).to_equal(size_t{1});
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kSession)).to_be_true();
	});

	it("toggles from a status pad at the press, and gives a status pad to the menu over it, not the live path", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		// Stopped, a status pad's press toggles its clip at once (the same-moment path).
		const bool before = audio_clip_plays();
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 7, 64);
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 7, 0);
		expect(audio_clip_plays()).to_equal(!before);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		// With a menu over the session the pad reaches the menu first, as every pad reaches the current UI: it does not
		// take the session's live path, so the clip stays as it is at the press.
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		const bool under_menu = audio_clip_plays();
		(void)getCurrentUI()->padAction(kDisplayWidth, 7, 64);
		expect(audio_clip_plays()).to_equal(under_menu);
		(void)getCurrentUI()->padAction(kDisplayWidth, 7, 0);
		shellHostUI.closeNow();
	});

	it("leaves the guest the scene's pad regions, and the menu's while the menu is open", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(session_scene().pad_regions());
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(deluge::ui::scenes::menu_scene().pad_regions());
		shellHostUI.closeNow();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(session_scene().pad_regions());
	});

	it("asks legacy for its own redraw under a menu over it: a scroll the menu hands on moves the sidebar's pads", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		currentSong->persistentView.songViewYScroll = 0;
		expect(open_session_root()).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		(void)shellHostUI.timerCallback();
		// The status column as the root view draws it for legacy (`renderSidebar`), packed per row.
		const auto status_column = [] {
			Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
			(void)deluge::gui::ui::shellRootView.renderSidebar(0xFFFFFFFFu, image, nullptr);
			std::vector<uint32_t> column;
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				const Color c = image[y][kDisplayWidth];
				column.push_back((uint32_t{c.r} << 16) | (uint32_t{c.g} << 8) | c.b);
			}
			return column;
		};
		const std::vector<uint32_t> before = status_column();
		clearPendingUIRendering();
		// Legacy's session view scrolled under the song menu and drew at once (`SessionView::verticalScrollOneSquare`
		// -> `uiNeedsRendering(this)`): the rows move one clip up, so the column moves with them.
		(void)deluge::gui::ui::shellRootView.verticalEncoderAction(1);
		(void)shellHostUI.timerCallback();
		expect(currentSong->persistentView.songViewYScroll).to_equal(1);
		expect(whichSideRowsNeedRendering).to_equal(0xFFFFFFFFu);
		std::vector<uint32_t> moved(before.begin() + 1, before.end());
		moved.push_back(status_column().back());
		expect(status_column()).to_equal(moved);
		clearPendingUIRendering();
		shellHostUI.closeNow();
	});

	it("answers the session view's own traits: the song's knobs, no clip screen, the session's type, triplets", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIModControllableContext()))
		    .to_equal(static_cast<int>(UIModControllableContext::SONG));
		expect(static_cast<const void*>(deluge::gui::ui::shellRootView.toClipMinder())).to_equal(static_cast<const void*>(nullptr));
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIType())).to_equal(static_cast<int>(UIType::SESSION));
		expect(deluge::gui::ui::shellRootView.supportsTriplets()).to_be_true();
	});

	it("comes back as the root after the UIs are taken down for a new song, as a boot opens the saved root", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		// The global controls read the song the root's shell ticks over: none once the UIs are taken down for the next
		// song (the outgoing one is about to be freed), the new one once the root view opens on it.
		const auto controls_song = [] {
			const auto* controls = dynamic_cast<const deluge::ui::scenes::services::GlobalControls*>(
			    shellRuntime().shell().services().global_controls);
			return controls != nullptr ? controls->model() : nullptr;
		};
		shellHostUI.uisTakenDown();
		expect(stack().depth()).to_equal(size_t{0});
		expect(static_cast<const void*>(controls_song())).to_equal(static_cast<const void*>(nullptr));
		r.reseed(deluge::ui::test::session::SongKind::EightClips);
		expect(open_session_root()).to_be_true();
		expect(static_cast<const void*>(controls_song())).to_equal(static_cast<const void*>(&currentSong->project));
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kSessionSceneKind);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
	});

	it("names the held clip and its session index to the playback side, and keeps a used press from acting", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		expect(static_cast<const void*>(sessionClipForLayout())).to_equal(static_cast<const void*>(nullptr));
		expect(sessionClipIndexForLayout()).to_equal(-1);
		(void)deluge::gui::ui::shellRootView.padAction(3, 5, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		Clip* const held = sessionClipForLayout();
		expect(static_cast<const void*>(held)).not_().to_equal(static_cast<const void*>(nullptr));
		const int32_t index = sessionClipIndexForLayout();
		expect(static_cast<const void*>(currentSong->live.clips.session_clips[index]))
		    .to_equal(static_cast<const void*>(held));
		// The press used (the playback side's `performActionOnPadRelease = false`): its tap goes nowhere.
		sessionKeepPressFromActing();
		(void)deluge::gui::ui::shellRootView.padAction(3, 5, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(deluge::ports::view::none_held()).to_be_true();
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
	});

	it("leaves SESSION to the knobs: out under a UI opened over a held clip, lit again when the hold ends", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		const auto session_led = [] { return indicator_leds::ledStates[static_cast<uint8_t>(IndicatorLED::SESSION_VIEW)]; };
		expect(session_led()).to_be_true();
		// `View::setModLedStates`: the knobs on the held clip put SESSION out (`origin/main:src/deluge/gui/views/view.cpp`),
		// and a UI opened over the view then (the preset browser, from LOAD and a type button) leaves it out.
		(void)deluge::gui::ui::shellRootView.padAction(3, 5, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		(void)shellHostUI.timerCallback();
		expect(session_led()).to_be_false();
		(void)getCurrentUI()->padAction(3, 5, 0);
		shellHostUI.closeNow();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(session_led()).to_be_true();
	});

	it("pulses the song's current clip in the grid with no clip held, and stops under a menu", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		currentSong->setCurrentClip(currentSong->live.clips.session_clips[0]);
		expect(open_session_root()).to_be_true();
		// The main pads as the root view draws them for legacy, packed.
		const auto main_pads = [] {
			Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
			uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
			(void)deluge::gui::ui::shellRootView.renderMainPads(0xFFFFFFFFu, image, occupancy, true);
			std::vector<uint32_t> pads;
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				for (int32_t x = 0; x < kDisplayWidth; x++) {
					const Color c = image[y][x];
					pads.push_back((uint32_t{c.r} << 16) | (uint32_t{c.g} << 8) | c.b);
				}
			}
			return pads;
		};
		const auto after_ms = [](uint32_t ms) {
			AudioEngine::audioSampleTimer += ms * (kSampleRate / 1000);
			(void)deluge::gui::ui::shellRootView.timerCallback();
		};
		// `SessionView::gridPulseSelectedClip`: its mode gate, `isUIModeWithinRange(pulseUIModes)`, holds with no mode
		// up too, so the current clip pulses every `kPulseRate` (50 ms) from the layout's first focus.
		after_ms(60);
		const std::vector<uint32_t> first = main_pads();
		after_ms(200);
		expect(main_pads()).not_().to_equal(first);
		// Under a menu the pulse stops (`gridCheckForPulseStop`: not the current UI): the pads hold still.
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		AudioEngine::audioSampleTimer += 60 * (kSampleRate / 1000);
		(void)shellHostUI.timerCallback();
		const std::vector<uint32_t> under = main_pads();
		AudioEngine::audioSampleTimer += 200 * (kSampleRate / 1000);
		(void)shellHostUI.timerCallback();
		expect(main_pads()).to_equal(under);
		shellHostUI.closeNow();
	});

	it("times a section pad held under the performance view on the shell's clock, the session beneath counting it once", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		currentSong->persistentView.songViewYScroll = 0;
		seat_root(deluge::ui::scenes::root_kind::kPerformance);
		expect(deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance)).to_be_true();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		// A second with no tick, then a section pad of the rows (row 7's clip): the tick that takes the press covers that
		// second, and the session beneath must not count it on top of the press's own time.
		AudioEngine::audioSampleTimer += 1000 * (kSampleRate / 1000);
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth + 1, 7, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		// The hold's timer, in milliseconds from now: `ClipLaunch::kSectionHoldMs` from the press, which the tick took
		// at its own time; with the second before the press counted again it would already have run out.
		const std::optional<uint32_t> due = session_scene().next_timer();
		expect(due.has_value()).to_be_true();
		if (due) {
			expect(*due).to_equal(uint32_t{300});
		}
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth + 1, 7, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
	});

	it("leaves no open asked for and no MIDI learn to the next song once the UIs are taken down for it", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		// A clip's view asked for, not yet opened, and learn on: both name the outgoing song's clips by id, which the
		// next song's ids reuse.
		deluge::ports::root_views().to_clip_view(
		    deluge::project::ClipAddress{.clip_id = currentSong->live.clips.session_clips[0]->id()});
		expect(sessionEnterMidiLearnMode()).to_be_true();
		shellHostUI.uisTakenDown();
		r.reseed(deluge::ui::test::session::SongKind::EightClips);
		expect(open_session_root()).to_be_true();
		deluge::ports::dispatchRootViewOpens();
		// No way into a clip begun (a clip view's open starts the row's expansion), and no learn.
		expect(deluge::ports::view::none_held()).to_be_true();
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
		expect(session_scene().learning()).to_be_false();
		deluge::ui::scenes::spec::stage({});
		sessionExitMidiLearnMode();
	});

	it("overdubs the clip held through LOOP, and the hold's release then enters nothing", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		currentSong->persistentView.songViewYScroll = 0;
		deluge::ui::test::session::Rig::play();
		expect(open_session_root()).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(3, 5, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(static_cast<const void*>(sessionClipForLayout())).not_().to_equal(static_cast<const void*>(nullptr));
		// The LOOP command's run: the clip held is the one overdubbed, and its press is used
		// (`performActionOnPadRelease = false`), so a quick release does not go into it.
		deluge::gui::ui::run_loop_command(false);
		(void)deluge::gui::ui::shellRootView.padAction(3, 5, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(deluge::ports::view::none_held()).to_be_true();
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
		deluge::ui::scenes::spec::stage({});
		playbackHandler.endPlayback();
	});

	it("enters the grid in the default mode the settings name, and keeps a selected one across a visit elsewhere", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		const GridDefaultActiveMode saved = FlashStorage::defaultGridActiveMode;
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		const auto active = [] { return static_cast<int>(session_scene().present_grid().modes.active); };
		// `SessionView::focusRegained` -> `selectLayout(0)`: `gridSetDefaultMode(); gridModeActive = gridModeSelected`.
		FlashStorage::defaultGridActiveMode = GridDefaultActiveModeGreen;
		expect(open_session_root()).to_be_true();
		expect(active()).to_equal(static_cast<int>(deluge::ui::widgets::grid::GridMode::Launch));
		// "Selection": the mode last selected, a member of the view that a visit elsewhere does not touch.
		FlashStorage::defaultGridActiveMode = GridDefaultActiveModeSelection;
		shellHostUI.uisTakenDown();
		expect(open_session_root()).to_be_true();
		expect(active()).to_equal(static_cast<int>(deluge::ui::widgets::grid::GridMode::Launch));
		FlashStorage::defaultGridActiveMode = GridDefaultActiveModeBlue;
		shellHostUI.uisTakenDown();
		expect(open_session_root()).to_be_true();
		expect(active()).to_equal(static_cast<int>(deluge::ui::widgets::grid::GridMode::Edit));
		FlashStorage::defaultGridActiveMode = saved;
	});

	it("takes a grid pad's release under the CLIP SETTINGS it opened, and holds no press once it closes", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		const GridDefaultActiveMode saved = FlashStorage::defaultGridActiveMode;
		FlashStorage::defaultGridActiveMode = GridDefaultActiveModeBlue;
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		expect(open_session_root()).to_be_true();
		// An Edit-mode press on the grid's first clip (track 0, section 0 at the top row), then SELECT: CLIP SETTINGS opens
		// over the view on the shared stack (`ClipSettingsMenu`, as `SessionView::selectEncoderAction` opens it).
		(void)deluge::gui::ui::shellRootView.padAction(0, 7, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(session_scene().grid_pad_held()).to_be_true();
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SELECT_ENC, true);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::SELECT_ENC, false);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(stack().top().kind()).to_equal(deluge::ui::scenes::context_menu::kContextMenuSceneKind);
		// `ClipSettingsMenu::padAction`: the pad's release goes to the view beneath, at once, and is not handed back to
		// the menu tick after tick.
		(void)deluge::gui::ui::shellRootView.padAction(0, 7, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(shellRuntime().shell().input_pending()).to_be_false();
		expect(session_scene().grid_pad_held()).to_be_false();
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::BACK, true);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.buttonAction(deluge::hid::button::BACK, false);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(stack().depth()).to_equal(size_t{1});
		expect(session_scene().idle()).to_be_true();
		FlashStorage::defaultGridActiveMode = saved;
	});

	it("holds no grid press once a UI over it closes that took the pad's release", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		const GridDefaultActiveMode saved = FlashStorage::defaultGridActiveMode;
		FlashStorage::defaultGridActiveMode = GridDefaultActiveModeBlue;
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		expect(open_session_root()).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(0, 7, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(session_scene().grid_pad_held()).to_be_true();
		// A UI over the view takes the release (the rename screen Clip Name opens over CLIP SETTINGS): the view never
		// sees it, and a later Edit-mode press must not read as the second pad of a copy.
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		(void)getCurrentUI()->padAction(0, 7, 0);
		shellHostUI.closeNow();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(session_scene().grid_pad_held()).to_be_false();
		expect(session_scene().idle()).to_be_true();
		FlashStorage::defaultGridActiveMode = saved;
	});

	it("holds no clip once a UI over it closes that took the held pad's release", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		(void)deluge::gui::ui::shellRootView.padAction(3, 5, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(static_cast<const void*>(sessionClipForLayout())).not_().to_equal(static_cast<const void*>(nullptr));
		// A UI opened over the session while the pad is held (the preset browser LOAD and a type button open), and the
		// release reaching it: `SessionView::focusRegained` shows no held clip after (`selectedClipYDisplay = 255`).
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		(void)getCurrentUI()->padAction(3, 5, 0);
		shellHostUI.closeNow();
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(static_cast<const void*>(sessionClipForLayout())).to_equal(static_cast<const void*>(nullptr));
		expect(session_scene().idle()).to_be_true();
	});

	it("enters and leaves the song menu's macros config and MIDI learn, and answers the selected macro", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		sessionEnterMacrosConfigMode();
		expect(sessionSelectedMacro()).to_equal(-1);
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 2, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 2, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(sessionSelectedMacro()).to_equal(2);
		// Left, the selection stays for the next config, as legacy's `selectedMacro` does.
		sessionExitMacrosConfigMode();
		expect(sessionSelectedMacro()).to_equal(2);
		// Learning, a status pad is a learn target, not a launch: the clip stays as it is.
		expect(sessionEnterMidiLearnMode()).to_be_true();
		const bool before = audio_clip_plays();
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 7, 64);
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 7, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(audio_clip_plays()).to_equal(before);
		sessionExitMidiLearnMode();
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 7, 64);
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 7, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(audio_clip_plays()).to_equal(!before);
	});

	it("redraws the pads and the screen it is asked to", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_be_true();
		using deluge::base::notify::Dirty;
		(void)deluge::base::notify::dirty().drain();
		sessionRequestRendering(0, 0xFFFFFFFF);
		const auto asked = deluge::base::notify::dirty().drain();
		expect(asked.has(Dirty::GridSidebar)).to_be_true();
		expect(asked.has(Dirty::GridMain)).to_be_false();
		// The song's root note moved: the song's screen is drawn again, whichever of the session and the arranger
		// shows it; with a menu over, a popup shows the name instead.
		(void)deluge::base::notify::dirty().drain();
		const size_t notices_before = deluge::base::notify::notices().size();
		currentSong->project.scale.key.root = (currentSong->project.scale.key.root + 1) % 12;
		currentSong->displayCurrentRootNoteAndScaleName();
		expect(deluge::base::notify::dirty().drain().has(Dirty::Oled)).to_be_true();
		expect(deluge::base::notify::notices().size()).to_equal(notices_before);
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_be_true();
		const size_t notices_under_menu = deluge::base::notify::notices().size();
		currentSong->displayCurrentRootNoteAndScaleName();
		expect(deluge::base::notify::notices().size()).to_equal(notices_under_menu + 1);
		shellHostUI.closeNow();
	});
});

describe shell_root_view_arranger("gui::ui::ShellRootView over the arranger scene", $ {
	namespace ar = deluge::ui::test::arranger;
	namespace diff = deluge::ui::test::differential;
	using deluge::ui::scenes::arranger::arranger_scene;
	using deluge::ui::scenes::arranger::kArrangerSceneKind;
	using deluge::ui::shell::ButtonId;

	/// The arranger's song, the scene's root view its root as the rig opens it.
	const auto opened = [](ar::ShimSide& side, bool playing = false) {
		side.song = ar::SongKind::ARRANGED;
		side.playing = playing;
		side.enter();
		(void)side.frame(diff::kFirstFrameMs);
	};
	const auto muted = [](int32_t index) { return currentSong->getOutputFromIndex(index)->mutedInArrangementMode; };
	const auto kit_auditioning = [] {
		const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
		bool any = false;
		for (int32_t i = 0; const Drum* drum = kit->drum_at(i); ++i) {
			any = any || drum->auditioned;
		}
		return any;
	};
	/// The sidebar @p ui draws, each pad's colour in hex.
	const auto sidebar_of = [](UI& ui) {
		Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)ui.renderSidebar(0xFFFFFFFFu, image, nullptr);
		std::string pads;
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			for (int32_t x = kDisplayWidth; x < kDisplayWidth + kSideBarWidth; x++) {
				const Color c = image[y][x];
				pads += std::format("{:02x}{:02x}{:02x} ", c.r, c.g, c.b);
			}
		}
		return pads;
	};

	it("opens the scene as the root of the shared shell, a menu over it closing back to it", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kArrangerSceneKind);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
		// A tempo shown over the arranger's song screen draws that screen again (its resting screen shows the tempo).
		(void)deluge::base::notify::dirty().drain();
		playbackHandler.commandDisplayTempo();
		expect(deluge::base::notify::dirty().drain().has(deluge::base::notify::Dirty::Oled)).to_be_true();
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, false, false)).to_be_true();
		expect(stack().root()->kind()).to_equal(kArrangerSceneKind);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		shellHostUI.closeNow();
		expect(stack().depth()).to_equal(size_t{1});
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kArranger)).to_be_true();
	});

	it("mutes from a status pad at the press, and gives a status pad to the menu over it, not the live path", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 1, 64);
		expect(muted(1)).to_be_true("muted at the press");
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 1, 0);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, false, false)).to_be_true();
		(void)getCurrentUI()->padAction(kDisplayWidth, 1, 64);
		expect(muted(1)).to_be_true("the menu took the pad");
		(void)getCurrentUI()->padAction(kDisplayWidth, 1, 0);
		shellHostUI.closeNow();
	});

	it("leaves the guest the scene's pad regions, and the menu's while the menu is open", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		expect(shellRuntime().surfaces().owned_regions()).to_equal(arranger_scene().pad_regions());
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, false, false)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(deluge::ui::scenes::menu_scene().pad_regions());
		shellHostUI.closeNow();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(arranger_scene().pad_regions());
	});

	it("answers the arranger's own traits: the song's knobs, no clip screen, the arranger's type, no triplets", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIModControllableContext()))
		    .to_equal(static_cast<int>(UIModControllableContext::SONG));
		expect(static_cast<const void*>(deluge::gui::ui::shellRootView.toClipMinder())).to_equal(static_cast<const void*>(nullptr));
		expect(static_cast<int>(deluge::gui::ui::shellRootView.getUIType())).to_equal(static_cast<int>(UIType::ARRANGER));
		expect(deluge::gui::ui::shellRootView.supportsTriplets()).to_be_false();
	});

	it("comes back as the root after the UIs are taken down for a new song, as a boot opens the saved root", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		shellHostUI.uisTakenDown();
		expect(stack().depth()).to_equal(size_t{0});
		rig.reseed(ar::SongKind::ARRANGED);
		seat_root(deluge::ui::scenes::root_kind::kArranger);
		expect(deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kArranger)).to_be_true();
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kArrangerSceneKind);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
		expect(arranger_scene().rows()[1].has_value()).to_be_true("the new song's rows");
	});

	it("follows under the automation view's arranger context only in the modes legacy's view followed in", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side, true);
		currentSong->persistentView.arrangerAutoScrollModeActive = true;
		side.feed(diff::Step::press(ButtonId::Clip, true), diff::kFirstFrameMs + 1);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		const auto& persistent = currentSong->persistentView;
		// The play cursor moved on by a few squares, still on the screen: a follow scrolls after it.
		const auto squares_on = [&](int32_t squares) {
			const int32_t to = arrangement.getLivePos() + squares * static_cast<int32_t>(persistent.xZoom[NAVIGATION_ARRANGEMENT]);
			for (int32_t ms = 0; ms < 20'000 && arrangement.getLivePos() < to; ++ms) {
				ar::Rig::run_ticks_until(AudioEngine::audioSampleTimer + 44);
			}
		};
		// An automation pad held (the automation editor's mode for it): legacy's arranger does not follow, so the
		// scroll stays.
		arrangerReassessFollow();
		expect(deluge::gui::shared_arrangement_follow().following()).to_be_true("following");
		deluge::ui::scenes::spec::hold(deluge::ui::shell::Gesture::NotesHeld);
		const int32_t held_scroll = persistent.xScroll[NAVIGATION_ARRANGEMENT];
		squares_on(3);
		arrangerFrameUnderAnotherRoot();
		expect(persistent.xScroll[NAVIGATION_ARRANGEMENT]).to_equal(held_scroll);
		// Let go, it follows.
		deluge::ui::scenes::spec::let_go(deluge::ui::shell::Gesture::NotesHeld);
		arrangerFrameUnderAnotherRoot();
		expect(persistent.xScroll[NAVIGATION_ARRANGEMENT]).not_().to_equal(held_scroll);
		side.feed(diff::Step::press(ButtonId::Clip, false), diff::kFirstFrameMs + 4);
	});

	it("takes no audition press under the automation view's arranger context in a mode legacy's view took none in, and "
	   "learns from an audition pad under MIDI learn", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		side.feed(diff::Step::press(ButtonId::Clip, true), diff::kFirstFrameMs + 1);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		// An automation pad held (the automation editor's mode for it): the mixin does not audition.
		deluge::ui::scenes::spec::hold(deluge::ui::shell::Gesture::NotesHeld);
		const deluge::ui::shell::Gestures held_mode = deluge::ports::view::gestures();
		(void)arrangerAuditionPadUnder(1, 64, &deluge::gui::ui::shellRootView);
		expect(kit_auditioning()).to_be_false("no audition");
		(void)arrangerAuditionPadUnder(1, 0, &deluge::gui::ui::shellRootView);
		expect(deluge::ports::view::gestures().bits()).to_equal(held_mode.bits());
		deluge::ui::scenes::spec::let_go(deluge::ui::shell::Gesture::NotesHeld);
		// MIDI learn: the synth's audition pad is a learn press of its input, not an audition.
		deluge::ui::scenes::spec::stage({});
		deluge::ui::scenes::services::MidiLearn& learn = deluge::gui::ui::sharedMidiLearn();
		learn.begin();
		(void)arrangerAuditionPadUnder(0, 64, &deluge::gui::ui::shellRootView);
		expect(static_cast<int>(learn.pressed().kind))
		    .to_equal(static_cast<int>(deluge::ui::scenes::services::LearnKind::INSTRUMENT_INPUT));
		const auto* const held_input = learn.pressed().mapping
		                                   ? std::get_if<deluge::project::TrackInputTarget>(&*learn.pressed().mapping)
		                                   : nullptr;
		expect(held_input != nullptr ? held_input->output_id : 0u)
		    .to_equal(*currentSong->getOutputFromIndex(0)->id());
		(void)arrangerAuditionPadUnder(0, 0, &deluge::gui::ui::shellRootView);
		expect(static_cast<int>(learn.pressed().kind))
		    .to_equal(static_cast<int>(deluge::ui::scenes::services::LearnKind::NONE));
		learn.end();
		side.feed(diff::Step::press(ButtonId::Clip, false), diff::kFirstFrameMs + 4);
	});

	it("takes no status press on the auditioned row's own pad under the automation view's arranger context, as "
	   "legacy's view took none, and mutes another row's", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		uint32_t at = diff::kFirstFrameMs + 1;
		side.feed(diff::Step::press(ButtonId::Clip, true), at);
		side.feed(diff::Step::press(ButtonId::Clip, false), ++at);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		const auto audition = [&](int32_t y, int32_t velocity) {
			side.feed(diff::Step::pad(kDisplayWidth + 1, y, velocity != 0), ++at);
		};
		const auto status = [&](int32_t y, int32_t velocity) {
			side.feed(diff::Step::pad(kDisplayWidth, y, velocity != 0), ++at);
		};
		audition(1, 64);
		expect(deluge::ports::view::held_only(deluge::ui::shell::Gesture::ArrangementRowHeld)).to_be_true();
		status(1, 64);
		status(1, 0);
		expect(muted(1)).to_be_false("the auditioned row's own status pad does nothing");
		expect(kit_auditioning()).to_be_true("still auditioned");
		status(2, 64);
		status(2, 0);
		expect(muted(2)).to_be_true("another row's status pad mutes");
		status(2, 64);
		status(2, 0);
		expect(muted(2)).to_be_false("and unmutes");
		audition(1, 0);
		expect(deluge::ports::view::none_held()).to_be_true();
	});

	it("runs the record-arming view under the automation view's arranger context as the arranger runs it: opened by "
	   "a status pad or RECORD's 500 ms, blinking, ended by RECORD's release", _ {
		using deluge::ui::scenes::arranger::Mode;
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		side.feed(diff::Step::press(ButtonId::Clip, true), diff::kFirstFrameMs + 1);
		side.feed(diff::Step::press(ButtonId::Clip, false), diff::kFirstFrameMs + 2);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		constexpr uint32_t kSamplesPerMs = 44;
		const uint32_t base = AudioEngine::audioSampleTimer - (diff::kFirstFrameMs + 2) * kSamplesPerMs;
		uint32_t ms = diff::kFirstFrameMs + 2;
		std::vector<std::string> sidebars;
		// The root's tick every 15 ms, up to @p to: the automation view's runs the arranger context's frame.
		const auto routine_until = [&](uint32_t to) {
			while (ms < to) {
				ms = std::min(ms + 15, to);
				ar::Rig::run_ticks_until(base + ms * kSamplesPerMs);
				root_tick();
				sidebars.push_back(sidebar_of(deluge::gui::ui::shellRootView));
			}
		};
		const auto record = [&](bool on) {
			side.feed(diff::Step::press(ButtonId::Record, on), ms + 1);
			routine_until(ms + 1);
		};
		const auto flips = [&] {
			size_t n = 0;
			for (size_t i = 1; i < sidebars.size(); ++i) {
				n += sidebars[i] != sidebars[i - 1] ? 1 : 0;
			}
			return n;
		};
		const auto arming = [] { return deluge::ui::scenes::automation::automation_scene().arming(); };
		// RECORD held, then the kit's status pad: the kit armed and the view open at once; its blink steps.
		record(true);
		routine_until(ms + 100);
		side.feed(diff::Step::pad(kDisplayWidth, 1, true), ms + 1);
		routine_until(ms + 1);
		side.feed(diff::Step::pad(kDisplayWidth, 1, false), ms + 1);
		routine_until(ms + 1);
		expect(currentSong->getOutputFromIndex(1)->armedForRecording).to_be_true("the kit armed");
		expect(arming()).to_be_true("the view open at the press");
		sidebars.clear();
		routine_until(ms + 400);
		expect(flips()).to_be_greater_than(size_t{4});
		// RECORD's release ends it: no mode left behind, the sidebar steady.
		record(false);
		expect(arming()).to_be_false("ended by RECORD's release");
		expect(deluge::ports::view::none_held()).to_be_true();
		sidebars.clear();
		routine_until(ms + 300);
		expect(flips()).to_equal(size_t{0});
		// RECORD held alone: the view opens after 500 ms, blinks, and ends at the release.
		record(true);
		routine_until(ms + 450);
		expect(arming()).to_be_false("not before 500 ms");
		routine_until(ms + 100);
		expect(arming()).to_be_true("open after 500 ms");
		sidebars.clear();
		routine_until(ms + 400);
		expect(flips()).to_be_greater_than(size_t{4});
		record(false);
		expect(arming()).to_be_false("ended by RECORD's release");
		// Back in the arranger, nothing of it left.
		side.feed(diff::Step::press(ButtonId::Clip, true), ms + 1);
		side.feed(diff::Step::press(ButtonId::Clip, false), ms + 2);
		root_tick(); // the root the press asked for opens after the view's tick
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
		expect(arranger_scene().mode()).not_().to_equal(Mode::ArmingView, "not open in the arranger");
		expect(deluge::ports::view::none_held()).to_be_true();
	});

	it("times RECORD's 500 ms under the automation view's arranger context from the press, holds the arranger's arming "
	   "mode while the view is open, and reads SAVE at RECORD's press alone", _ {
		using deluge::ui::scenes::arranger::Mode;
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		side.feed(diff::Step::press(ButtonId::Clip, true), diff::kFirstFrameMs + 1);
		side.feed(diff::Step::press(ButtonId::Clip, false), diff::kFirstFrameMs + 2);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		constexpr uint32_t kSamplesPerMs = 44;
		const uint32_t base = AudioEngine::audioSampleTimer - (diff::kFirstFrameMs + 2) * kSamplesPerMs;
		uint32_t ms = diff::kFirstFrameMs + 2;
		// The root's tick every 15 ms, up to @p to: the automation view's runs the arranger's frame.
		const auto routine_until = [&](uint32_t to) {
			while (ms < to) {
				ms = std::min(ms + 15, to);
				ar::Rig::run_ticks_until(base + ms * kSamplesPerMs);
				root_tick();
			}
		};
		const auto arming = [] { return deluge::ui::scenes::automation::automation_scene().arming(); };
		const auto mode = [] { return deluge::ports::view::gestures().bits(); };
		// RECORD pressed, the routine first seeing it 14 ms on: the view opens 500 ms from the press, not the poll. The
		// scene's 500 ms count on the shell's clock from the press.
		const uint32_t pressed = ms + 1;
		side.feed(diff::Step::press(ButtonId::Record, true), pressed);
		const uint32_t press_ms = shellRuntime().nowMs();
		const auto shell_routine_until = [&](uint32_t after_press_ms) {
			const uint32_t to = press_ms + after_press_ms;
			while (static_cast<int32_t>(shellRuntime().nowMs() - to) < 0) {
				const uint32_t left = to - shellRuntime().nowMs();
				ar::Rig::run_ticks_until(AudioEngine::audioSampleTimer + std::min<uint32_t>(left, 15) * kSamplesPerMs);
				root_tick();
			}
			ms = (AudioEngine::audioSampleTimer - base) / kSamplesPerMs;
		};
		shell_routine_until(14);
		shell_routine_until(499);
		expect(arming()).to_be_false("not before 500 ms from the press");
		shell_routine_until(500);
		expect(arming()).to_be_true("open 500 ms from the press");
		expect(mode()).to_equal(deluge::ui::shell::Gestures{deluge::ui::shell::Gesture::ViewingRecordArming}.bits());
		// CLIP leaves the automation view only with no mode held, as the arranger's arming view keeps it.
		side.feed(diff::Step::press(ButtonId::Clip, true), ms + 1);
		side.feed(diff::Step::press(ButtonId::Clip, false), ms + 2);
		routine_until(ms + 2);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		// SAVE pressed and let go with RECORD held: RECORD still held, the view still open.
		side.feed(diff::Step::press(ButtonId::Save, true), ms + 1);
		routine_until(ms + 30);
		expect(arming()).to_be_true("SAVE's press is not RECORD's release");
		side.feed(diff::Step::press(ButtonId::Save, false), ms + 1);
		routine_until(ms + 30);
		expect(arming()).to_be_true("still open after SAVE's release");
		side.feed(diff::Step::press(ButtonId::Record, false), ms + 1);
		routine_until(ms + 1);
		expect(arming()).to_be_false("ended by RECORD's release");
		expect(mode()).to_equal(0u);
		side.feed(diff::Step::press(ButtonId::Clip, true), ms + 1);
		side.feed(diff::Step::press(ButtonId::Clip, false), ms + 2);
		root_tick(); // the root the press asked for opens after the view's tick
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
	});

	it("keeps RECORD's hold under the automation view's arranger context through an empty row's audition, so the "
	   "arranger opened after RECORD's release holds no RECORD and opens no arming view at its 500 ms",
	   _ {
		   using deluge::ui::scenes::arranger::Mode;
		   ar::Rig rig;
		   ar::ShimSide side{rig};
		   opened(side);
		   side.feed(diff::Step::press(ButtonId::Clip, true), diff::kFirstFrameMs + 1);
		   side.feed(diff::Step::press(ButtonId::Clip, false), diff::kFirstFrameMs + 2);
		   expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		   constexpr uint32_t kSamplesPerMs = 44;
		   const uint32_t base = AudioEngine::audioSampleTimer - (diff::kFirstFrameMs + 2) * kSamplesPerMs;
		   uint32_t ms = diff::kFirstFrameMs + 2;
		   const auto run_until = [&](uint32_t to, bool routine) {
			   while (ms < to) {
				   ms = std::min(ms + 15, to);
				   ar::Rig::run_ticks_until(base + ms * kSamplesPerMs);
				   if (routine) {
					   root_tick();
				   }
			   }
		   };
		   const auto rows = deluge::ports::host_ports().arrangement->rows_on_screen();
		   const auto empty = std::ranges::find_if(rows, [](const auto& row) { return !row.has_value(); });
		   const auto y = static_cast<int32_t>(empty - rows.begin());
		   expect(y).to_be_less_than(static_cast<int32_t>(rows.size()), "the song leaves a row empty");
		   // RECORD held, an empty row's audition pressed and let go, RECORD let go: all before RECORD's 500 ms.
		   side.feed(diff::Step::press(ButtonId::Record, true), ms + 1);
		   run_until(ms + 60, true);
		   side.feed(diff::Step::pad(kDisplayWidth + 1, y, true), ms + 1);
		   run_until(ms + 30, true);
		   side.feed(diff::Step::pad(kDisplayWidth + 1, y, false), ms + 1);
		   run_until(ms + 30, true);
		   side.feed(diff::Step::press(ButtonId::Record, false), ms + 1);
		   run_until(ms + 30, true);
		   expect(deluge::ui::scenes::automation::automation_scene().arming()).to_be_false("no arming view there");
		   // The arranger opens: nothing of RECORD's hold is left to open the arming view at its 500 ms.
		   side.feed(diff::Step::press(ButtonId::Clip, true), ms + 1);
		   side.feed(diff::Step::press(ButtonId::Clip, false), ms + 2);
		   root_tick(); // the root the press asked for opens after the view's tick
		   expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
		   run_until(ms + 700, false);
		   (void)deluge::gui::ui::shellRootView.timerCallback();
		   expect(arranger_scene().mode()).not_().to_equal(Mode::ArmingView, "no arming view in the arranger");
		   expect(deluge::ports::view::none_held()).to_be_true();
	   });

	it("is one record-arming view seen from the automation view's arranger context and the arranger's scene: opened by "
	   "RECORD's 500 ms under the automation view, open in both, ended in both by RECORD's release",
	   _ {
		   using deluge::ui::scenes::arranger::Mode;
		   ar::Rig rig;
		   ar::ShimSide side{rig};
		   opened(side);
		   side.feed(diff::Step::press(ButtonId::Clip, true), diff::kFirstFrameMs + 1);
		   side.feed(diff::Step::press(ButtonId::Clip, false), diff::kFirstFrameMs + 2);
		   expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		   constexpr uint32_t kSamplesPerMs = 44;
		   const uint32_t base = AudioEngine::audioSampleTimer - (diff::kFirstFrameMs + 2) * kSamplesPerMs;
		   uint32_t ms = diff::kFirstFrameMs + 2;
		   const auto routine_until = [&](uint32_t to) {
			   while (ms < to) {
				   ms = std::min(ms + 15, to);
				   ar::Rig::run_ticks_until(base + ms * kSamplesPerMs);
				   root_tick();
			   }
		   };
		   const auto automation_arming = [] { return deluge::ui::scenes::automation::automation_scene().arming(); };
		   const auto arranger_arming = [] { return arranger_scene().mode() == Mode::ArmingView; };
		   side.feed(diff::Step::press(ButtonId::Record, true), ms + 1);
		   routine_until(ms + 600);
		   expect(automation_arming()).to_be_true("open under the automation view");
		   expect(arranger_arming()).to_be_true("the arranger's scene sees the same view open");
		   side.feed(diff::Step::press(ButtonId::Record, false), ms + 1);
		   routine_until(ms + 1);
		   expect(automation_arming()).to_be_false("ended by RECORD's release");
		   expect(arranger_arming()).to_be_false("ended for the arranger's scene too");
		   expect(deluge::ports::view::none_held()).to_be_true();
	   });

	it("ends RECORD's hold begun under the automation view's arranger context when the performance view opens from "
	   "there, the arranger opening later with no arming view and its status pad muting", _ {
		using deluge::ui::scenes::arranger::Mode;
		ar::Rig rig;
		ar::ShimSide side{rig};
		opened(side);
		side.feed(diff::Step::press(ButtonId::Clip, true), diff::kFirstFrameMs + 1);
		side.feed(diff::Step::press(ButtonId::Clip, false), diff::kFirstFrameMs + 2);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		constexpr uint32_t kSamplesPerMs = 44;
		const uint32_t base = AudioEngine::audioSampleTimer - (diff::kFirstFrameMs + 2) * kSamplesPerMs;
		uint32_t ms = diff::kFirstFrameMs + 2;
		const auto run_until = [&](uint32_t to, bool routine) {
			while (ms < to) {
				ms = std::min(ms + 15, to);
				ar::Rig::run_ticks_until(base + ms * kSamplesPerMs);
				if (routine) {
					root_tick();
				}
			}
		};
		// RECORD held and seen there, then KEYBOARD to the performance view before its 500 ms, RECORD let go there.
		side.feed(diff::Step::press(ButtonId::Record, true), ms + 1);
		run_until(ms + 100, true);
		side.feed(diff::Step::press(ButtonId::Keyboard, true), ms + 1);
		root_tick(); // the root the press asked for opens after the view's tick
		side.feed(diff::Step::press(ButtonId::Keyboard, false), ms + 2);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kPerformance});
		const auto arming = [] { return arranger_scene().mode() == Mode::ArmingView; };
		expect(arming()).to_be_false("no arming view under the performance view");
		side.feed(diff::Step::press(ButtonId::Record, false), ms + 3);
		run_until(ms + 100, false);
		// The arranger opens: no arming view at its 500 ms, and a status pad mutes rather than arms.
		change_root(deluge::ui::scenes::root_kind::kArranger);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kArranger});
		run_until(ms + 700, false);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(arming()).to_be_false("no arming view");
		const bool armed_before = currentSong->getOutputFromIndex(0)->armedForRecording;
		const bool muted_before = currentSong->getOutputFromIndex(0)->mutedInArrangementMode;
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 0, 64);
		(void)deluge::gui::ui::shellRootView.padAction(kDisplayWidth, 0, 0);
		expect(currentSong->getOutputFromIndex(0)->armedForRecording).to_equal(armed_before);
		expect(currentSong->getOutputFromIndex(0)->mutedInArrangementMode).to_equal(!muted_before);
	});

	it("ends RECORD's hold begun under the automation view's arranger context when the performance view opens from "
	   "there, the automation view opened again later with no arming view",
	   _ {
		   ar::Rig rig;
		   ar::ShimSide side{rig};
		   opened(side);
		   side.feed(diff::Step::press(ButtonId::Clip, true), diff::kFirstFrameMs + 1);
		   side.feed(diff::Step::press(ButtonId::Clip, false), diff::kFirstFrameMs + 2);
		   expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		   constexpr uint32_t kSamplesPerMs = 44;
		   const uint32_t base = AudioEngine::audioSampleTimer - (diff::kFirstFrameMs + 2) * kSamplesPerMs;
		   uint32_t ms = diff::kFirstFrameMs + 2;
		   const auto run_until = [&](uint32_t to, bool routine) {
			   while (ms < to) {
				   ms = std::min(ms + 15, to);
				   ar::Rig::run_ticks_until(base + ms * kSamplesPerMs);
				   if (routine) {
					   root_tick();
				   }
			   }
		   };
		   // RECORD held and seen there, then KEYBOARD to the performance view before its 500 ms, RECORD let go there.
		   side.feed(diff::Step::press(ButtonId::Record, true), ms + 1);
		   run_until(ms + 100, true);
		   side.feed(diff::Step::press(ButtonId::Keyboard, true), ms + 1);
		   root_tick(); // the root the press asked for opens after the view's tick
		   side.feed(diff::Step::press(ButtonId::Keyboard, false), ms + 2);
		   expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kPerformance});
		   side.feed(diff::Step::press(ButtonId::Record, false), ms + 3);
		   run_until(ms + 100, false);
		   // The automation view opened again on its arranger context: no arming view at RECORD's 500 ms there either.
		   change_root(deluge::ui::scenes::root_kind::kAutomation);
		   expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		   expect(automation_on_arranger_view()).to_be_true("on the arranger context");
		   run_until(ms + 700, true);
		   expect(deluge::ui::scenes::automation::automation_scene().arming()).to_be_false("no arming view");
		   expect(deluge::ports::view::none_held()).to_be_true();
	   });
});

describe shell_root_view_automation("gui::ui::ShellRootView over the automation scene", $ {
	namespace am = deluge::ui::test::automation;
	namespace diff = deluge::ui::test::differential;
	using K = am::SongKind;
	using deluge::ui::scenes::automation::automation_scene;
	using deluge::ui::scenes::automation::kAutomationSceneKind;
	using deluge::ui::scenes::automation::Mode;

	/// The context's song, the automation view hosted on the scene's root view and opened in the context as the rig
	/// opens it.
	const auto opened = [](am::ShimSide& side) {
		side.enter();
		(void)side.frame(diff::kFirstFrameMs);
	};
	/// The scene's root view.
	const auto root = []() -> RootUI& { return deluge::gui::ui::shellRootView; };
	/// The param editor on the overview's pad (8, 7), as a press and release there opens it.
	const auto open_editor = [root] {
		(void)root().padAction(8, 7, 64);
		(void)root().padAction(8, 7, 0);
		(void)root().timerCallback();
	};

	it("opens the scene as the root of the shared shell, a menu over it closing back to it", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		expect(stack().depth()).to_equal(size_t{1});
		expect(stack().top().kind()).to_equal(kAutomationSceneKind);
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, false, false)).to_be_true();
		expect(stack().root()->kind()).to_equal(kAutomationSceneKind);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		expect(deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation)).to_be_true();
		shellHostUI.closeNow();
		expect(stack().depth()).to_equal(size_t{1});
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kAutomation)).to_be_true();
	});

	it("leaves the guest the scene's pad regions, and the menu's while the menu is open", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		expect(shellRuntime().surfaces().owned_regions()).to_equal(automation_scene().pad_regions());
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, false, false)).to_be_true();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(deluge::ui::scenes::menu_scene().pad_regions());
		shellHostUI.closeNow();
		expect(shellRuntime().surfaces().owned_regions()).to_equal(automation_scene().pad_regions());
	});

	it("answers the automation view's own traits in each context: its type, the context's knobs and clip screen", _ {
		struct Expected {
			K kind;
			UIType context_type;
			UIModControllableContext knobs;
			bool clip_minder;
		};
		for (const Expected& e : {Expected{K::SYNTH, UIType::INSTRUMENT_CLIP, UIModControllableContext::CLIP, true},
		                          Expected{K::KIT, UIType::INSTRUMENT_CLIP, UIModControllableContext::CLIP, true},
		                          Expected{K::AUDIO, UIType::AUDIO_CLIP, UIModControllableContext::CLIP, true},
		                          Expected{K::ARRANGEMENT, UIType::ARRANGER, UIModControllableContext::SONG, false}}) {
			am::Rig rig{e.kind};
			am::ShimSide side{rig};
			opened(side);
			const std::string name = std::string{am::context_text(e.kind == K::ARRANGEMENT)};
			expect(static_cast<int>(root().getUIType())).to_equal(static_cast<int>(UIType::AUTOMATION), name);
			expect(static_cast<int>(root().getUIContextType())).to_equal(static_cast<int>(e.context_type), name);
			expect(static_cast<int>(root().getUIModControllableContext())).to_equal(static_cast<int>(e.knobs), name);
			expect(root().toClipMinder() != nullptr).to_equal(e.clip_minder, name);
			expect(automation_on_arranger_view()).to_equal(e.kind == K::ARRANGEMENT, name);
			// `main`'s `getAffectEntire`: the arrangement's always, an instrument clip's own flag, never an audio
			// clip's. The AFFECT ENTIRE LED stays lit for the audio clip by the LED's own rule.
			const InstrumentClip* const instrument = getCurrentInstrumentClip();
			expect(root().getAffectEntire())
			    .to_equal(e.kind == K::ARRANGEMENT || (instrument != nullptr && instrument->affectEntire), name);
			if (e.kind == K::AUDIO) {
				expect(deluge::ports::view_leds().facts().clip_affect_entire)
				    .to_be_true(name + ": the AFFECT ENTIRE LED");
			}
		}
	});

	it("opens the preset save on SAVE + SYNTH over a synth clip, as main's view leaves SYNTH to the clip screen's "
	   "arm while SAVE is held, and changes nothing on LOAD + KIT, whose arm acts only with no UI mode", _ {
		using deluge::ui::shell::ButtonId;
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		uint32_t ms = diff::kFirstFrameMs;
		const auto press = [&](ButtonId b, bool on) {
			side.feed(diff::Step::press(b, on), ++ms);
			(void)side.frame(++ms);
		};
		const Output* const output = currentSong->getCurrentClip()->output;
		press(ButtonId::Load, true);
		press(ButtonId::Kit, true);
		press(ButtonId::Kit, false);
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kAutomation)).to_be_true();
		expect(static_cast<const void*>(currentSong->getCurrentClip()->output))
		    .to_equal(static_cast<const void*>(output), "LOAD + KIT changes no type");
		press(ButtonId::Load, false);
		press(ButtonId::Save, true);
		press(ButtonId::Synth, true);
		expect(deluge::ui::scenes::spec::app_current_is(deluge::ui::scenes::root_kind::kAutomation)).to_be_false();
		expect(deluge::ports::view::held_only(deluge::ui::shell::Gesture::SaveHeld)).to_be_false();
		press(ButtonId::Synth, false);
		press(ButtonId::Save, false);
	});

	it("edits the editor's param from the gold knobs, as the current UI and under the menu over it", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		open_editor();
		expect(static_cast<int>(automation_scene().mode())).to_equal(static_cast<int>(Mode::Param));
		const auto* editor = std::get_if<deluge::ui::scenes::automation::ParamEditor>(&automation_scene().editor());
		expect(editor).not_().to_be_null();
		if (editor == nullptr) {
			return;
		}
		const deluge::project::ParamAddress address = editor->address;
		// The value the editor shows: the param's at the knobs' region, which a turn with no pad held sets.
		const auto shown = [&] { return deluge::ports::automation_facts().shown_knob(address).value_or(-1); };
		const int32_t before = shown();
		root().modEncoderAction(0, 3);
		(void)root().timerCallback();
		const int32_t turned = shown();
		expect(turned).to_be_greater_than(before, "the knob as the current UI edits the param");
		// The menu over the editor hands the gold knobs to the view (`forwardAutomationGoldTurn`).
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, false, false)).to_be_true();
		expect(deluge::gui::ui::automationEditorTakesKnobs()).to_be_true();
		shellHostUI.modEncoderAction(0, -5);
		expect(shown()).to_be_less_than(turned, "the knob under the menu edits the param");
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind);
		shellHostUI.closeNow();
	});

	// `main` re-arms its one screensaver on every button and encoder (`Screensaver::noteActivity`), the mod buttons,
	// gold knobs and tempo encoder too, which legacy's `Buttons` and encoders hand the root before any `buttonAction`.
	it("re-arms the shell's screensaver on a mod button, as main's input does", _ {
		const uint32_t saved_timer = AudioEngine::audioSampleTimer;
		const uint32_t saved_idle = shellHostUI.shell().screensaver_idle_ms();
		constexpr uint32_t kSamplesPerMs = 44;
		const auto at_ms = [&](uint32_t ms) { AudioEngine::audioSampleTimer = 50'000'000 + ms * kSamplesPerMs; };
		const auto saver_showing = [&] { return stack().top().kind() == deluge::ui::shell::SceneKind::Screensaver; };

		shellHostUI.shell().set_screensaver_idle_ms(1000);
		at_ms(0);
		root().modButtonAction(0, true);
		root().modButtonAction(0, false);
		at_ms(900);
		root().modButtonAction(0, true);
		root().modButtonAction(0, false);
		at_ms(1500);
		(void)root().timerCallback();
		expect(saver_showing()).to_equal(false, "1000 ms idle from the press has not passed");
		at_ms(2000);
		(void)root().timerCallback();
		expect(saver_showing()).to_equal(true, "1000 ms idle from the press has passed");

		root().modButtonAction(0, true);
		root().modButtonAction(0, false);
		shellHostUI.shell().set_screensaver_idle_ms(saved_idle);
		AudioEngine::audioSampleTimer = saved_timer;
	});

	// `main`'s `modEncoderAction` on the arrangement context's param editor, no pad held, reaches
	// `automationModEncoderActionForUnselectedPad` → `automation::set_value_possibly_for_region` (no mod region there) →
	// `setCurrentValueInResponseToUserInput`, which logs the change (`recordUnautomatedParamChange`) only when the value
	// moves: a turn past the knob's end files no step, any other turn an undo step that undo takes back.
	it("files a gold knob's turn in the arrangement context's param editor as an undo step, and a turn past the knob's "
	   "end as none, as main's view does",
	   _ {
		am::Rig rig{K::ARRANGEMENT};
		am::ShimSide side{rig};
		opened(side);
		expect(automation_on_arranger_view()).to_be_true();
		open_editor();
		expect(static_cast<int>(automation_scene().mode())).to_equal(static_cast<int>(Mode::Param));
		const auto* editor = std::get_if<deluge::ui::scenes::automation::ParamEditor>(&automation_scene().editor());
		expect(editor).not_().to_be_null();
		if (editor == nullptr) {
			return;
		}
		const deluge::project::ParamAddress address = editor->address;
		const auto shown = [&] { return deluge::ports::automation_facts().shown_knob(address).value_or(-1); };
		actionLogger.deleteAllLogs();
		const int32_t before = shown();
		expect(before).to_equal(int32_t{64}, "the param at its knob's top");
		root().modEncoderAction(0, 3);
		(void)root().timerCallback();
		expect(shown()).to_equal(before, "a turn up moves nothing");
		expect(actionLogger.firstAction[BEFORE] == nullptr).to_equal(true, "and files no step");
		root().modEncoderAction(0, -3);
		(void)root().timerCallback();
		expect(shown()).to_be_less_than(before, "the turn down edits the arrangement's param");
		expect(actionLogger.firstAction[BEFORE] != nullptr).to_equal(true, "the turn an undo step");
		actionLogger.undo();
		(void)root().timerCallback();
		expect(shown()).to_equal(before, "undo takes the turn back");
	});

	it("flashes the interpolation shortcut every 3 s while it is on, at once as the menu view opens, and stops it as "
	   "the menu view closes, as main's does",
	   _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		open_editor();
		expect(automation_scene().interpolation()).to_be_true();
		// The flashes one frame of the scene asks for on pad (x, y), rendered at @p now.
		const auto flashes_at = [](uint32_t now, uint8_t x, uint8_t y) {
			deluge::ui::test::GridRig g;
			g.begin_tick(now);
			automation_scene().render_grid(g.frame);
			return static_cast<int>(
			    std::ranges::count_if(g.flashes.flashes(), [&](const deluge::ui::widgets::grid::PadFlash& f) {
				    return f.x == x && f.y == y;
			    }));
		};
		// Past the shell's own clock, so a frame the shell draws between ours flashes only where the blink restarted.
		const uint32_t t0 = shellRuntime().nowMs() + 1000000;
		using deluge::ui::scenes::automation::kInterpolationX;
		using deluge::ui::scenes::automation::kInterpolationY;
		using deluge::ui::scenes::automation::kPadSelectionX;
		using deluge::ui::scenes::automation::kPadSelectionY;
		using deluge::ui::scenes::automation::kToggleFlashMs;
		expect(flashes_at(t0, kInterpolationX, kInterpolationY)).to_equal(1);
		expect(flashes_at(t0 + 10, kInterpolationX, kInterpolationY)).to_equal(0);
		expect(flashes_at(t0 + kToggleFlashMs - 1, kInterpolationX, kInterpolationY)).to_equal(0);
		expect(flashes_at(t0 + kToggleFlashMs, kInterpolationX, kInterpolationY)).to_equal(1);
		expect(flashes_at(t0 + kToggleFlashMs, kPadSelectionX, kPadSelectionY)).to_equal(0, "pad selection is off");
		const std::optional<deluge::project::PluginParam> param = getCurrentClip()->selectedParam;
		expect(param.has_value()).to_be_true();
		if (!param) {
			return;
		}
		automation_enter_menu_view(*param, true);
		expect(automation_on_menu_view()).to_be_true();
		expect(flashes_at(t0 + kToggleFlashMs + 10, kInterpolationX, kInterpolationY)).to_equal(1, "the menu view opened");
		expect(flashes_at(t0 + kToggleFlashMs + 20, kInterpolationX, kInterpolationY)).to_equal(0);
		automation_leave_menu_view();
		expect(automation_on_menu_view()).to_be_false();
		// Stopped: the view's next frame starts it again at once.
		expect(flashes_at(t0 + kToggleFlashMs + 30, kInterpolationX, kInterpolationY)).to_equal(1, "the menu view closed");
		expect(flashes_at(t0 + kToggleFlashMs + 40, kInterpolationX, kInterpolationY)).to_equal(0);
		// Back to the overview from outside the view (another drum selected, the menu stepping off its param): `main`'s
		// `initParameterSelection` unsets the blink's timer and no `blinkShortcuts` follows, so it stays dark.
		automation_scene().show_overview();
		expect(flashes_at(t0 + kToggleFlashMs + 50, kInterpolationX, kInterpolationY)).to_equal(0, "the overview");
		expect(flashes_at(t0 + 2 * kToggleFlashMs + 50, kInterpolationX, kInterpolationY)).to_equal(0, "nor 3 s on");
		// SHIFT + SESSION's overview is `initParameterSelection` then `blinkShortcuts`: a flash at once, the next 3 s on.
		using deluge::ui::shell::ButtonId;
		uint32_t ms = diff::kFirstFrameMs + 1000;
		side.feed(diff::Step::press(ButtonId::Shift, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Session, true), ++ms);
		side.feed(diff::Step::press(ButtonId::Session, false), ++ms);
		side.feed(diff::Step::press(ButtonId::Shift, false), ++ms);
		expect(flashes_at(t0 + 2 * kToggleFlashMs + 60, kInterpolationX, kInterpolationY)).to_equal(1, "SHIFT+SESSION");
		expect(flashes_at(t0 + 3 * kToggleFlashMs + 50, kInterpolationX, kInterpolationY)).to_equal(0, "a new phase");
		expect(flashes_at(t0 + 3 * kToggleFlashMs + 60, kInterpolationX, kInterpolationY)).to_equal(1);
	});

	// `main`'s SELECT push opens the menu through `initParameterSelection`, whose `resetShortcutBlinking` unsets the
	// interpolation blink's timer, and nothing under the menu starts it again: only `focusRegained`, as the menu
	// closes, flashes it afresh.
	it("flashes no interpolation shortcut under the menu SELECT opens, and flashes it at once as the menu closes, as "
	   "main's does",
	   _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		open_editor();
		expect(automation_scene().interpolation()).to_be_true();
		const auto flashes_at = [](uint32_t now) {
			deluge::ui::test::GridRig g;
			g.begin_tick(now);
			automation_scene().render_grid(g.frame);
			return static_cast<int>(
			    std::ranges::count_if(g.flashes.flashes(), [](const deluge::ui::widgets::grid::PadFlash& f) {
				    return f.x == deluge::ui::scenes::automation::kInterpolationX
				           && f.y == deluge::ui::scenes::automation::kInterpolationY;
			    }));
		};
		using deluge::ui::scenes::automation::kToggleFlashMs;
		uint32_t ms = diff::kFirstFrameMs + 1000;
		side.feed(diff::Step::press(deluge::ui::shell::ButtonId::SelectEnc, true), ++ms);
		side.feed(diff::Step::press(deluge::ui::shell::ButtonId::SelectEnc, false), ++ms);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind, "SELECT opened the menu");
		const uint32_t t0 = shellRuntime().nowMs() + 1000000;
		expect(flashes_at(t0)).to_equal(0, "under the menu");
		expect(flashes_at(t0 + kToggleFlashMs)).to_equal(0);
		expect(flashes_at(t0 + 2 * kToggleFlashMs)).to_equal(0);
		shellHostUI.closeNow();
		expect(flashes_at(t0 + 2 * kToggleFlashMs + 10)).to_equal(1, "the menu closed");
	});

	// The menu SELECT opened moving onto a param: `main`'s `selectAutomationViewParameter` puts the view on the
	// param's lane and starts no blink, so the toggles stay dark until the menu closes.
	it("flashes no interpolation shortcut as the menu SELECT opened moves onto a param, as main's does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		open_editor();
		const auto flashes_at = [](uint32_t now) {
			deluge::ui::test::GridRig g;
			g.begin_tick(now);
			automation_scene().render_grid(g.frame);
			return static_cast<int>(
			    std::ranges::count_if(g.flashes.flashes(), [](const deluge::ui::widgets::grid::PadFlash& f) {
				    return f.x == deluge::ui::scenes::automation::kInterpolationX
				           && f.y == deluge::ui::scenes::automation::kInterpolationY;
			    }));
		};
		using deluge::ui::scenes::automation::kToggleFlashMs;
		const std::optional<deluge::project::PluginParam> param = getCurrentClip()->selectedParam;
		expect(param.has_value()).to_be_true();
		if (!param) {
			return;
		}
		uint32_t ms = diff::kFirstFrameMs + 1000;
		side.feed(diff::Step::press(deluge::ui::shell::ButtonId::SelectEnc, true), ++ms);
		side.feed(diff::Step::press(deluge::ui::shell::ButtonId::SelectEnc, false), ++ms);
		expect(stack().top().kind()).to_equal(menu::kMenuSceneKind, "SELECT opened the menu");
		expect(static_cast<int>(automation_scene().mode())).to_equal(static_cast<int>(Mode::Overview));
		// The menu's move onto a param reaches the view through its glue's `automation_select_param`.
		automation_select_param(*param, true);
		expect(static_cast<int>(automation_scene().mode()))
		    .to_equal(static_cast<int>(Mode::Param), "the menu's param shown under it");
		const uint32_t t0 = shellRuntime().nowMs() + 1000000;
		expect(flashes_at(t0)).to_equal(0, "under the menu, on its param");
		expect(flashes_at(t0 + kToggleFlashMs)).to_equal(0);
		expect(flashes_at(t0 + 2 * kToggleFlashMs)).to_equal(0);
		shellHostUI.closeNow();
		expect(flashes_at(t0 + 2 * kToggleFlashMs + 10)).to_equal(1, "the menu closed");
	});

	/// The flashes one frame of the scene asks for on pad (@p x, @p y), drawn at @p now.
	const auto pad_flashes_at = [](uint32_t now, uint8_t x, uint8_t y) {
		deluge::ui::test::GridRig g;
		g.begin_tick(now);
		automation_scene().render_grid(g.frame);
		return static_cast<int>(std::ranges::count_if(g.flashes.flashes(), [&](const deluge::ui::widgets::grid::PadFlash& f) {
			return f.x == x && f.y == y;
		}));
	};
	/// The flashes on the low-pass filter's shortcut pad (8, 7), the param editor's lane in these examples.
	const auto lpf_flashes_at = [pad_flashes_at](uint32_t now) { return pad_flashes_at(now, 8, 7); };
	/// Input straight to the scene, no frame drawn after it: pad (@p x, @p y) pressed or let go, SHIFT held or not.
	const auto scene_pad = [](uint8_t x, uint8_t y, bool on, bool shift) {
		(void)automation_scene().handle(
		    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad,
		                               .x = x,
		                               .y = y,
		                               .velocity = static_cast<uint8_t>(on ? 64 : 0),
		                               .on = on},
		    deluge::ui::shell::UiContext{{}, {}, shift, false, shellRuntime().nowMs(), deluge::ui::scenes::deluge_profile()});
	};
	/// Button @p b pressed or let go, straight to the scene, no frame drawn after it.
	const auto scene_button = [](deluge::ui::shell::ButtonId b, bool on) {
		(void)automation_scene().handle(
		    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = on, .button = b},
		    deluge::ui::shell::UiContext{{}, {}, false, false, shellRuntime().nowMs(), deluge::ui::scenes::deluge_profile()});
	};
	/// The selected param's shortcut blink on pad (@p x, @p y) started at @p t0 and run to a quiet point of its cycle
	/// (1.5 s on, between the 1 s flash and the next cycle's): a restart flashes 20 ms after the frame that starts it,
	/// the old phase not. The flashes at that quiet point.
	const auto blink_from = [pad_flashes_at](uint32_t t0, uint8_t x, uint8_t y) {
		automation_scene().reset_shortcut_blinking();
		(void)pad_flashes_at(t0, x, y);
		return pad_flashes_at(t0 + 1500, x, y);
	};

	// `main`'s `focusRegained`, as a UI over the view closes, clears `parameterShortcutBlinking` and runs
	// `blinkShortcuts`: the selected param's shortcut starts its blink afresh.
	it("starts the selected param's shortcut blink afresh as a menu over the view closes, as main's does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		open_editor();
		const uint32_t t0 = shellRuntime().nowMs() + 1000000;
		expect(blink_from(t0, 8, 7)).to_equal(0, "between the cycle's flashes");
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, false, false)).to_be_true();
		shellHostUI.closeNow();
		(void)lpf_flashes_at(t0 + 1520);
		expect(lpf_flashes_at(t0 + 1540)).to_equal(1, "the blink started again as the menu closed");
	});

	// `main`'s `handleParameterSelection` runs `resetParameterShortcutBlinking` and `blinkShortcuts` on every
	// selection, the param already shown included.
	it("starts the selected param's shortcut blink afresh when SHIFT selects the param already shown, as main's does",
	   _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		open_editor();
		const uint32_t t0 = shellRuntime().nowMs() + 1000000;
		expect(blink_from(t0, 8, 7)).to_equal(0, "between the cycle's flashes");
		scene_pad(8, 7, true, true);
		scene_pad(8, 7, false, true);
		expect(static_cast<int>(automation_scene().mode())).to_equal(static_cast<int>(Mode::Param));
		(void)lpf_flashes_at(t0 + 1520);
		expect(lpf_flashes_at(t0 + 1540)).to_equal(1, "the blink started again with the selection");
	});

	// `main`'s AFFECT ENTIRE in the note editor ends with `blinkShortcuts`, which leaves a running param blink alone
	// (`parameterShortcutBlinking`): the velocity shortcut keeps its phase through the fold.
	it("keeps the velocity shortcut's blink phase as AFFECT ENTIRE folds the note editor, as main's does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		(void)root().padAction(17, 0, 64);
		(void)root().padAction(15, 1, 64);
		(void)root().padAction(15, 1, 0);
		(void)root().padAction(17, 0, 0);
		(void)root().timerCallback();
		expect(static_cast<int>(automation_scene().mode())).to_equal(static_cast<int>(Mode::Note), "the note editor");
		const uint32_t t0 = shellRuntime().nowMs() + 1000000;
		expect(blink_from(t0, 15, 1)).to_equal(0, "between the cycle's flashes");
		scene_button(deluge::ui::shell::ButtonId::AffectEntire, true);
		scene_button(deluge::ui::shell::ButtonId::AffectEntire, false);
		expect(automation_scene().folded()).to_be_true("folded");
		(void)pad_flashes_at(t0 + 1520, 15, 1);
		expect(pad_flashes_at(t0 + 1540, 15, 1)).to_equal(0, "no restart at the fold");
		(void)pad_flashes_at(t0 + 3200, 15, 1);
		expect(pad_flashes_at(t0 + 3220, 15, 1)).to_equal(1, "the next cycle's flash on the old phase");
	});

	// `main`'s `TimelineView::scrollFinished` ends legacy's horizontal scroll (a row-length turn's, under an audition):
	// the root view drawn again over the pads the scroll left.
	it("takes the pads back as legacy's horizontal scroll under it ends, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		open_editor();
		// What the scroll left on the main pads: another view's grid.
		constexpr Color kLeft{1, 2, 3};
		for (auto& row : PadLEDs::image) {
			std::fill_n(row, kDisplayWidth, kLeft);
		}
		(void)deluge::base::notify::dirty().drain();
		root().scrollFinished();
		const deluge::base::notify::DirtySet asked = deluge::base::notify::dirty().drain();
		expect(asked.has(deluge::base::notify::Dirty::GridMain)).to_be_true("the main pads asked for");
		expect(asked.has(deluge::base::notify::Dirty::GridSidebar))
		    .to_be_false("not the sidebar, as main's uiNeedsRendering(root, 0xFFFFFFFF, 0)");
		size_t left = 0;
		for (const auto& row : PadLEDs::image) {
			left += static_cast<size_t>(std::count(row, row + kDisplayWidth, kLeft));
		}
		expect(left).to_equal(size_t{0}, "the scene's pads back on the grid");
	});

	// `main`'s Vertical turn in the note editor menu (`SoundEditor::verticalEncoderAction` →
	// `handleNoteEditorVerticalEncoderAction`) scrolls the clip's rows, and the automation view's audition column
	// follows in its next frame.
	it("repaints its pads as a Vertical turn in the note editor menu over it scrolls the clip's rows, as main does", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		uint32_t ms = diff::kFirstFrameMs + 1000;
		const auto feed = [&](const diff::Step& step) {
			side.feed(step, ++ms);
			(void)side.frame(++ms);
		};
		using deluge::ui::shell::ButtonId;
		feed(diff::Step::pad(8, 7, true));
		feed(diff::Step::pad(8, 7, false));
		feed(diff::Step::press(ButtonId::Shift, true));
		feed(diff::Step::pad(0, 7, true));
		feed(diff::Step::pad(0, 7, false));
		feed(diff::Step::press(ButtonId::Shift, false));
		feed(diff::Step::pad(4, 3, true));
		feed(diff::Step::press(ButtonId::SelectEnc, true));
		feed(diff::Step::press(ButtonId::SelectEnc, false));
		feed(diff::Step::pad(4, 3, false));
		expect(static_cast<int>(note_mode()))
		    .to_equal(static_cast<int>(MenuNoteMode::NoteEditor), "the note editor menu");
		(void)deluge::base::notify::dirty().drain();
		(void)shellHostUI.verticalEncoderAction(2);
		const deluge::base::notify::DirtySet asked = deluge::base::notify::dirty().drain();
		expect(asked.has(deluge::base::notify::Dirty::GridSidebar)).to_be_true("the audition column drawn again");
		// The next frame's audition column: the held pad's row, scrolled 2 up from row 3, lit purple as `main`'s
		// sidebar draws an auditioned row, and the row it left dark.
		deluge::ui::test::GridRig g;
		g.begin_tick(shellRuntime().nowMs() + 1000);
		automation_scene().render_grid(g.frame);
		constexpr uint8_t kAuditionColumn = kDisplayWidth + 1;
		const Color at5 = g.grid.at(kAuditionColumn, 5);
		const Color at7 = g.grid.at(kAuditionColumn, 7);
		expect(std::array{at5.r, at5.g, at5.b}).to_equal(std::array<uint8_t, 3>{128, 0, 128}, "(17,5) purple");
		expect(std::array{at7.r, at7.g, at7.b}).to_equal(std::array<uint8_t, 3>{0, 0, 0}, "(17,7) dark");
		shellHostUI.closeNow();
	});

	/// The param editor opened, a pad of its lane written (an undo step the view made), then CLIP out of the view; the
	/// address of the editor's lane.
	const auto edit_then_leave = [root, open_editor](am::ShimSide& side) {
		open_editor();
		const auto* editor = std::get_if<deluge::ui::scenes::automation::ParamEditor>(&automation_scene().editor());
		const std::optional<deluge::project::ParamAddress> lane =
		    editor != nullptr ? std::optional{editor->address} : std::nullopt;
		(void)root().padAction(2, 4, 64);
		(void)root().padAction(2, 4, 0);
		(void)root().timerCallback();
		uint32_t ms = diff::kFirstFrameMs + 1000;
		side.feed(diff::Step::press(deluge::ui::shell::ButtonId::Clip, true), ++ms);
		side.feed(diff::Step::press(deluge::ui::shell::ButtonId::Clip, false), ++ms);
		return lane;
	};

	// `main`'s undo goes back to the view the step was made in: `ActionLogger::revert` takes ENTER_AUTOMATION_VIEW and
	// `change_root(deluge::ui::scenes::root_kind::kAutomation)`, whose `opened` keeps the context the view last showed.
	it("comes back through an undo from the instrument clip view on the clip context and the editor it left", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		const std::optional<deluge::project::ClipAddress> clip = automation_scene().clip();
		const std::optional<deluge::project::ParamAddress> lane = edit_then_leave(side);
		expect(lane.has_value()).to_be_true("the editor opened");
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip}, "CLIP left the view");
		(void)actionLogger.undo();
		(void)root().timerCallback();
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation}, "the undo re-enters the view");
		expect(automation_on_arranger_view()).to_be_false();
		expect(automation_scene().clip() == clip).to_equal(true, "on the clip it left");
		expect(static_cast<int>(automation_scene().mode())).to_equal(static_cast<int>(Mode::Param));
		const auto* editor = std::get_if<deluge::ui::scenes::automation::ParamEditor>(&automation_scene().editor());
		expect(editor != nullptr && std::optional{editor->address} == lane).to_equal(true, "on the lane it left");
		expect(automation_scene().next_from() == deluge::ui::scenes::bind::AutomationEntry::From::CLIP)
		    .to_equal(true, "no entry left requested");
	});

	it("opens an undo's re-entry on the context it resumes, not on an entry asked for before the switch away", _ {
		am::Rig rig{K::SYNTH};
		am::ShimSide side{rig};
		opened(side);
		(void)edit_then_leave(side);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip}, "CLIP left the view");
		// An entry asked for that no open took: the arranger's, its switch going elsewhere.
		automation_scene().open_on({.from = deluge::ui::scenes::bind::AutomationEntry::From::ARRANGEMENT,
		                            .mode = deluge::ui::scenes::bind::AutomationEntry::Mode::OVERVIEW},
		                           [] { change_root(deluge::ui::scenes::root_kind::kInstrumentClip); });
		(void)actionLogger.undo();
		(void)root().timerCallback();
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation}, "the undo re-enters the view");
		expect(automation_on_arranger_view()).to_be_false("on the clip context it resumes");
		expect(static_cast<int>(automation_scene().mode())).to_equal(static_cast<int>(Mode::Param), "on its editor");
	});

	// An undo from the arranger of a step the view made in its arrangement context: `main`'s `ArrangerView::opened`
	// took the view off the arrangement (`onArrangerView = false`), so the view answers as a clip screen and
	// `ActionLogger::revert` takes ARRANGEMENT_TO_CLIP_MINDER: the current clip's own view, the automation view on
	// its clip context for a clip that shows it.
	it("comes back through an undo from the arranger on the clip context, as main's view left the arrangement", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::ShimSide side{rig};
		opened(side);
		expect(automation_on_arranger_view()).to_be_true();
		expect(edit_then_leave(side).has_value()).to_be_true("the editor opened");
		expect(deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kArranger)).to_be_true("CLIP left the view for the arranger");
		for (::Clip* clip : currentSong->live.clips.session_clips) {
			clip->onAutomationClipView = true;
		}
		expect(actionLogger.firstAction[BEFORE] != nullptr).to_equal(true, "the pad's write an undo step");
		actionLogger.undo();
		(void)root().timerCallback();
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation}, "the undo re-enters the view");
		expect(automation_on_arranger_view()).to_be_false("on the clip context");
		expect(automation_scene().clip().has_value()).to_be_true("on the current clip");
	});

	it("comes back as the root a song load opens, on the loaded song's clip context, though the view showed the arrangement", _ {
		for (const K kind : {K::SYNTH, K::KIT, K::MIDI, K::CV, K::AUDIO}) {
			am::Rig rig{K::ARRANGEMENT};
			am::ShimSide side{rig};
			opened(side);
			expect(automation_on_arranger_view()).to_be_true();
			shellHostUI.uisTakenDown();
			expect(stack().depth()).to_equal(size_t{0});
			rig.reseed(kind);
			currentSong->runtimeView.inClipMinderViewOnLoad = true;
			setUIForNewSong(currentSong);
			const std::string name = std::string{std::to_string(static_cast<int>(kind))};
			expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation}, name);
			expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation}, name);
			expect(stack().depth()).to_equal(size_t{1}, name);
			expect(stack().top().kind()).to_equal(kAutomationSceneKind, name);
			expect(automation_on_arranger_view()).to_be_false(name);
			using deluge::ui::scenes::automation::ContextKind;
			const ContextKind clip_context = kind == K::AUDIO ? ContextKind::AudioClip : ContextKind::InstrumentClip;
			expect(static_cast<int>(automation_scene().automation_context().kind))
			    .to_equal(static_cast<int>(clip_context), name);
			expect(automation_scene().clip().has_value()).to_be_true(name);
		}
	});

	// A load that fails once the UIs are down puts the surviving song's root back (`setUIForLoadedSong` alone): the
	// song is the one the arrangement context was entered on, so the view comes back in it.
	it("comes back as the root a failed load restores, in the arrangement context the view showed", _ {
		am::Rig rig{K::ARRANGEMENT};
		am::ShimSide side{rig};
		opened(side);
		expect(automation_on_arranger_view()).to_be_true();
		shellHostUI.uisTakenDown();
		currentSong->runtimeView.inClipMinderViewOnLoad = true;
		getCurrentClip()->onAutomationClipView = true;
		setUIForLoadedSong(currentSong);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kAutomation});
		expect(stack().depth()).to_equal(size_t{1});
		expect(automation_on_arranger_view()).to_be_true();
		expect(static_cast<int>(automation_scene().automation_context().kind))
		    .to_equal(static_cast<int>(deluge::ui::scenes::automation::ContextKind::Arrangement));
	});

});

describe shell_root_view_readouts("the tempo and the song's key, shown by the scene on top", $ {
	using deluge::base::notify::Dirty;
	namespace ar = deluge::ui::test::arranger;
	namespace diff = deluge::ui::test::differential;

	/// What an action raised: whether it asked the song's screen to draw again, and the text of each popup.
	struct Shown {
		int32_t redraws = 0;
		std::vector<std::string> popups;
		/// The first popup's text, empty with none.
		[[nodiscard]] std::string first() const { return popups.empty() ? std::string{} : popups.front(); }
	};
	const auto showing = [](const auto& action) {
		(void)deluge::base::notify::dirty().drain();
		deluge::base::notify::Notice drop;
		while (deluge::base::notify::notices().pop(drop)) {}
		action();
		Shown shown;
		shown.redraws = deluge::base::notify::dirty().drain().has(Dirty::Oled) ? 1 : 0;
		while (deluge::base::notify::notices().pop(drop)) {
			shown.popups.emplace_back(drop.text);
		}
		return shown;
	};
	const auto tempo = [showing] { return showing([] { playbackHandler.commandDisplayTempo(); }); };
	const auto key = [showing] { return showing([] { currentSong->displayCurrentRootNoteAndScaleName(); }); };
	const auto key_name = [] {
		etl::string<40> name;
		currentSong->getCurrentRootNoteAndScaleName(name);
		return std::string{name.c_str()};
	};
	/// The arranger's song, the scene's root view its root.
	const auto open_arranger = [](ar::ShimSide& side) {
		side.song = ar::SongKind::ARRANGED;
		side.playing = false;
		side.enter();
		(void)side.frame(diff::kFirstFrameMs);
	};

	it("shows both on the session's screen, with no popup", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		const Shown t = tempo();
		expect(t.redraws).to_equal(1);
		expect(t.popups.size()).to_equal(size_t{0});
		const Shown k = key();
		expect(k.redraws).to_equal(1);
		expect(k.popups.size()).to_equal(size_t{0});
	});

	it("shows both on the arranger's song screen, with no popup", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		open_arranger(side);
		const Shown t = tempo();
		expect(t.redraws).to_equal(1);
		expect(t.popups.size()).to_equal(size_t{0});
		const Shown k = key();
		expect(k.redraws).to_equal(1);
		expect(k.popups.size()).to_equal(size_t{0});
	});

	it("shows the key on the arranger's screen and the tempo in a popup while an instance is held alone", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		open_arranger(side);
		(void)deluge::gui::ui::shellRootView.padAction(1, 0, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(static_cast<int32_t>(deluge::ui::scenes::arranger::arranger_scene().holding_instance_alone())).to_equal(1);
		const Shown t = tempo();
		expect(t.redraws).to_equal(0);
		expect(t.popups.size()).to_equal(size_t{1});
		expect(t.first().substr(0, 7)).to_equal(std::string{"Tempo: "});
		const Shown k = key();
		expect(k.redraws).to_equal(1);
		expect(k.popups.size()).to_equal(size_t{0});
		(void)deluge::gui::ui::shellRootView.padAction(1, 0, 0);
	});

	it("puts the tempo back on the arranger's screen while the knobs' stutter runs under a held instance", _ {
		// `origin/main:src/deluge/playback/playback_handler.cpp` `displayTempoBPM` takes the popup only when the UI
		// mode is the hold alone, and a stutter adds a mode bit to it.
		ar::Rig rig;
		ar::ShimSide side{rig};
		open_arranger(side);
		(void)deluge::gui::ui::shellRootView.padAction(1, 0, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		deluge::ui::scenes::spec::hold(deluge::ui::shell::Gesture::Stuttering);
		const Shown t = tempo();
		expect(t.redraws).to_equal(1);
		expect(t.popups.size()).to_equal(size_t{0});
		deluge::ui::scenes::spec::let_go(deluge::ui::shell::Gesture::Stuttering);
		const Shown after = tempo();
		expect(after.redraws).to_equal(0);
		expect(after.popups.size()).to_equal(size_t{1});
		(void)deluge::gui::ui::shellRootView.padAction(1, 0, 0);
	});

	it("pops both up over an instrument clip's screen", _ {
		Guard guard;
		ClipHostGuard host;
		deluge::ui::test::keyboard::Rig r;
		expect(open_instrument_clip_root(r)).to_equal(true);
		const Shown t = tempo();
		expect(t.redraws).to_equal(0);
		expect(t.popups.size()).to_equal(size_t{1});
		expect(t.first().substr(0, 7)).to_equal(std::string{"Tempo: "});
		const Shown k = key();
		expect(k.redraws).to_equal(0);
		expect(k.popups.size()).to_equal(size_t{1});
		expect(k.first()).to_equal(key_name());
	});

	it("pops both up over the session while a menu is open over it", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_equal(true);
		const Shown t = tempo();
		expect(t.redraws).to_equal(0);
		expect(t.popups.size()).to_equal(size_t{1});
		const Shown k = key();
		expect(k.redraws).to_equal(0);
		expect(k.popups.size()).to_equal(size_t{1});
		expect(k.first()).to_equal(key_name());
		shellHostUI.closeNow();
	});

	it("pops both up over a permanent popup, on the session as on the arranger", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		deluge::hid::display::OLED::drawPermanentPopupLookingText("EXPORTING");
		const Shown t = tempo();
		expect(t.redraws).to_equal(0);
		expect(t.popups.size()).to_equal(size_t{1});
		const Shown k = key();
		expect(k.redraws).to_equal(0);
		expect(k.popups.size()).to_equal(size_t{1});
		deluge::hid::display::OLED::clearMainImage();
	});

	it("shows a transposing note's key once, and only on a song screen", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		MIDITranspose::controlMethod = MIDITransposeControlMethod::CHROMATIC;
		const auto transpose = [showing](int32_t note) {
			return showing([note] { MIDITranspose::doTranspose(true, note); });
		};
		(void)transpose(62);
		expect(transpose(64).redraws).to_equal(1); // another root than the last shown
		expect(transpose(64).redraws).to_equal(0); // the same one
		expect(transpose(62).redraws).to_equal(1);
		// Under a menu it shows nothing and records nothing, so the root it passed by shows on the way back.
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_equal(true);
		const Shown over = transpose(64);
		expect(over.redraws).to_equal(0);
		expect(over.popups.size()).to_equal(size_t{0});
		shellHostUI.closeNow();
		expect(transpose(64).redraws).to_equal(1);
	});
});
// clang-format on

// clang-format off
describe shell_root_view_tempo_turn("the tempo encoder's turn, through the UIs the shell hosts", $ {
	namespace ar = deluge::ui::test::arranger;
	namespace diff = deluge::ui::test::differential;

	/// The popups the notices carry since the last call, first text each.
	const auto popup_texts = [] {
		std::vector<std::string> texts;
		deluge::base::notify::Notice drop;
		while (deluge::base::notify::notices().pop(drop)) {
			texts.emplace_back(drop.text);
		}
		return texts;
	};
	/// The first seven characters of the first popup, empty with none.
	const auto head = [](const std::vector<std::string>& texts) {
		return texts.empty() ? std::string{} : texts.front().substr(0, 7);
	};
	const auto turn = [] { deluge::hid::encoders::tempoTurned(*getCurrentUI(), 1, false, false); };
	const auto timer_tick = [] { return currentSong->getTimePerTimerTickRounded(); };

	// `origin/main:src/deluge/deluge.cpp` reads the buttons and pads first, then runs `interpretEncoders`, so a press
	// handled in a pass is held when the pass's turn is handled; the shell takes a press into its held set as it is
	// fed, not at its next tick.
	it("sees a TAP TEMPO press handled in the same pass before the turn", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		(void)popup_texts();
		const uint32_t before = timer_tick();
		deluge::ui::test::session::legacy_hold(deluge::ui::shell::ButtonId::TapTempo, true);
		(void)getCurrentUI()->buttonAction(deluge::ui::test::session::legacy_button(deluge::ui::shell::ButtonId::TapTempo), true);
		turn();
		deluge::ui::test::session::legacy_hold(deluge::ui::shell::ButtonId::TapTempo, false);
		const std::vector<std::string> texts = popup_texts();
		expect(texts.size()).to_equal(size_t{1});
		expect(head(texts)).to_equal(std::string{"Swing: "});
		expect(timer_tick()).to_equal(before);
	});

	it("turns the tempo under a menu over the root: its popup first, then the edit", _ {
		Guard guard;
		deluge::ui::test::session::Rig r{deluge::ui::test::session::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_equal(true);
		(void)popup_texts();
		const uint32_t before = timer_tick();
		turn();
		const std::vector<std::string> texts = popup_texts();
		expect(texts.size()).to_equal(size_t{1});
		expect(head(texts)).to_equal(std::string{"Tempo: "});
		expect(timer_tick()).to_equal(before);
		turn();
		expect(timer_tick()).not_().to_equal(before);
		shellHostUI.closeNow();
	});

	// The arranger is not the song's screen while an instance is held alone (`RootFacts::song_screen`), so the tempo is
	// shown in a popup first, as on any screen that is not the song's.
	it("shows the tempo in a popup and edits nothing on a turn while an arranger instance is held", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.playing = false;
		side.enter();
		(void)side.frame(diff::kFirstFrameMs);
		(void)deluge::gui::ui::shellRootView.padAction(1, 0, 64);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		expect(static_cast<int32_t>(deluge::ui::scenes::arranger::arranger_scene().holding_instance_alone())).to_equal(1);
		// The tempo as a plain show of it reads, to tell a turn that edits it from one that only shows it: an edit
		// at a held instance lands on the arrangement's tempo there, not on the song's tick.
		deluge::base::notify::popup_slot_taken();
		(void)popup_texts();
		playbackHandler.commandDisplayTempo();
		const std::vector<std::string> shown = popup_texts();
		expect(shown.size()).to_equal(size_t{1});
		deluge::base::notify::popup_slot_taken();
		turn();
		const std::vector<std::string> first = popup_texts();
		expect(first.size()).to_equal(size_t{1});
		expect(first.front()).to_equal(shown.front());
		turn();
		const std::vector<std::string> second = popup_texts();
		expect(second.size()).to_equal(size_t{1});
		expect(second.front()).not_().to_equal(shown.front());
		(void)deluge::gui::ui::shellRootView.padAction(1, 0, 0);
	});
});
// clang-format on

// clang-format off
describe shell_root_view_takes("a take's clip becomes current by the UI's decision", $ {
	namespace session_rig = deluge::ui::test::session;
	namespace notify = deluge::base::notify;
	using notify::Dirty;

	/// A take begins on @p clip: the clip's own start of linear recording, as the session's and the arrangement's both reach.
	const auto begin_take = [](::Clip* clip) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)clip->beginLinearRecording(setupModelStackWithTimelineCounter(memory, currentSong, clip), 0);
	};
	/// The session offers @p clip the chance to record linearly, with RECORD armed.
	const auto offer_take = [](::Clip* clip) {
		playbackHandler.recording = RecordingMode::NORMAL;
		const bool begun = ::session.giveClipOpportunityToBeginLinearRecording(clip, 0, 0);
		playbackHandler.recording = RecordingMode::OFF;
		return begun;
	};
	/// The song's clips: 0 and 1 share a synth, 2 plays another.
	const auto clip_at = [](size_t i) { return currentSong->live.clips.session_clips[static_cast<int32_t>(i)]; };
	const auto current_is = [](const ::Clip* clip) { return currentSong->getCurrentClip() == clip; };
	/// The clip view as the root, the clip current: no scene is opened, as the readers here are the legacy answers.
	const auto clip_view_root = [](::Clip* current) {
		currentSong->setCurrentClip(current);
		seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		(void)deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kInstrumentClip); // the clip view's scene the shell's root, as a view's opening makes it
		(void)notify::dirty().drain();
	};

	it("makes a take's clip current when the song view is the root", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		currentSong->setCurrentClip(clip_at(0));
		begin_take(clip_at(2));
		expect(current_is(clip_at(2))).to_equal(true);
	});

	it("makes a take's clip current when nothing is the root", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		nullifyUIs();
		currentSong->setCurrentClip(clip_at(0));
		begin_take(clip_at(2));
		expect(current_is(clip_at(2))).to_equal(true);
	});

	it("makes a take's clip current when the arranger is the root", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		seat_root(deluge::ui::scenes::root_kind::kArranger);
		currentSong->setCurrentClip(clip_at(0));
		begin_take(clip_at(2));
		expect(current_is(clip_at(2))).to_equal(true);
	});

	it("keeps the viewed clip current when a clip view is the root", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_view_root(clip_at(0));
		begin_take(clip_at(2));
		expect(current_is(clip_at(0))).to_equal(true);
	});

	it("follows a take on the viewed clip's output in a clip view, and repaints the grid", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_view_root(clip_at(0));
		expect(offer_take(clip_at(1))).to_equal(true);
		expect(current_is(clip_at(1))).to_equal(true);
		const notify::DirtySet raised = notify::dirty().drain();
		expect(raised.has(Dirty::GridMain)).to_equal(true);
		expect(raised.has(Dirty::GridSidebar)).to_equal(true);
	});

	it("does not follow a take on another output in a clip view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_view_root(clip_at(0));
		expect(offer_take(clip_at(2))).to_equal(true);
		expect(current_is(clip_at(0))).to_equal(true);
	});

	it("does not follow a take under a menu over the clip view, which is not a clip screen", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_view_root(clip_at(0));
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_equal(true);
		expect(offer_take(clip_at(1))).to_equal(true);
		shellHostUI.closeNow();
		expect(current_is(clip_at(0))).to_equal(true);
	});

	it("repaints the clip's row, and does not follow, when the song view is the root", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		currentSong->setCurrentClip(clip_at(0));
		(void)notify::dirty().drain();
		expect(offer_take(clip_at(1))).to_equal(true);
		expect(notify::dirty().drain().has(Dirty::ClipContent)).to_equal(true);
	});

	it("repaints nothing of the clip's row when a clip view is the root and the output differs", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_view_root(clip_at(0));
		expect(offer_take(clip_at(2))).to_equal(true);
		expect(notify::dirty().drain().has(Dirty::ClipContent)).to_equal(false);
	});

	/// The undone take's clip playing in the session, current or not, as the undo meets it.
	struct Undo {
		explicit Undo(::Clip* clip) {
			playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
			currentPlaybackMode = &::session;
			clip->activeIfNoSolo = true;
			take = deluge::edits::TakeBegan{deluge::project::ClipId{clip->id()}};
		}
		~Undo() { playbackHandler.playbackState = 0; }
		Undo(const Undo&) = delete;
		Undo& operator=(const Undo&) = delete;
		void revert() { deluge::edits::take_handler()->undo(*currentSong, take); }
		deluge::edits::TakeFact take;
	};

	it("keeps the viewed clip active when its take's start is undone in a clip view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_view_root(clip_at(0));
		Undo undo{clip_at(0)};
		undo.revert();
		expect(currentSong->isClipActive(clip_at(0))).to_equal(true);
	});

	it("stops the current clip when its take's start is undone in the song view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		expect(open_session_root()).to_equal(true);
		currentSong->setCurrentClip(clip_at(0));
		Undo undo{clip_at(0)};
		undo.revert();
		expect(currentSong->isClipActive(clip_at(0))).to_equal(false);
	});

	it("stops a clip that is not the current one when its take's start is undone in a clip view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_view_root(clip_at(0));
		Undo undo{clip_at(2)};
		undo.revert();
		expect(currentSong->isClipActive(clip_at(2))).to_equal(false);
	});
	/// With no host (a render or export with no UI) a take is handled as main handled it with nothing on the UI stack.
	struct NoHost {
		NoHost() { deluge::base::notify::set_outcome_host(nullptr); }
		~NoHost() { deluge::base::notify::set_outcome_host(&deluge::ports::handleOutcome); }
		NoHost(const NoHost&) = delete;
		NoHost& operator=(const NoHost&) = delete;
	};

	it("makes a take's clip current with no host, as main did with no root", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		nullifyUIs();
		currentSong->setCurrentClip(clip_at(0));
		NoHost no_host;
		begin_take(clip_at(2));
		expect(current_is(clip_at(2))).to_equal(true);
	});

	it("stops the current clip when its take's start is undone with no host, as main did with an empty UI stack", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		nullifyUIs();
		currentSong->setCurrentClip(clip_at(0));
		NoHost no_host;
		Undo undo{clip_at(0)};
		undo.revert();
		expect(currentSong->isClipActive(clip_at(0))).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(shell_root_view_spec, shell_root_view_spec_body, shell_root_view_performance, shell_root_view_keyboard,
            shell_root_view_instrument_clip, shell_root_view_session, shell_root_view_arranger,
            shell_root_view_automation, shell_root_view_readouts, shell_root_view_tempo_turn, shell_root_view_takes)
