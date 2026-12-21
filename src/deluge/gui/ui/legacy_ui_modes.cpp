#include "gui/ui/legacy_ui_modes.h"

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/midi_transpose.h"
#include "processing/stem_export/stem_export.h"
#include "storage/load/song_loader.h"

import std.compat;

namespace deluge::gui::ui {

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
	if (stemExport.running() || currentUIMode != UI_MODE_NONE
	    || getRootUI()->getUIContextType() != UIType::INSTRUMENT_CLIP) {
		return;
	}
	MIDITranspose::exitScaleModeForMIDITransposeClips();
}

bool device_colours_follow_clip() {
	return isUIModeActive(UI_MODE_NONE) || isUIModeActive(UI_MODE_MIDI_LEARN)
	       || isUIModeActive(UI_MODE_CLIP_PRESSED_IN_SONG_VIEW);
}

bool knob_indicator_blinking() {
	return indicator_leds::isKnobIndicatorBlinking(0) || indicator_leds::isKnobIndicatorBlinking(1);
}

bool clip_screen_current() {
	const UI* current = getCurrentUI();
	return instrumentClipIs(current) || ::automation_current() || current == &keyboardScreen;
}

} // namespace deluge::gui::ui
