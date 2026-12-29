#include "gui/ui/legacy_ui_modes.h"

#include "definitions_cxx.hpp"
#include "gui/ui/load_browsers.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui/undo_navigation.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/midi_transpose.h"
#include "model/action/action_logger.h"
#include "model/fx/stutter_gesture.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/arranger_root.h"
#include "ports/automation_view.h"
#include "ports/note_edit_seam.h"
#include "ports/root_answers.h"
#include "ports/session_root.h"
#include "ports/view.h"
#include "processing/stem_export/stem_export.h"
#include "project/play_request.h"
#include "storage/flash_storage.h"

import std.compat;

namespace deluge::gui::ui {

namespace {
using deluge::ports::view::Gesture;
using deluge::ports::view::Gestures;

/// What notes record while held: `origin/main:src/deluge/playback/playback_handler.cpp`'s `noteRecordingUIModes` but
/// for the count-in and the stem export, which the engine reads itself, and the zoom and scroll, which hold nothing
/// here.
constexpr Gestures kNoteRecordingGestures{Gesture::Auditioning};

/// What a stutter begins while held: `stutterUIModes` of
/// `origin/main:src/deluge/model/mod_controllable/mod_controllable_audio.cpp` `ModControllableAudio::beginStutter`.
/// The count-in, the stem export and a stutter already running are the engine's: it refuses a stutter during any of
/// them itself, at the moment of the begin, so a stutter ended just before lets the next begin.
constexpr Gestures kStutterGestures{Gesture::ClipHeld, Gesture::ArrangementRowHeld, Gesture::Auditioning,
                                    Gesture::Stuttering};

/// Whether the UI has no overlay up that an undo step is not meant for: it shows the root; or the note editor, the
/// note-row editor, the pattern load or the scale list is up, whose edits are undoable. A song load has no root.
bool steps_allowed_by_ui() {
	return deluge::ports::view::root_takes_input() || deluge::ports::note_edit::note_editor_open()
	       || deluge::ports::note_edit::note_row_editor_open() || patternLoadOpen() || scaleListOpen();
}
} // namespace

void send_engine_decisions() {
	playbackHandler.set_note_recording_allowed(deluge::ports::view::held_within(kNoteRecordingGestures));
	actionLogger.set_steps_allowed(steps_allowed_by_ui());
	deluge::model::set_stutter_allowed(deluge::ports::view::held_within(kStutterGestures));
	deluge::gui::ui::send_step_gates();
}

bool engine_mode_active() {
	return playbackHandler.count_in_active() || stemExport.running();
}

bool record_toggle_allowed() {
	return deluge::ports::view::held_within({Gesture::Auditioning})
	       && !deluge::ports::view::root_refuses_record_toggle() && !stemExport.running();
}

bool midi_tap_allowed() {
	return deluge::ports::view::root_takes_input() && deluge::ports::view::none_held() && !engine_mode_active();
}

bool reversion_allowed() {
	return actionLogger.allowedToDoReversion();
}

bool loop_allowed() {
	return reversion_allowed() || playbackHandler.count_in_active();
}

void end_save_load_hold() {
	indicator_leds::setLedState(deluge::ports::view::held(Gesture::SaveHeld) ? IndicatorLED::SAVE : IndicatorLED::LOAD,
	                            false);
}

void end_save_hold() {
	indicator_leds::setLedState(IndicatorLED::SAVE, false);
}

bool clip_minder_current() {
	return deluge::ports::view::root_takes_input() && deluge::ports::view::root().clip_minder;
}

bool clip_view_current() {
	return deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kInstrumentClip);
}

bool automation_root_current() {
	return deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation);
}

bool performance_root_current() {
	return deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kPerformance);
}

bool root_is_session_view() {
	return deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kSession);
}

bool root_is_song_or_arranger() {
	return root_is_session_view() || deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kArranger);
}

void exit_midi_transpose_scale_mode_if_idle() {
	if (engine_mode_active() || !deluge::ports::view::none_held()
	    || deluge::ports::ui_context_type(deluge::ports::view::root().view) != UIType::INSTRUMENT_CLIP) {
		return;
	}
	MIDITranspose::exitScaleModeForMIDITransposeClips();
}

bool device_colours_follow_clip() {
	return !engine_mode_active()
	       && deluge::ports::view::held_within(deluge::ports::view::kConcurrentGestures
	                                           | Gestures{Gesture::MidiLearn, Gesture::ClipHeld});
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
	const bool idle =
	    deluge::ports::view::held_within({Gesture::XEncoderHeld}) && deluge::ports::view::root_takes_input();
	return {.restart_shortcut = restart, .held_pos = held, .allow_count_in = idle};
}

void send_play_target() {
	deluge::project::PlayTarget target{};
	if (!deluge::ports::view::root_kind()) {
		// Between songs: the session, or the arrangement its last clip was entered from.
	}
	else if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kArranger)) {
		target = {.from = deluge::project::PlayFrom::Arrangement, .arrangement_screen = true};
	}
	else if (deluge::ports::view::root().clip_minder) {
		target.from = deluge::project::PlayFrom::CurrentClip;
	}
	else {
		target.arrangement_screen =
		    (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kPerformance) && currentSong != nullptr
		     && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1)
		    || (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation)
		        && automation_on_arranger_view());
	}
	playbackHandler.set_play_target(target);
}

bool clip_screen_current() {
	return deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kInstrumentClip) || ::automation_current()
	       || deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kKeyboard);
}

} // namespace deluge::gui::ui

namespace deluge::gui::ui {

void run_loop_command(bool layering) {
	LoopSource source;
	if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kSession) && sessionClipForLayout() != nullptr) {
		source.held = sessionClipForLayout();
		source.held_index = sessionClipIndexForLayout();
		source.used = [] { sessionKeepPressFromActing(); };
	}
	playbackHandler.loopCommand(layering ? OverDubType::ContinuousLayering : OverDubType::Normal, source,
	                            play_request());
}

} // namespace deluge::gui::ui
