#include "gui/ui/legacy_ui_modes.h"

#include "definitions_cxx.hpp"
#include "gui/ui/load_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui/undo_navigation.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/midi_transpose.h"
#include "model/action/action_logger.h"
#include "model/fx/stutter_gesture.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/note_edit_seam.h"
#include "processing/stem_export/stem_export.h"
#include "project/play_request.h"
#include "storage/flash_storage.h"
#include "storage/load/song_loader.h"

import std.compat;

namespace deluge::gui::ui {

namespace {
/// The UI modes notes record in, besides none: what `origin/main:src/deluge/playback/playback_handler.cpp`'s
/// `noteRecordingUIModes` lists but for the count-in and the stem export, which are no UI mode here (the engine reads
/// them itself).
constexpr uint32_t kNoteRecordingModes[] = {UI_MODE_HORIZONTAL_ZOOM, UI_MODE_HORIZONTAL_SCROLL, UI_MODE_AUDITIONING, 0};

/// The UI modes a stutter begins in, besides none: `stutterUIModes` of
/// `origin/main:src/deluge/model/mod_controllable/mod_controllable_audio.cpp` `ModControllableAudio::beginStutter`,
/// less `UI_MODE_HOLDING_ARRANGEMENT_ROW`, which this tree does not define. The count-in and the stem export are no UI
/// mode here: the engine refuses a stutter during either itself.
constexpr uint32_t kStutterModes[] = {UI_MODE_CLIP_PRESSED_IN_SONG_VIEW, UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION,
                                      UI_MODE_AUDITIONING, 0};

/// Whether the UI has no overlay up that an undo step is not meant for: it shows the root; or the note editor, the
/// note-row editor, the pattern load or the scale list is up, whose edits are undoable. An empty stack (a song load)
/// has no root: `getRootUI()` answers null against the empty-stack UI.
bool steps_allowed_by_ui() {
	return getCurrentUI() == getRootUI() || deluge::ports::note_edit::note_editor_open()
	       || deluge::ports::note_edit::note_row_editor_open() || patternLoadOpen() || scaleListOpen();
}
} // namespace

void send_engine_decisions() {
	playbackHandler.set_note_recording_allowed(isUIModeWithinRange(kNoteRecordingModes));
	actionLogger.set_steps_allowed(steps_allowed_by_ui());
	deluge::model::set_stutter_allowed(isUIModeWithinRange(kStutterModes));
	deluge::gui::ui::send_step_gates();
}

bool engine_mode_active() {
	return playbackHandler.count_in_active() || stemExport.running();
}

void publish_ui_mode(uint32_t mode, bool on) {
	if (on) {
		enterUIMode(mode);
	}
	else {
		exitUIMode(mode);
	}
}

void set_ui_mode(uint32_t mode) {
	currentUIMode = mode;
}

bool ui_mode_held(uint32_t mode) {
	return isUIModeActive(mode);
}

bool ui_mode_is(uint32_t mode) {
	return currentUIMode == mode;
}

bool loading_gate_held() {
	return isUIModeActive(UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES) && !deluge::storage::load::songLoader.arm_engaged();
}

bool loading_gate_is() {
	return currentUIMode == UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES && !deluge::storage::load::songLoader.arm_engaged();
}

namespace {
/// The UI modes the RECORD toggle works in, besides none.
constexpr uint32_t kRecordToggleModes[] = {UI_MODE_HORIZONTAL_ZOOM, UI_MODE_HORIZONTAL_SCROLL, UI_MODE_AUDITIONING, 0};
} // namespace

bool record_toggle_allowed() {
	return isUIModeWithinRange(kRecordToggleModes) && !rootUIRefusesRecordToggle() && !stemExport.running();
}

bool midi_tap_allowed() {
	return getCurrentUI() == getRootUI() && currentUIMode == UI_MODE_NONE && !engine_mode_active();
}

bool reversion_allowed() {
	return actionLogger.allowedToDoReversion();
}

bool loop_allowed() {
	return reversion_allowed() || playbackHandler.count_in_active();
}

void end_save_load_hold() {
	const bool save = currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON;
	currentUIMode = UI_MODE_NONE;
	indicator_leds::setLedState(save ? IndicatorLED::SAVE : IndicatorLED::LOAD, false);
}

void end_save_hold() {
	currentUIMode = UI_MODE_NONE;
	indicator_leds::setLedState(IndicatorLED::SAVE, false);
}

bool clip_minder_current() {
	return getCurrentUI()->toClipMinder() != nullptr;
}

bool clip_view_current() {
	return instrumentClipIs(getCurrentUI());
}

bool automation_root_current() {
	return automation_is(getRootUI());
}

bool performance_root_current() {
	return getRootUI() == &performanceView;
}

bool root_is_session_view() {
	return getRootUI() == &sessionView;
}

bool root_is_song_or_arranger() {
	return root_is_session_view() || arrangerIs(getRootUI());
}

void exit_midi_transpose_scale_mode_if_idle() {
	if (engine_mode_active() || currentUIMode != UI_MODE_NONE
	    || getRootUI()->getUIContextType() != UIType::INSTRUMENT_CLIP) {
		return;
	}
	MIDITranspose::exitScaleModeForMIDITransposeClips();
}

bool device_colours_follow_clip() {
	return !engine_mode_active()
	       && (isUIModeActive(UI_MODE_NONE) || isUIModeActive(UI_MODE_MIDI_LEARN)
	           || isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW));
}

bool knob_indicator_blinking() {
	return indicator_leds::isKnobIndicatorBlinking(0) || indicator_leds::isKnobIndicatorBlinking(1);
}

deluge::project::PlayRequest play_request() {
	const bool restart = FlashStorage::accessibilityShortcuts
	                         ? Buttons::isButtonPressed(deluge::hid::button::CROSS_SCREEN_EDIT)
	                         : Buttons::isButtonPressed(deluge::hid::button::X_ENC);
	std::optional<int32_t> held;
	if (arrangerHoldingInstance()) {
		held = arrangerLastInteractedArrangementPos();
	}
	const bool idle = (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)
	                  && getCurrentUI() == getRootUI();
	return {.restart_shortcut = restart, .held_pos = held, .allow_count_in = idle};
}

void send_play_target() {
	RootUI* const root = getRootUI();
	deluge::project::PlayTarget target{};
	if (root == nullptr) {
		// Between songs: the session, or the arrangement its last clip was entered from.
	}
	else if (arrangerIs(root)) {
		target = {.from = deluge::project::PlayFrom::Arrangement, .arrangement_screen = true};
	}
	else if (root->toClipMinder() != nullptr) {
		target.from = deluge::project::PlayFrom::CurrentClip;
	}
	else {
		target.arrangement_screen = (root == &performanceView && currentSong != nullptr
		                             && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1)
		                            || (automation_is(root) && automation_on_arranger_view());
	}
	playbackHandler.set_play_target(target);
}

bool clip_screen_current() {
	const UI* current = getCurrentUI();
	return instrumentClipIs(current) || ::automation_current() || current == &keyboardScreen;
}

} // namespace deluge::gui::ui

namespace deluge::gui::ui {

void run_loop_command(bool layering) {
	LoopSource source;
	if (getRootUI() == &sessionView && sessionClipForLayout() != nullptr) {
		source.held = sessionClipForLayout();
		source.held_index = sessionClipIndexForLayout();
		source.used = [] { sessionKeepPressFromActing(); };
	}
	playbackHandler.loopCommand(layering ? OverDubType::ContinuousLayering : OverDubType::Normal, source,
	                            play_request());
}

} // namespace deluge::gui::ui
