/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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
#include "gui/ui/keyboard/keyboard_screen.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/song_menus.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/instrument/live_note.h"
#include "model/instrument/melodic_instrument.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/note_spelling.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/recording/foreground_recording.h"
#include "processing/sound/sound_instrument.h"
#include "util/const_functions.h"
#include "util/sound_menu_open.h"
#include <cstring>
#include <optional>

#include "gui/ui/keyboard/layout.h"
#include "gui/ui/keyboard/layout/chord_keyboard.h"
#include "gui/ui/keyboard/layout/chord_library.h"
#include "gui/ui/keyboard/layout/column_control_state.h"
#include "gui/ui/keyboard/layout/in_key.h"
#include "gui/ui/keyboard/layout/isomorphic.h"
#include "gui/ui/keyboard/layout/norns.h"
#include "gui/ui/keyboard/layout/piano.h"
#include "gui/ui/keyboard/layout/velocity_drums.h"

PLACE_SDRAM_BSS deluge::gui::ui::keyboard::KeyboardScreen keyboardScreen{};

namespace deluge::gui::ui::keyboard {

PLACE_SDRAM_DATA layout::KeyboardLayoutIsomorphic keyboard_layout_isomorphic{};
PLACE_SDRAM_DATA layout::KeyboardLayoutVelocityDrums keyboard_layout_velocity_drums{};
PLACE_SDRAM_DATA layout::KeyboardLayoutInKey keyboard_layout_in_key{};
PLACE_SDRAM_DATA layout::KeyboardLayoutPiano keyboard_layout_piano{};
PLACE_SDRAM_DATA layout::KeyboardLayoutChord keyboard_layout_chord{};
PLACE_SDRAM_DATA layout::KeyboardLayoutChordLibrary keyboard_layout_chord_library{};
PLACE_SDRAM_DATA layout::KeyboardLayoutNorns keyboard_layout_norns{};
PLACE_SDRAM_DATA std::array<KeyboardLayout*, KeyboardLayoutType::KeyboardLayoutTypeMaxElement> layout_list = {nullptr};

KeyboardScreen::KeyboardScreen() {
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeIsomorphic] = &keyboard_layout_isomorphic;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeInKey] = &keyboard_layout_in_key;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypePiano] = &keyboard_layout_piano;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeChord] = &keyboard_layout_chord;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeChordLibrary] = &keyboard_layout_chord_library;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeDrums] = &keyboard_layout_velocity_drums;
	layout_list[KeyboardLayoutType::KeyboardLayoutTypeNorns] = &keyboard_layout_norns;

	memset(&pressedPads, 0, sizeof(pressedPads));
	currentNotesState = {0};
	lastNotesState = {0};
}

static const uint32_t padActionUIModes[] = {UI_MODE_AUDITIONING, UI_MODE_RECORD_COUNT_IN,
                                            0}; // Careful - this is referenced in two places // I'm always careful ;)

void KeyboardScreen::killColumnSwitchKey(int32_t column) {
	if (column != kDisplayWidth && column != kDisplayWidth + 1) {
		return;
	}
	for (auto& pressedPad : pressedPads) {
		// kill the pad so it doesn't get used on release or hold
		if (pressedPad.x == column && pressedPad.y == 7) {
			pressedPad.dead = true;
			return;
		}
	}
}
ActionResult KeyboardScreen::padAction(int32_t x, int32_t y, int32_t velocity) {
	// Handle overruling shortcut presses
	ActionResult shortcutResult = deluge::gui::ui::menuShortcutPadAction(x, y, velocity);
	if (shortcutResult != ActionResult::NOT_DEALT_WITH) {
		return shortcutResult;
	}

	int32_t markDead = -1;

	// Pad pressed down, add to list if not full
	if (velocity != 0) {
		// TODO: Logic should be inverted as part of a bigger rewrite
		if (currentUIMode == UI_MODE_IMPLODE_ANIMATION || currentUIMode == UI_MODE_ANIMATION_FADE
		    || currentUIMode == UI_MODE_INSTRUMENT_CLIP_COLLAPSING) {
			return ActionResult::DEALT_WITH;
		}

		int32_t freeSlotIdx = -1;
		for (int32_t idx = 0; idx < kMaxNumKeyboardPadPresses; ++idx) {
			// Free slot found
			if (!pressedPads[idx].active) {
				freeSlotIdx = idx;
				continue;
			}

			// Pad was already active
			if (pressedPads[idx].active && pressedPads[idx].x == x && pressedPads[idx].y == y) {
				freeSlotIdx = -1; // If a free slot was found previously, reset it so we don't write a second entry
				if ((AudioEngine::audioSampleTimer - pressedPads[idx].timeLastPadPress) > FlashStorage::holdTime) {
					pressedPads[idx].padPressHeld = true;
				}
				break;
			}
		}

		// Store active press in the free slot
		if (freeSlotIdx != -1) {
			pressedPads[freeSlotIdx].x = x;
			pressedPads[freeSlotIdx].y = y;
			pressedPads[freeSlotIdx].active = true;
			pressedPads[freeSlotIdx].dead = false;
			pressedPads[freeSlotIdx].padPressHeld = false;
			pressedPads[freeSlotIdx].timeLastPadPress = AudioEngine::audioSampleTimer;
		}
	}

	// Pad released, remove from list
	else {
		for (int32_t idx = 0; idx < kMaxNumKeyboardPadPresses; ++idx) {
			// Pad was already active
			if (pressedPads[idx].active && pressedPads[idx].x == x && pressedPads[idx].y == y) {
				pressedPads[idx].active = false;
				pressedPads[idx].padPressHeld = false;
				markDead = idx;
				break;
			}
		}
	}

	evaluateActiveNotes();

	if (markDead != -1) {
		pressedPads[markDead].dead = true;
	}

	// Handle setting root note
	if (currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
		// We probably couldn't have got this far if it was a Kit, but let's just check
		if (getCurrentOutputType() != OutputType::KIT && lastNotesState.count == 0 && currentNotesState.count == 1) {
			toggleScaleModeOnButtonRelease = false;
			if (getCurrentInstrumentClip()->inScaleMode) {
				(void)deluge::gui::shell_host::clip_edits().change_root_note(
				    clipAddress(), static_cast<int8_t>(currentNotesState.notes[0].note));
				requestRendering();
				currentSong->displayCurrentRootNoteAndScaleName();
			}
			else {
				enterScaleMode(currentNotesState.notes[0].note);
			}
		}
	}
	else {
		updateActiveNotes();
	}

	// The main pad grid only changes when the set of active notes changes, but rendering it re-transmits the whole
	// grid over UART. During rapid pressing that competes with reading incoming pad events; the reporter of #3168
	// specifically saw redundant redraws (e.g. a second finger on an already-lit note, or lifting one of two
	// fingers on the same note - both leave the highlight unchanged). Skip the main render for those no-op events,
	// but always refresh the sidebar since column-control pads can change it. uiNeedsRendering OR-accumulates, so
	// this can never suppress a render another code path already requested.
	uint32_t mainRowsToRender = (currentNotesState.states != lastNotesState.states) ? 0xFFFFFFFF : 0;
	uiNeedsRendering(this, mainRowsToRender, 0xFFFFFFFF);
	return ActionResult::DEALT_WITH;
}

void KeyboardScreen::evaluateActiveNotes() {
	lastNotesState = currentNotesState;
	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->evaluatePads(pressedPads);
	currentNotesState = layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->getNotesState();
}

namespace {
/// @brief The note @p note (a pitch, or a kit row's index) on the clip on screen, as the note-play port names it.
deluge::ui::scenes::bind::PadNote padNote(int32_t note) {
	return {.clip = {.clip_id = getCurrentInstrumentClip()->id()},
	        .note = note,
	        .kit = getCurrentOutputType() == OutputType::KIT};
}
} // namespace

void KeyboardScreen::updateActiveNotes() {
	using deluge::ui::scenes::bind::NoteOnCause;
	deluge::ui::scenes::bind::ClipNotes& notes = deluge::gui::shell_host::clip_notes();

	// Map from the current index of a note to its index in the previous note state.
	// Empty if the note was not present in the previous state.
	std::array<std::optional<size_t>, kMaxNumActiveNotes> currentToLastIdx;
	for (size_t currentIdx = 0; currentIdx < currentNotesState.count; ++currentIdx) {
		auto& currentNote = currentNotesState.notes[currentIdx];

		// Minor optimization: if we know the note can't be enabled, skip the search below.
		if (!lastNotesState.noteEnabled(currentNote.note)) {
			continue;
		}

		static_assert(kMaxNumActiveNotes < 12, "N2 loop below, performance will suffer");
		for (size_t lastIdx = 0; lastIdx < lastNotesState.count; ++lastIdx) {
			if (lastNotesState.notes[lastIdx].note == currentNote.note) {
				currentToLastIdx[currentIdx] = lastIdx;
				break;
			}
		}
	}

	// Send note-offs for things we're going to retrigger
	for (auto idx = 0; idx < currentNotesState.count; ++idx) {
		if (!currentToLastIdx[idx]) {
			// Note was not on in the last pass, can not require retriggering.
			continue;
		}
		auto& currentNote = currentNotesState.notes[idx];
		auto& oldNote = lastNotesState.notes[*currentToLastIdx[idx]];
		if (oldNote.activationCount < currentNote.activationCount) {
			// Retrigger required.
			notes.note_off(padNote(currentNote.note));
		}
	}

	// Handle added notes
	for (uint8_t idx = 0; idx < currentNotesState.count; ++idx) {
		auto& newNoteState = currentNotesState.notes[idx];
		auto newNote = newNoteState.note;

		NoteOnCause cause = NoteOnCause::Press;
		if (currentToLastIdx[idx]) {
			NoteState& oldNote = lastNotesState.notes[*currentToLastIdx[idx]];
			if (oldNote.activationCount >= newNoteState.activationCount) {
				continue;
			}
			cause = NoteOnCause::Retrigger;
		}
		else if (currentNotesState.count == 1 && !newNoteState.generatedNote) {
			cause = NoteOnCause::SolePress;
		}

		std::array<int16_t, 3> mpe{};
		std::copy_n(newNoteState.mpeValues, mpe.size(), mpe.begin());
		if (!notes.note_on(padNote(newNote), newNoteState.velocity, mpe, cause)) {
			continue; // Its row is playing its sequence.
		}

		// Post sound logic for non-retrigger events
		if (cause != NoteOnCause::Retrigger) {
			if (!newNoteState.generatedNote) {
				drawNoteCode(newNote);
			}
			notes.set_auditioning(true);
		}
	}

	// Handle removed notes
	for (uint8_t idx = 0; idx < lastNotesState.count; ++idx) {
		uint8_t oldNote = lastNotesState.notes[idx].note;
		if (currentNotesState.noteEnabled(oldNote)) {
			continue;
		} // Note is still enabled

		notes.note_off(padNote(oldNote));
	}

	if (lastNotesState.count != 0 && currentNotesState.count == 0) {
		notes.set_auditioning(false);

		display->cancelPopup(); // the OLED's removePopup; a 7-segment display's popup too (D244)
	}
}

project::ClipAddress KeyboardScreen::clipAddress() {
	return {.clip_id = getCurrentInstrumentClip()->id()};
}

void KeyboardScreen::onScaleChanged() {
	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->precalculate();
	requestRendering();
}

ActionResult KeyboardScreen::buttonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	// Scale mode button
	if (b == SCALE_MODE) {
		if ((getCurrentOutputType() == OutputType::KIT)) {
			// Kits can't do scales!
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_KEYBOARD_VIEW_CANT_ENTER_SCALE));
			return ActionResult::DEALT_WITH;
		}

		bool inScaleMode = getCurrentInstrumentClip()->inScaleMode;

		if (on) {
			if (currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {

				// If user holding shift and we're already in scale mode, pick a scale from a list
				if (Buttons::isShiftButtonPressed() && inScaleMode) {
					(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::SelectScale);
				}

				// Or, no shift button - normal behaviour
				else {
					currentUIMode = UI_MODE_SCALE_MODE_BUTTON_PRESSED;
					toggleScaleModeOnButtonRelease = true;
					scaleButtonPressTime = AudioEngine::audioSampleTimer;
					// if you're already in scale mode, display the current scale
					if (inScaleMode) {
						currentSong->displayCurrentRootNoteAndScaleName();
					}
					// if (!getCurrentInstrumentClip()->inScaleMode) {
					// 	calculateDefaultRootNote(); // Calculate it now so we can show the user even before they've
					// released the button 	flashDefaultRootNoteOn = false; 	flashDefaultRootNote();
					// }
				}
			}

			// If user is auditioning just one note, we can go directly into Scale Mode and set that root note
			else if (currentUIMode == UI_MODE_AUDITIONING && currentNotesState.count == 1 && !inScaleMode) {
				exitAuditionMode();
				enterScaleMode(currentNotesState.notes[0].note);
			}
		}
		else {
			// Button release
			if (currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
				currentUIMode = UI_MODE_NONE;
			}

			if (toggleScaleModeOnButtonRelease && isShortPress(scaleButtonPressTime)) {
				toggleScaleModeOnButtonRelease = false;
				if (inScaleMode) {
					display->cancelPopup();
					exitScaleMode();
				}
				else {
					enterScaleMode(currentSong->project.scale.key.rootNote);
				}
			}
		}
	}

	// Keyboard button - exit mode
	else if (b == KEYBOARD) {
		if (on) { // Reset used flag on key up
			keyboardButtonUsed = false;
		}
		// Store active flag
		keyboardButtonActive = on;
		if (currentUIMode == UI_MODE_NONE && !keyboardButtonActive
		    && !keyboardButtonUsed) { // Leave if key up and not used

			instrumentClipView.recalculateColours();
			if (getCurrentClip()->onAutomationClipView) {
				changeRootUI(&automationView);
			}
			else {
				changeRootUI(&instrumentClipView);
			}

			keyboardButtonUsed = false;
		}
	}

	// Song view button
	else if (b == SESSION_VIEW && on && currentUIMode == UI_MODE_NONE) {
		ClipMinder::transitionToArrangerOrSession();
	}

	// toggle UI to go back to after you exit keyboard mode between automation instrument clip view and regular
	// instrument clip view
	else if (b == CLIP_VIEW) {
		if (on) {
			if (getCurrentClip()->onAutomationClipView) {
				getCurrentClip()->onAutomationClipView = false;
				indicator_leds::setLedState(IndicatorLED::CLIP_VIEW, true);
			}
			else {
				getCurrentClip()->onAutomationClipView = true;
				indicator_leds::blinkLed(IndicatorLED::CLIP_VIEW);
			}
		}
	}

	// Kit button
	//
	// NEITHER branch of handleInstrumentChange() may gate the layout refresh on its return.
	// For Synth/Kit both are dispatches, and the return means "gesture accepted", not "instrument
	// swapped" -- calling selectLayout(0) here would run it against the PRE-swap instrument and leave
	// the keyboard on the wrong layout for good, since nothing would refresh it afterwards. So both
	// consumers are passed explicitly and both completions carry the refresh:
	// PresetConsumer::KeyboardNewInstrument for the shift/FM branch, PresetConsumer::KeyboardChangeType
	// for the plain one. The MIDI/CV buttons below are the exception, and stay eager: they read no card
	// and really do run to completion inside the call.
	else if (b == KIT && currentUIMode == UI_MODE_NONE) {
		if (on) {
			(void)deluge::gui::shell_host::clip_edits().change_device(clipAddress(), project::TrackKind::KIT);
		}
	}

	else if (b == SYNTH && currentUIMode == UI_MODE_NONE) {
		if (on) {
			(void)deluge::gui::shell_host::clip_edits().change_device(clipAddress(), project::TrackKind::SYNTH);
		}
	}

	else if (b == MIDI && currentUIMode == UI_MODE_NONE) {
		if (on) {
			if (changeOutputType(OutputType::MIDI_OUT)) {
				selectLayout(0);
			}
		}
	}

	else if (b == CV && currentUIMode == UI_MODE_NONE) {
		if (on) {
			if (changeOutputType(OutputType::CV)) {
				selectLayout(0);
			}
		}
	}

	else if (b == SELECT_ENC && on && getCurrentInstrumentClip()->inScaleMode
	         && currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
		toggleScaleModeOnButtonRelease = false;
		cycleThroughScales();
		onScaleChanged();
	}

	// store if the user is holding the x encoder
	else if (b == X_ENC) {
		xEncoderActive = on;
	}

	// Load / kit button if auditioning
	else if (currentUIMode == UI_MODE_AUDITIONING && ((b == LOAD) || (b == KIT))
	         && (!playbackHandler.isEitherClockActive() || !playbackHandler.ticksLeftInCountIn)) {

		if (on) {
			InstrumentClip* instrumentClip = getCurrentInstrumentClip();
			Output* output = instrumentClip->output;

			// Auditioning drum
			if (output->type == OutputType::KIT) {
				Kit* kit = (Kit*)output;
				if (kit->selectedDrum) {
					exitAuditionMode();
					(void)deluge::gui::shell_host::clip_edits().add_kit_row(clipAddress());
				}
			}
		}
	}

	else {
		ActionResult result = InstrumentClipMinder::buttonAction(b, on);
		if (result != ActionResult::NOT_DEALT_WITH) {
			return result;
		}

		return view.buttonAction(b, on);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult KeyboardScreen::verticalEncoderAction(int32_t offset) {
	if (Buttons::isShiftButtonPressed() && currentUIMode == UI_MODE_NONE) {
		getCurrentInstrumentClip()->setColourOffset(getCurrentInstrumentClip()->colourOffset() + offset);
		layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->precalculate();
	}
	else {
		layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->handleVerticalEncoder(offset);
		if (isUIModeWithinRange(padActionUIModes)) {
			evaluateActiveNotes();
			updateActiveNotes();
		}
	}

	requestRendering();
	return ActionResult::DEALT_WITH;
}

ActionResult KeyboardScreen::horizontalEncoderAction(int32_t offset) {

	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->handleHorizontalEncoder(
	    offset, (Buttons::isShiftButtonPressed() && isUIModeWithinRange(padActionUIModes)), pressedPads,
	    xEncoderActive);

	if (isUIModeWithinRange(padActionUIModes)) {
		evaluateActiveNotes();
		updateActiveNotes();
	}

	requestRendering();
	return ActionResult::DEALT_WITH;
}

void KeyboardScreen::selectLayout(int8_t offset) {
	KeyboardLayoutType lastLayout = getCurrentInstrumentClip()->keyboardState.currentLayout;

	int32_t nextLayout = getCurrentInstrumentClip()->keyboardState.currentLayout + offset;

	uint32_t searchCount = 0;
	while (searchCount < KeyboardLayoutType::KeyboardLayoutTypeMaxElement) {
		if (nextLayout < 0) {
			nextLayout = KeyboardLayoutType::KeyboardLayoutTypeMaxElement - 1;
		}
		if (nextLayout >= KeyboardLayoutType::KeyboardLayoutTypeMaxElement) {
			nextLayout = 0;
		}

		if ((runtimeFeatureSettings.get(RuntimeFeatureSettingType::DisplayNornsLayout) == RuntimeFeatureStateToggle::Off
		     && nextLayout == KeyboardLayoutType::KeyboardLayoutTypeNorns)
		    || (runtimeFeatureSettings.get(RuntimeFeatureSettingType::DisplayChordKeyboard)
		            == RuntimeFeatureStateToggle::Off
		        && nextLayout == KeyboardLayoutType::KeyboardLayoutTypeChordLibrary)
		    || (runtimeFeatureSettings.get(RuntimeFeatureSettingType::DisplayChordKeyboard)
		            == RuntimeFeatureStateToggle::Off
		        && nextLayout == KeyboardLayoutType::KeyboardLayoutTypeChord)

		) {
			// Don't check the next conditions, this one is already lost
		}
		else if (getCurrentOutputType() == OutputType::KIT && layout_list[nextLayout]->supportsKit()) {
			break;
		}
		else if (getCurrentOutputType() != OutputType::KIT && layout_list[nextLayout]->supportsInstrument()) {
			break;
		}

		// Use sign of offset as search step so fast spinning still scans one layout at a time.
		nextLayout += (offset >= 0) ? 1 : -1;
		++searchCount;
	}

	if (searchCount >= KeyboardLayoutType::KeyboardLayoutTypeMaxElement) {
		nextLayout = 0;
	}

	getCurrentInstrumentClip()->keyboardState.currentLayout = (KeyboardLayoutType)nextLayout;
	if (getCurrentInstrumentClip()->keyboardState.currentLayout != lastLayout) {
		display->displayPopup(l10n::get(layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->name()));
	}

	// Ensure scale mode is as expected
	if (getCurrentOutputType() != OutputType::KIT) {
		auto requiredScaleMode =
		    layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->requiredScaleMode();
		if (requiredScaleMode == RequiredScaleMode::Enabled && !getCurrentInstrumentClip()->inScaleMode) {
			(void)deluge::gui::shell_host::clip_edits().enter_scale_mode(
			    clipAddress(), static_cast<int8_t>(currentSong->project.scale.key.rootNote));
			setLedStates();
		}
		else if (requiredScaleMode == RequiredScaleMode::Disabled) {
			(void)deluge::gui::shell_host::clip_edits().exit_scale_mode(clipAddress());
			exitScaleMode();
			setLedStates();
		}
	}

	// Ensure scroll values are calculated in bounds
	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->handleHorizontalEncoder(0, false, pressedPads,
	                                                                                              xEncoderActive);

	// Precalculate because changing instruments can change pad colours
	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->precalculate();
	requestRendering();
}

void KeyboardScreen::selectEncoderAction(int8_t offset) {
	if (keyboardButtonActive) {
		keyboardButtonUsed = true;
		selectLayout(offset);
	}
	else if (getCurrentOutputType() != OutputType::KIT && currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED
	         && getCurrentInstrumentClip()->inScaleMode) {

		toggleScaleModeOnButtonRelease = false;
		// offset can be more than an octave down (a fast turn), so wrap into 0..11 with mod(), not %
		int32_t newRootNote = mod(currentSong->project.scale.key.rootNote + offset, kOctaveSize);
		(void)deluge::gui::shell_host::clip_edits().change_root_note(clipAddress(), static_cast<int8_t>(newRootNote));
		// Spelled as the new key is
		const bool useSharps = songSpelling() == deluge::music::Spelling::Sharps;

		char noteName[3] = {0};
		noteName[0] = useSharps ? noteCodeToNoteLetter[newRootNote] : noteCodeToNoteLetterFlats[newRootNote];
		if (noteCodeIsSharp[newRootNote]) {
			char accidential = useSharps ? '#' : FLAT_CHAR;
			noteName[1] = accidential;
		}
		display->displayPopup(noteName, 3, false, (noteCodeIsSharp[newRootNote] ? 0 : 255));
		layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->handleHorizontalEncoder(
		    0, false, pressedPads, xEncoderActive);
		layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->precalculate();
		requestRendering();
	}
	else {
		InstrumentClipMinder::selectEncoderAction(offset);
		// Ensure scroll values are calculated in bounds
		layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->handleHorizontalEncoder(
		    0, false, pressedPads, xEncoderActive);
		layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->precalculate();
		requestRendering();
	}
}

void KeyboardScreen::exitAuditionMode() {
	memset(&pressedPads, 0, sizeof(pressedPads));
	evaluateActiveNotes();
	updateActiveNotes();

	exitUIMode(UI_MODE_AUDITIONING);
}

bool KeyboardScreen::opened() {
	focusRegained();
	openedInBackground();
	return true;
}

void KeyboardScreen::focusRegained() {
	keyboardButtonUsed = true; // Ensure we don't leave the mode on button up
	InstrumentClipMinder::focusRegained();
	setLedStates();

	selectLayout(0); // Make sure we get a valid layout from the loaded file
}

void KeyboardScreen::displayOrLanguageChanged() {
	InstrumentClipMinder::displayOrLanguageChanged();
}

void KeyboardScreen::openedInBackground() {
	getCurrentInstrumentClip()->onKeyboardScreen = true;

	// Ensure scroll values are calculated in bounds
	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->handleHorizontalEncoder(0, false, pressedPads,
	                                                                                              xEncoderActive);
	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->precalculate();
	requestRendering(); // This one originally also included sidebar, the other ones didn't
}

void KeyboardScreen::checkNewInstrument(Instrument* newInstrument) {
	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->checkNewInstrument(newInstrument);
}

bool KeyboardScreen::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	PadLEDs::renderingLock = true;

	// We assume the whole screen is occupied
	memset(occupancyMask, 64, sizeof(uint8_t) * kDisplayHeight * (kDisplayWidth + kSideBarWidth));

	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->renderPads(image);

	PadLEDs::renderingLock = false;

	return true;
}

bool KeyboardScreen::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->renderSidebarPads(image);

	if (occupancyMask) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			PadLEDs::refreshSidebarOccupancy(image[y], occupancyMask[y]);
		}
	}

	return true;
}

void KeyboardScreen::flashDefaultRootNote() {
	uiTimerManager.setTimer(TimerName::DEFAULT_ROOT_NOTE, kFlashTime);
	flashDefaultRootNoteOn = !flashDefaultRootNoteOn;
	requestRendering();
}

void KeyboardScreen::enterScaleMode(int32_t selectedRootNote) {
	auto requiredScaleMode = layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->requiredScaleMode();
	if (requiredScaleMode == RequiredScaleMode::Disabled) {
		return;
	}

	(void)deluge::gui::shell_host::clip_edits().enter_scale_mode(
	    clipAddress(),
	    selectedRootNote == kDefaultCalculateRootNote ? std::nullopt : std::optional<int8_t>(selectedRootNote));

	currentSong->displayCurrentRootNoteAndScaleName();

	evaluateActiveNotes();
	updateActiveNotes();

	requestRendering();
	setLedStates();
}

void KeyboardScreen::exitScaleMode() {
	auto requiredScaleMode = layout_list[getCurrentInstrumentClip()->keyboardState.currentLayout]->requiredScaleMode();
	if (requiredScaleMode == RequiredScaleMode::Enabled) {
		return;
	}

	(void)deluge::gui::shell_host::clip_edits().exit_scale_mode(clipAddress());

	evaluateActiveNotes();
	updateActiveNotes();

	requestRendering();
	setLedStates();
}

void KeyboardScreen::setLedStates() {
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, true);
	InstrumentClipMinder::setLedStates();
}

void KeyboardScreen::drawNoteCode(int32_t noteCode) {
	// Might not want to actually do this...
	if (!getCurrentUI()->toClipMinder()) {
		return;
	}

	if (getCurrentOutputType() != OutputType::KIT) {
		drawActualNoteCode(noteCode);
	}
}

bool KeyboardScreen::getAffectEntire() {
	return getCurrentInstrumentClip()->affectEntire;
}

uint8_t keyboardTickSquares[kDisplayHeight] = {255, 255, 255, 255, 255, 255, 255, 255};
const uint8_t keyboardTickColoursBasicRecording[kDisplayHeight] = {0, 0, 0, 0, 0, 0, 0, 0};
const uint8_t keyboardTickColoursLinearRecording[kDisplayHeight] = {0, 0, 0, 0, 0, 0, 0, 2};

void KeyboardScreen::graphicsRoutine() {
	const deluge::ui::scenes::bind::TickSquare square =
	    deluge::gui::shell_host::keyboard_tick_square(*getCurrentClip());
	keyboardTickSquares[kDisplayHeight - 1] = square.x;
	PadLEDs::setTickSquares(keyboardTickSquares,
	                        square.linear ? keyboardTickColoursLinearRecording : keyboardTickColoursBasicRecording);
}

} // namespace deluge::gui::ui::keyboard
