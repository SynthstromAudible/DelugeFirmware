/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "gui/ui/shell_guest_services.h"
#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/param_names.h"
#include "gui/ui/song_menus.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/button.h"
#include "model/clip/instrument_clip_minder.h"
#include "processing/stem_export/stem_export.h"
#include "util/notify.h"

#include "board_config.h"
#include "board_controls.hpp"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_guest_note_session.h"

#include "gui/ui/menu_view_of.h"

#include "gui/ui/browser_host.h"
#include "gui/ui/save_browsers.h"
#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/keyboard_facts.h"
#include "gui/ui/shell_host/ports.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/ui_receivers.h"
#include "model//clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound.h"
#include "processing/sound/source_resources.h"
#include "project/device_settings.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/while_recording.h"
#include "storage/load/song_loader.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/browser/browser_kind.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/marker/marker_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/midi_device.h"
#include "ui/scenes/menu/nodes/multi_range.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/recorder/recorder_scene.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/scenes/services/edit_presenter.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/load_save_presenter.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/mod_knobs.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/view_state.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/scenes/slicing/slicer_scene.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "util/menu_entry.h"
#include "util/sample_preview_open.h"
#include "util/sound_menu_open.h"

#include "base/notify/notice_queue.h"
#include "project/instrument_slot.h"
#include "project/setting_group.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/menu/context.h"
#include <etl/string.h>
import std.compat;
import deluge.midi.device;
import deluge.midi.device_id;
import deluge.midi.wire;
import deluge.ui.l10n;
import deluge.host.midi.control;

using deluge::storage::load::songLoader;

namespace deluge::gui::ui {
namespace {

/// @brief The three services, in the one order their constructors allow.
///
/// `learn` first because `GlobalControls` takes a `LearnMode&` and a real application passes the
/// same `MidiLearn` it also puts in `Services::midi_learn` (`GlobalControls`'s constructor);
/// member order is what makes that reference valid rather than a promise. Same shape as
/// `tests/integration/ui/scenes/scene_scripts_spec.cpp`'s `RealServices`, which is the level-2 demonstration of
/// this wiring.
struct GuestServices {
	deluge::ui::scenes::services::MidiLearn learn;
	deluge::ui::scenes::services::ModKnobs knobs;
	deluge::ui::scenes::services::GlobalControls controls;
	deluge::ui::scenes::services::LoadSavePresenter loadSave;
	deluge::ui::scenes::services::EditPresenter edits;

	explicit GuestServices(deluge::ui::shell::Shell& shell)
	    : learn(shell.stack()),
	      knobs(deluge::ui::scenes::overlay::param_popup_scene(), shell.stack(), shell.lowering(), kDelugeControls),
	      controls(shell.stack(), shell.lowering(), learn) {
		// The knobs' focus requests and owners resolve against the app's song; until a set of knobs is installed over
		// them, these are the ones the firmware shows.
		deluge::gui::shell_host::install_knob_resolvers(knobs);
		knobs.set_publishing(true);
	}
};

/// @brief The one set, built on first use over `shellHostUI`'s own `Shell`.
///
/// A function-local static rather than a namespace-scope object, for the reason
/// `deluge::ui::scenes::menu_scene()` gives: it must not participate in static-initialisation order across
/// translation units, and `shellHostUI` -- whose `SceneStack` and `InputLowering` these three hold
/// references to -- is a global in another one. The first call happens at boot, long after every
/// global is constructed.
GuestServices& guestServices() {
	static GuestServices services{deluge::gui::ui::shellRuntime().shell()};
	return services;
}

/// @brief Is the performance view the root.
bool rootIsPerformance() {
	return getRootUI() == &performanceView;
}

/// @brief Give the knobs their `ViewState` block, read from the legacy views now.
void setKnobViewState(GuestServices& services) {
	// The questions about *which legacy view is on screen* that a service in `src/ui/scenes` has no way to ask. Each
	// field is its own doc comment's legacy expression, evaluated here.
	deluge::ui::scenes::services::ModKnobs::ViewState knobView;
	knobView.in_automation_editor = automation_is(getRootUI()) && automation_in_automation_editor();
	knobView.automation_on_arranger = automation_on_arranger_view();
	knobView.root_is_performance = rootIsPerformance();
	knobView.root_is_clip_minder = rootUIIsClipMinderScreen();
	knobView.mod_button_ui_mode_in_range = deluge::gui::shell_host::mod_button_ui_mode_in_range();
	knobView.root_is_timeline_view = rootIsTimelineView();
	services.knobs.set_view_state(knobView);
}

/// @brief Give the knobs and the global controls the two `ViewState` blocks, read from the legacy views now.
void setViewStates(GuestServices& services) {
	setKnobViewState(services);

	deluge::ui::scenes::services::GlobalControls::ViewState controlView;
	// `currentUIIsClipMinderScreen()` (`gui/ui/ui.cpp`) rather than the bare
	// `getCurrentUI()->toClipMinder()` the field's doc quotes from `origin/main:src/deluge/gui/views/view.cpp`: it is
	// the same question with a null guard on it. While nothing is open (a song swap, or a spec that opens no UI)
	// `getCurrentUI()` (`gui/ui/ui.cpp`) answers `emptyStackUI`, whose `toClipMinder()` is null; main's answers
	// `lastUIBeforeNullifying`, which can itself be null (`origin/main:src/deluge/gui/ui/ui.cpp`).
	controlView.current_ui_is_clip_minder = currentUIIsClipMinderScreen();
	controlView.root_is_performance = rootIsPerformance();
	controlView.root_greyout = deluge::gui::menuRootGreyout();
	controlView.loading_song = songLoader.isLoadingSong();
	controlView.current_ui_is_song_or_arranger =
	    getCurrentUI() == static_cast<UI*>(&sessionView) || arrangerIs(getCurrentUI());
	// `ui_mode` is left at `UiMode::None` for the same reason and with a stronger one behind it:
	// there is no total mapping from legacy's 47-value `currentUIMode` bitfield onto the port's
	// enum, and `GlobalControls`'s own doc says `MidiLearn` is deliberately not settable through
	// this struct because `effective_ui_mode()` takes that from `LearnMode::active()` instead
	// (`GlobalControls::ViewState`'s doc). Every arm that reads it is inside the
	// `View::buttonAction` group, which `GlobalControls::handle` gates on
	// `stack_.input_top().is_root()` (`GlobalControls::handle`) -- and the guest's only
	// tenant, `MenuScene`, is not a root scene. So no arm that reads `ui_mode` is reachable under
	// the guest. Uncovered, and named as uncovered.
	services.controls.set_view_state(controlView);
}

} // namespace

void handOffGuestOverlays(uint32_t now_ms, bool popups_stay) {
	// The kit-global-FX latch goes with the menu, as `exitCompletely` clears it.
	clearMenuKitGlobalFx();
	// The automation view's follow of the closing menu's last move goes with the menu (`closeGuest` has applied the
	// flush's settings already). On the tick's close path the drain after `Shell::tick` has emptied it.
	(void)deluge::ui::scenes::menu_scene().take_transition();
	if (popups_stay) {
		return; // the knob popup stays over the root with the notices
	}
	if (const std::optional<deluge::ui::scenes::overlay::ShownPopup> shown =
	        deluge::ui::scenes::overlay::param_popup_scene().hand_off(now_ms)) {
		deluge::base::notify::notice_notification(shown->name, shown->value);
	}
}

namespace {
/// The installed set: null names the guest's own.
PLACE_SDRAM_BSS deluge::ui::scenes::services::ModKnobs* g_shared_knobs = nullptr;
PLACE_SDRAM_BSS deluge::ui::scenes::services::GlobalControls* g_shared_controls = nullptr;
PLACE_SDRAM_BSS deluge::ui::scenes::services::MidiLearn* g_shared_learn = nullptr;
} // namespace

deluge::ui::scenes::services::ModKnobs& sharedModKnobs() {
	return g_shared_knobs != nullptr ? *g_shared_knobs : guestServices().knobs;
}

deluge::ui::scenes::services::GlobalControls& sharedGlobalControls() {
	return g_shared_controls != nullptr ? *g_shared_controls : guestServices().controls;
}

deluge::ui::scenes::services::MidiLearn& sharedMidiLearn() {
	return g_shared_learn != nullptr ? *g_shared_learn : guestServices().learn;
}

void learnNoteOn(deluge::midi::DeviceId device, int32_t channel_or_zone, int32_t note, int32_t velocity) {
	sharedMidiLearn().note_on_received(device, channel_or_zone, note, velocity);
}

void learnCc(deluge::midi::DeviceId device, int32_t channel_or_zone, int32_t cc, int32_t value) {
	sharedMidiLearn().cc_received(device, channel_or_zone, cc, value);
}

bool armFlashOn() {
	return sharedGlobalControls().clip_arm_flash_on();
}

void requestPlayAlert() {
	sharedGlobalControls().request_play_alert();
}

bool takeDoneStemExport() {
	return sharedGlobalControls().take_done_stem_export();
}

void installSharedServices(deluge::ui::scenes::services::ModKnobs* knobs,
                           deluge::ui::scenes::services::GlobalControls* controls,
                           deluge::ui::scenes::services::MidiLearn* learn) {
	// The knobs the firmware shows are the ones that speak for the UI to the model.
	sharedModKnobs().set_publishing(false);
	g_shared_knobs = knobs;
	sharedModKnobs().set_publishing(true);
	g_shared_controls = controls;
	g_shared_learn = learn;
}

deluge::ui::scenes::services::NoteEditSession& shared_note_edit_session() {
	// Who holds what for note editing: the clip views' edit pads, through `note_edit_seam.h`. Only the UI tier reads
	// it, so it sits in SDRAM, off the audio tier's SRAM budget; it is constant-initialised to all zeros there.
	PLACE_SDRAM_BSS static deluge::ui::scenes::services::NoteEditSession session;
	// Which note surface owns edits is part of what the engine's decisions are made of (a menu's note editor).
	session.set_owner_observer(&send_engine_decisions);
	return session;
}

bool rootIsTimelineView() {
	UI* const root = getRootUI();
	return instrumentClipIs(root) || automation_is(root) || arrangerIs(root) || root == &audioClipView;
}

void refreshKnobsForRoot() {
	GuestServices& services = guestServices();
	services.knobs.set_ports(&deluge::gui::shell_host::host_ports());
	services.knobs.set_model(currentSong != nullptr ? &currentSong->project : nullptr);
	setKnobViewState(services);
}

namespace {
/// @brief Every service that reads the song, pointed at @p song (null for none).
void setServicesSong(const deluge::project::Song* song) {
	GuestServices& services = guestServices();
	services.learn.set_model(song);
	services.controls.set_model(song);
	services.knobs.set_model(song);
	// The holds name the song's rows, so they go with it. A refresh on a song (a root switch, a menu opening over the
	// clip) keeps them: a pad held through it is still held.
	if (song == nullptr) {
		shared_note_edit_session().reset();
		shared_arrangement_follow().reset();
	}
}
} // namespace

namespace {
PLACE_SDRAM_BSS bool g_learn_was_active = false;
} // namespace

void mirrorShellLearnUiMode() {
	mirrorLearnUiMode(guestServices().learn.active(), g_learn_was_active);
}

void mirrorLearnUiMode(bool active, bool& was_active) {
	if (active == std::exchange(was_active, active)) {
		return;
	}
	if (active && currentUIMode == UI_MODE_NONE) {
		currentUIMode = UI_MODE_MIDI_LEARN;
	}
	else if (!active && currentUIMode == UI_MODE_MIDI_LEARN) {
		currentUIMode = UI_MODE_NONE;
	}
}

void forgetShellServicesSong() {
	// A learn under way names its held thing by the outgoing song's ids, which the next song's reuse.
	guestServices().learn.end();
	// A LOAD or SAVE hold ends with the UIs it was held over, as legacy's UI mode goes with them.
	guestServices().controls.end_load_save_hold();
	setServicesSong(nullptr);
}

void refreshShellRootFacts() {
	setServicesSong(currentSong != nullptr ? &currentSong->project : nullptr);
	setViewStates(guestServices());
	deluge::ui::scenes::menu_scene().set_root_facts(deluge::gui::menuRootGreyout(), getRootUI() == &keyboardScreen,
	                                                automation_is(getRootUI()));
	// After the root's scene opened: the automation view's context, which decides its target, is set there.
	send_play_target();
}

bool routeTempoTurn(int8_t offset) {
	// `isOLEDSessionView` of `origin/main:src/deluge/playback/playback_handler.cpp`'s `tempoEncoderAction`.
	GuestServices& services = guestServices();
	deluge::ui::scenes::services::GlobalControls::ViewState state = services.controls.view_state();
	state.shows_song_screen =
	    getCurrentUI() == static_cast<UI*>(&sessionView) || arrangerShowsSongScreen(getCurrentUI());
	services.controls.set_view_state(state);
	ShellRuntime& runtime = deluge::gui::ui::shellRuntime();
	return runtime.shell().route_tempo_turn(offset, runtime.nowMs());
}

bool menuCurrent() {
	return getCurrentUI() == &shellHostUI
	       && &deluge::gui::ui::shellRuntime().shell().stack().input_top() == &deluge::ui::scenes::menu_scene();
}

bool settingsMenuOverRoot() {
	deluge::ui::shell::SceneStack& stack = deluge::gui::ui::shellRuntime().shell().stack();
	return stack.has_input_scene_above_root() && &stack.input_top() == &deluge::ui::scenes::menu_scene()
	       && deluge::ui::scenes::menu_scene().menu_context().root
	              == deluge::ui::scenes::menu::MenuContext::Root::Settings;
}

bool soundMenuOpen() {
	return menuCurrent()
	       && deluge::ui::scenes::menu_scene().menu_context().root
	              != deluge::ui::scenes::menu::MenuContext::Root::Settings;
}

namespace {
/// The guest's answer to "does the sample preview sound", published by the guest's tick for the audio tier, which
/// renders the preview drum and may not walk the guest's scene stack while the interaction tier changes it.
std::atomic<bool> guestPreviewSounds{false};
} // namespace

bool rangePickerOpen() {
	return soundMenuOpen()
	       && deluge::ui::scenes::menu_scene().focused() == &deluge::ui::scenes::menu::nodes::multi_range;
}

bool drumSelectionFrozenBy(uint8_t raw_kind, uint16_t which) {
	const auto kind = static_cast<deluge::ui::shell::SceneKind>(raw_kind);
	if (kind == deluge::ui::scenes::browser::kBrowserSceneKind) {
		return which == static_cast<uint16_t>(deluge::ui::scenes::browser::BrowserId::Sample);
	}
	if (kind == deluge::ui::scenes::rename::kRenameSceneKind) {
		return which == static_cast<uint16_t>(deluge::ui::scenes::rename::TargetId::Drum);
	}
	return kind == deluge::ui::scenes::marker::kMarkerSceneKind;
}

bool clearsTickSquaresOver(uint8_t raw_kind) {
	const auto kind = static_cast<deluge::ui::shell::SceneKind>(raw_kind);
	return kind == deluge::ui::scenes::rename::kRenameSceneKind
	       || kind == deluge::ui::scenes::browser::kBrowserSceneKind
	       || kind == deluge::ui::scenes::slicing::kSlicerSceneKind
	       || kind == deluge::ui::scenes::marker::kMarkerSceneKind;
}

bool drumSelectionFrozen() {
	if (getCurrentUI() != &shellHostUI) {
		return false;
	}
	const deluge::ui::shell::Scene& top = deluge::gui::ui::shellRuntime().shell().stack().input_top();
	uint16_t which = 0;
	if (&top == &deluge::ui::scenes::browser::browser_scene()) {
		which = static_cast<uint16_t>(deluge::ui::scenes::browser::browser_scene().browser_id());
	}
	else if (&top == &deluge::ui::scenes::rename::rename_scene()) {
		which = static_cast<uint16_t>(deluge::ui::scenes::rename::rename_scene().target_id());
	}
	return drumSelectionFrozenBy(static_cast<uint8_t>(top.kind()), which);
}

bool rangeDependentMenuOpen() {
	if (getCurrentUI() != &shellHostUI) {
		return false;
	}
	const deluge::ui::shell::Scene* top = &deluge::gui::ui::shellRuntime().shell().stack().input_top();
	const auto& browser = deluge::ui::scenes::browser::browser_scene();
	if ((top == &browser && browser.browser_id() == deluge::ui::scenes::browser::BrowserId::Sample)
	    || top == &deluge::ui::scenes::recorder::recorder_scene()) {
		return true;
	}
	if (!soundMenuOpen()) {
		return false;
	}
	const deluge::ui::scenes::menu::Node* node = deluge::ui::scenes::menu_scene().focused();
	return node != nullptr && (node->range_dependent || node == &deluge::ui::scenes::menu::nodes::multi_range);
}

bool noteWithinCurrentRange(int32_t untransposed) {
	if (!rangeDependentMenuOpen()) {
		return true;
	}
	// `SoundEditor::isUntransposedNoteWithinRange` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), on the guest's
	// source and range.
	const deluge::ui::scenes::menu::MenuContext& ctx = deluge::ui::scenes::menu_scene().menu_context();
	if (currentSong == nullptr || !ctx.addresses.slot || ctx.source_index < 0 || ctx.source_index >= kNumSources
	    || ctx.range_index < 0) {
		return false;
	}
	::Sound* sound = deluge::bridge::soundAt(*currentSong, *ctx.addresses.slot);
	if (sound == nullptr) {
		return false;
	}
	SourceResources& source = sound->sourceResources[ctx.source_index];
	if (std::ssize(source.ranges) <= 1 || ctx.range_index >= std::ssize(source.ranges)) {
		return false;
	}
	// `getRangeIndex`, not `getRange`: this runs for every visible pad on each redraw, and `getRange` also moves the
	// source's `defaultRangeI`, which the picker opens on.
	return source.ranges.getElement(source.getRangeIndex(untransposed + sound->getTranspose()))
	       == source.ranges.getElement(ctx.range_index);
}

void changeRangeForNote(int32_t note) {
	if (rangePickerOpen()) {
		(void)deluge::ui::scenes::menu_scene().select_range_for_note(note);
	}
}

namespace {
/// The menu's source and range at the last guest tick, which `refreshShellRangeDisplay` compares against.
int32_t lastRangeShown = -1;
int32_t lastRangeSource = -1;
/// Whether the root drew the range highlight at the last guest tick: it goes when the guest leaves the range-dependent
/// item, as a menu move re-renders legacy's root.
bool lastHighlighting = false;
/// How many ranges the source had: an insert or delete re-renders the root even where the range index stays.
int32_t lastRangeCount = -1;
/// The edges of the range shown: an edge edit moves them and re-renders the keyboard, as legacy's
/// `MultiRange::selectEncoderAction` does on every arm; the clip view is left as it was.
int32_t lastRangeBottom = -1;
int32_t lastRangeTop = -1;
/// The menu's screen at the last guest tick: `SoundEditor::beginScreen` re-renders the root's range display on every
/// screen change (`possibleChangeToCurrentRangeDisplay`), which redraws a kit's selected-drum pad for affect-entire.
const deluge::ui::scenes::menu::Node* lastScreen = nullptr;
} // namespace

void refreshMenuModeGates() {
	// A record count-in or a stem export held a mode of its own in `main`, which neither gate names.
	const bool engine = engine_mode_active();
	const bool selectAndBack =
	    !engine
	    && (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_AUDITIONING
	        || currentUIMode == UI_MODE_NOTES_PRESSED || currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR
	        || currentUIMode == UI_MODE_STUTTERING);
	deluge::ui::scenes::menu_scene().set_host_mode_gates(
	    {.learn = !engine && currentUIMode == UI_MODE_NONE, .select_and_back = selectAndBack});
}

bool menuLearnMode() {
	return deluge::ui::scenes::menu_scene().learn_mode();
}

void refreshShellRangeDisplay() {
	const deluge::ui::scenes::menu::MenuContext& ctx = deluge::ui::scenes::menu_scene().menu_context();
	const bool open = soundMenuOpen();
	const int32_t range = open ? ctx.range_index : -1;
	const int32_t source = open ? ctx.source_index : -1;
	const bool highlighting = rangeDependentMenuOpen();
	const int32_t count = open ? deluge::ui::scenes::menu::range_count(ctx) : -1;
	const int32_t bottom = range > 0 ? deluge::ui::scenes::menu::range_top_note(ctx, range - 1) : -1;
	const int32_t top = range >= 0 ? deluge::ui::scenes::menu::range_top_note(ctx, range) : -1;
	const deluge::ui::scenes::menu::Node* screen = open ? deluge::ui::scenes::menu_scene().focused() : nullptr;
	const bool edges_only = range == lastRangeShown && source == lastRangeSource && highlighting == lastHighlighting
	                        && count == lastRangeCount && screen == lastScreen;
	if (edges_only && bottom == lastRangeBottom && top == lastRangeTop) {
		return;
	}
	lastRangeShown = range;
	lastRangeSource = source;
	lastHighlighting = highlighting;
	lastRangeCount = count;
	lastRangeBottom = bottom;
	lastRangeTop = top;
	lastScreen = screen;
	// An edge moved: `MultiRange::selectEncoderAction`'s edge arm re-renders the keyboard and nothing else, so the
	// clip view's sidebar keeps the highlight it had.
	RootUI* root = getRootUI();
	if (edges_only) {
		if (root == &keyboardScreen) {
			uiNeedsRendering(&keyboardScreen, 0xFFFFFFFF, 0);
		}
		return;
	}
	// `SoundEditor::possibleChangeToCurrentRangeDisplay`.
	if (root == &keyboardScreen) {
		uiNeedsRendering(&keyboardScreen, 0xFFFFFFFF, 0);
	}
	else if (root != nullptr && root->getUIContextType() == UIType::INSTRUMENT_CLIP) {
		uiNeedsRendering(root, 0, 0xFFFFFFFF);
	}
}

std::optional<int32_t> dxColumnFlashRow() {
	if (!soundMenuOpen()) {
		return std::nullopt;
	}
	return deluge::ui::scenes::menu_scene().dx_column_flash(deluge::gui::ui::shellRuntime().nowMs());
}

void refreshShellDxColumn() {
	static std::optional<int32_t> lastFlashRow;
	const std::optional<int32_t> row = dxColumnFlashRow();
	if (row == lastFlashRow) {
		return;
	}
	lastFlashRow = row;
	// `blinkSideColumn`'s `uiNeedsRendering(&keyboardScreen, 0, 0xFFFFFFFF)`: the sidebar alone.
	if (getRootUI() == &keyboardScreen) {
		uiNeedsRendering(&keyboardScreen, 0, 0xFFFFFFFF);
	}
}

void refreshShellSamplePreviewSounds() {
	const deluge::ui::shell::Scene* top = &deluge::gui::ui::shellRuntime().shell().stack().input_top();
	const auto& browser = deluge::ui::scenes::browser::browser_scene();
	const auto& menu = deluge::ui::scenes::context_menu::context_menu_scene();
	using deluge::ui::scenes::context_menu::DescriptorId;
	const bool sounds = (top == &browser && browser.browser_id() == deluge::ui::scenes::browser::BrowserId::Sample)
	                    || (top == &menu
	                        && (menu.descriptor_id() == DescriptorId::SampleBrowserKit
	                            || menu.descriptor_id() == DescriptorId::SampleBrowserSynth))
	                    || top == &deluge::ui::scenes::slicing::slicer_scene();
	guestPreviewSounds.store(sounds, std::memory_order_relaxed);
}

void forgetMenuContext() {
	deluge::ui::scenes::menu_scene().forget_context();
}

void endShellRecorderTakeForTeardown() {
	deluge::ui::scenes::recorder::recorder_scene().taken_down();
}

bool samplePreviewUIOpen() {
	return getCurrentUI() == &shellHostUI && guestPreviewSounds.load(std::memory_order_relaxed);
}

std::optional<ActionResult> forwardMenuSaveButton(deluge::hid::Button b, bool on) {
	if (b != deluge::hid::button::SAVE || !soundMenuOpen()) {
		return std::nullopt;
	}
	// `SoundEditor::buttonAction`'s SAVE arm; `soundMenuOpen` is its `!inSettingsMenu()`.
	const Clip* clip = rootUIIsClipMinderScreen() ? getCurrentClip() : nullptr;
	const bool instrument_clip_view = clip != nullptr && clip->type == ClipType::INSTRUMENT;
	if (on && currentUIMode == UI_MODE_NONE && !engine_mode_active() && instrument_clip_view) {
		if (Buttons::isShiftButtonPressed()) {
			deluge::ui::scenes::menu_scene().delete_range_press();
		}
		else {
			(void)deluge::gui::ui::openPresetSaveBrowser();
		}
	}
	return ActionResult::DEALT_WITH;
}

std::optional<ActionResult> forwardMenuAffectEntire(deluge::hid::Button b, bool on) {
	if (b != deluge::hid::button::AFFECT_ENTIRE || !menuCurrent()) {
		return std::nullopt;
	}
	const Clip* clip = rootUIIsClipMinderScreen() ? getCurrentClip() : nullptr;
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT || activeNoteMode() != NoteModeKind::None) {
		return std::nullopt;
	}
	deluge::ui::scenes::menu::MenuScene& menu = deluge::ui::scenes::menu_scene();
	// Both arms act on a press from no mode, which a record count-in or a stem export was in `main`.
	const bool engine = engine_mode_active();
	if (menu.takes_affect_entire()) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE && !engine) {
				currentUIMode = UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR;
				menu.set_affect_entire_hold(true);
			}
		}
		else if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR) {
			deluge::gui::shell_host::rewrite_view_leds();
			currentUIMode = UI_MODE_NONE;
			menu.set_affect_entire_hold(false);
		}
		return ActionResult::DEALT_WITH;
	}
	if (on && engine) {
		return ActionResult::DEALT_WITH;
	}
	const ActionResult result = instrumentClipMinder().InstrumentClipMinder::buttonAction(b, on);
	menu.set_clip_affect_entire(static_cast<const InstrumentClip*>(clip)->affectEntire);
	shellHostUI.refreshRootFacts();
	return result;
}

void readSoundMenuValueAgain() {
	if (menuCurrent()) {
		deluge::ui::scenes::menu_scene().read_value_again();
	}
}

void mpeZonesPotentiallyUpdated() {
	if (menuCurrent()
	    && deluge::ui::scenes::menu_scene().focused()
	           == &deluge::ui::scenes::menu::nodes::mpe_zone_num_member_channels) {
		deluge::ui::scenes::menu_scene().read_value_again();
	}
}

bool guestKnobsSeeAutomationEditor() {
	return guestServices().knobs.view_state().in_automation_editor;
}

void wireShellGuestServices() {
	GuestServices& services = guestServices();
	installUiReceivers();
	ShellHostUI::setCloseHook(&handOffGuestOverlays);
	// From boot on, not from the first open: the slicer's and the drum creator's state is dropped on a teardown
	// whether the guest is up or not.
	setUITeardownHook([] { shellHostUI.uisTakenDown(); });
	wireShellKitGlobalShortcuts();
	// The export's progress popup gives way to a context menu over it (its cancel window).
	stemExport.setProgressPopupHeld(&contextMenuIsUp);

	// The app's ports and the record of the song it plays, which the learn, the global controls and the knobs act
	// through and read.
	services.learn.set_ports(&deluge::gui::shell_host::host_ports());
	services.learn.set_model(currentSong != nullptr ? &currentSong->project : nullptr);
	services.controls.set_ports(&deluge::gui::shell_host::host_ports());
	services.controls.set_model(currentSong != nullptr ? &currentSong->project : nullptr);
	// `Buttons::buttonAction` runs its tail after the guest and the root views decline a button.
	services.controls.set_host_runs_tail(true);
	services.knobs.set_ports(&deluge::gui::shell_host::host_ports());
	services.knobs.set_model(currentSong != nullptr ? &currentSong->project : nullptr);
	// The clip the views have open, which the global buttons and MIDI learn ask about.
	deluge::ui::scenes::services::view_state().set_current_view(
	    currentSong != nullptr ? deluge::gui::menuViewOf(currentSong->getCurrentClip())
		                       : deluge::ui::scenes::services::MenuView{});

	setViewStates(services);

	// The browser's host: what the browser scene asks to load, claim, import, slice, delete or preview.
	wireShellBrowserHost();

	// The ports the overlays read: the count-in's transport and the screensaver's device settings.
	deluge::gui::shell_host::install_scene_ports();
	// The clip-arm flash the audio clip view's macros column reads and re-arms.
	deluge::ui::scenes::audio_clip::audio_clip_scene().set_global_controls(&services.controls);
	// The SAVE and LOAD holds the performance view's layout chords end.
	deluge::ui::scenes::performance::performance_scene().set_global_controls(&services.controls);
	// The clip-arm flash the keyboard view's session column reads and re-arms.
	deluge::ui::scenes::keyboard::keyboard_scene().set_global_controls(&services.controls);
	// MIDI learn, which the session's pads offer targets to, and the global controls, told the session's mode: the
	// session scene draws and takes the sidebar under the performance view already.
	deluge::ui::scenes::session::session_scene().set_learn(&services.learn);
	deluge::ui::scenes::session::session_scene().set_controls(&services.controls);
	// The same for the arranger, which offers its audition pads to learn.
	deluge::ui::scenes::arranger::arranger_scene().set_learn(&services.learn);
	deluge::ui::scenes::arranger::arranger_scene().set_controls(&services.controls);
	// The automation view's clip sidebar flashes its learnable pads with MIDI learn.
	deluge::ui::scenes::automation::automation_scene().set_learn(&services.learn);
	deluge::ui::scenes::automation::automation_scene().set_controls(&services.controls);
	// The instrument clip view offers its pads and the shortcuts to learn, and reads the SAVE and LOAD holds.
	deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_learn(&services.learn);
	deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_controls(&services.controls);

	// Installs the services into the guest's `Shell`. Safe over a live set:
	// it re-seats `services_`, the `Router`'s copy and the deduplicated tick list together, so a
	// second call neither double-ticks nor strands a slot (`ui/shell/shell.h`'s `set_services`).
	deluge::gui::ui::shellRuntime().shell().set_services({.mod_knobs = &services.knobs,
	                                                      .global_controls = &services.controls,
	                                                      .midi_learn = &services.learn,
	                                                      .load_save = &services.loadSave,
	                                                      .edits = &services.edits});
	// The engines' outcomes: the synchronous half here, the presenters above at tick.
	deluge::gui::shell_host::installEngineHost();
}

void wireShellClipCloneViews() {
	deluge::model::setAudioClipCloneFollower([](uint32_t from, uint32_t to) {
		using deluge::ui::scenes::services::ViewKey;
		deluge::ui::scenes::services::view_state().copy_view(ViewKey{.kind = ViewKey::Kind::AUDIO_CLIP, .id = from},
		                                                     ViewKey{.kind = ViewKey::Kind::AUDIO_CLIP, .id = to});
	});
}

} // namespace deluge::gui::ui

namespace deluge::gui {

deluge::ui::scenes::services::Follow& shared_arrangement_follow() {
	// The arrangement's play-cursor follow, read by the arranger's frames and the playback side's hooks. Only the UI
	// tier reads it, so it sits in SDRAM, off the audio tier's SRAM budget; it is constant-initialised to all zeros
	// there, which is its first state.
	PLACE_SDRAM_BSS static deluge::ui::scenes::services::Follow follow;
	return follow;
}

} // namespace deluge::gui

namespace deluge::gui::ui {
namespace {

using deluge::host::midi::control::Arrival;
using deluge::host::midi::control::Control;
using deluge::host::midi::control::Edge;
using deluge::host::midi::control::Target;
using deluge::midi::Kind;
using deluge::project::GlobalCommand;

/// What MIDI follow reads of the screen, as the song, arranger, performance and automation views show it.
class HostFollowView final : public deluge::host::midi::control::FollowView {
public:
	Clip* selected_clip() override {
		RootUI* rootUI = getRootUI();
		UIType uiType = UIType::NONE;
		if (rootUI) {
			uiType = rootUI->getUIType();
		}
		switch (uiType) {
		case UIType::SESSION:
			// in the song view, a clip pad held controls that clip
			return sessionClipForLayout();
		case UIType::ARRANGER:
			return arrangerClipForSelection();
		case UIType::PERFORMANCE:
			// in the arranger performance view, a held audition pad controls its row's clip
			if (currentSong->persistentView.lastClipInstanceEnteredStartPos != -1) {
				return arrangerClipForSelection();
			}
			return nullptr;
		case UIType::AUTOMATION:
			if (automation_on_arranger_view()) {
				return arrangerClipForSelection();
			}
			return getCurrentClip();
		default:
			return getCurrentClip();
		}
	}
	bool holding_row() override { return arrangerHoldingRow(); }
	void cant_control(const deluge::bridge::RuntimeParam& param) override {
		etl::string<40> popupMsg;
		const char* name = deluge::gui::shell_host::getParamDisplayName(param);
		if (name != deluge::ui::l10n::c_str(deluge::ui::l10n::TextId::None)) {
			popupMsg.append("Can't control: \n");
			popupMsg.append(name);
		}
		deluge::base::notify::notice(std::string_view(popupMsg));
	}
	bool immediate() override { return shellRuntime().shell().lowering().shift(); }
	bool shows_written_param(Clip* clip, const deluge::project::ParamAddress& address, int32_t knob_pos) override {
		const std::optional<deluge::bridge::ParamLane> lane =
		    deluge::bridge::paramLaneFollowingTake(*currentSong, address);
		if (!lane) {
			return false;
		}
		RootUI* rootUI = getRootUI();
		if (automation_is(rootUI)) {
			// the clip written is the one the automation view must be editing, for the same param
			return automation_possibly_refresh_editor_grid(clip, address);
		}
		if (rootUI == &performanceView) {
			const auto [kind, id] = *lane;
			const std::optional<deluge::project::ParamTarget> target =
			    deluge::bridge::targetOf(deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE, kind, id);
			return target && performanceViewShowsParam(target->id, knob_pos);
		}
		return false;
	}
};

/// What of a received MIDI message is the user's input: MIDI learn goes to the current UI, which routes it through the
/// shell's scenes and falls back to legacy's own learn; a global command goes to the shell's `GlobalControls`.
class HostUiReceivers final : public deluge::host::midi::control::UiReceivers {
public:
	bool learn(deluge::midi::GroupRef from, const Arrival& arrival) override {
		const deluge::midi::Message& m = arrival.message;
		// the channel, or the zone the shim found it in, as learn records note-ons and CCs
		const int32_t corz = arrival.zone.value_or(m.channel);
		switch (m.kind) {
		case Kind::NoteOn:
			return getCurrentUI()->noteOnReceivedForMidiLearn(from, corz, m.data1, m.data2);
		case Kind::ControlChange:
			return getCurrentUI()->ccReceivedForMidiLearn(from, corz, m.data1, m.data2);
		case Kind::ProgramChange:
			return getCurrentUI()->pcReceivedForMidiLearn(from, m.channel, m.data1);
		case Kind::PitchBend:
			return getCurrentUI()->pitchBendReceivedForMidiLearn(from, m.channel, m.data1, m.data2);
		default:
			return false;
		}
	}

	void mapping(const Target& target, Edge edge) override {
		if (edge != Edge::Press) {
			return;
		}
		const bool shift = shellRuntime().shell().lowering().shift();
		if (const auto* section = std::get_if<deluge::project::SectionLaunchTarget>(&target)) {
			playbackHandler.midiMappingPressed(*section);
		}
		else if (const auto* mute = std::get_if<deluge::project::ClipMuteTarget>(&target)) {
			playbackHandler.midiMappingPressed(*mute, shift);
		}
	}

	deluge::host::midi::control::FollowView& follow_view() override { return follow_; }

	deluge::project::WhileRecording while_recording() override { return userWriteWhileRecording(); }

	void incoming_note(int32_t note, uint8_t value) override {
		deluge::gui::shell_host::highlight_incoming_note(note, value);
	}

	void norns_note(int32_t note, uint8_t value) override { deluge::gui::shell_host::light_norns_note(note, value); }

	void command(GlobalCommand command, Edge edge, const Control& control) override {
		const bool on = edge == Edge::Press;
		sharedGlobalControls().midi_command(command, on, control.number, shellRuntime().nowMs());
		if (command == GlobalCommand::SHIFT) {
			// Legacy's readers still ask `Buttons`, and its LED is the command's own.
			Buttons::commandToggleShift(on);
			indicator_leds::setLedState(indicator_leds::LED::SHIFT, Buttons::isShiftButtonPressed());
		}
	}

private:
	HostFollowView follow_;
};

} // namespace

void installUiReceivers() {
	static HostUiReceivers receivers;
	sharedGlobalControls().set_ports(&deluge::gui::shell_host::host_ports());
	deluge::host::midi::control::set_ui_receivers(&receivers);
}

} // namespace deluge::gui::ui
