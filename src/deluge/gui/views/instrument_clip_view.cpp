/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "gui/views/instrument_clip_view.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/colour/pad_colour.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/load_browsers.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/save_browsers.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_drum_creator.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/randomize_drums.h"
#include "gui/views/timeline_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/debug/log.h"
#include "io/file.hpp"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_transpose.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence_instrument_clip_multiply.h"
#include "model/consequence/consequence_note_array_change.h"
#include "model/consequence/consequence_note_row_horizontal_shift.h"
#include "model/consequence/consequence_note_row_length.h"
#include "model/drum/drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/add_note.h"
#include "model/edits/change_scale.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/multiply_clip.h"
#include "model/edits/note_address_for.h"
#include "model/edits/nudge_note.h"
#include "model/edits/param_address_for.h"
#include "model/edits/paste_note_row.h"
#include "model/edits/paste_param_automation.h"
#include "model/edits/remove_note.h"
#include "model/edits/repeat_note_edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_clip_length.h"
#include "model/edits/set_euclidean_events.h"
#include "model/edits/set_note_row_length.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/edits/shift_note_row.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/note/copied_note_row.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/scale/utils.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "music/spelling.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "processing/recording/foreground_recording.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/stem_export/stem_export.h"
#include "project/iterance.h"
#include "project/note_probability.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/multi_range/multi_range.h"
#include "storage/storage_manager.h"
#include "util/comparison.h"
#include "util/etl_string.h"
#include "util/finally.h"
#include "util/functions.h"
#include "util/lookuptables/lookuptables.h"
#include "util/lookuptables/preset_tables.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"
#include "util/try.h"
#include <bitset>
#include <new>
#include <printf/printf.h>
#include <string.h>
#include <utility>
#include <vector>

using deluge::project::Iterance;

using namespace deluge;

extern "C" {}

using namespace deluge::gui;

namespace note_edit = deluge::gui::ui::note_edit;

namespace {

/// How long the horizontal encoder's button must have been up before a turn while auditioning edits the row's length
/// rather than going on with the rotate the button was held for.
constexpr uint32_t kRowLengthAfterRotateMs = 250;

/// One gesture's kit-row Edits on a clip, recorded as one undo step: the first opens it, the rest record into it. The
/// step records the clip's scroll as the gesture leaves it (at the gesture's end), which a redo restores.
class KitRowGesture {
public:
	/// @param clip The clip the gesture edits and scrolls.
	explicit KitRowGesture(InstrumentClip* clip) : clip_(clip) {}
	KitRowGesture(const KitRowGesture&) = delete;
	KitRowGesture& operator=(const KitRowGesture&) = delete;
	~KitRowGesture() { record_scroll(); }

	/// @brief Applies @p edit as the gesture's next part.
	/// @return The edit's error, with nothing changed; or Error::NONE.
	Error apply(edits::ReversibleEdit& edit) {
		edits::Context ctx{*currentSong, currentSong->project};
		if (opened_) {
			return edits::apply(ctx, edit, step_);
		}
		// No step opens outside a root view: the gesture is then not undoable
		const Error error =
		    edits::apply(ctx, edit, edits::StepOpening{ActionType::KIT_ROW_EDIT, ActionAddition::NOT_ALLOWED}, &step_);
		opened_ = error == Error::NONE;
		return error;
	}
	/// @brief Applies @p edit, a temporary, as the gesture's next part.
	/// @return The edit's error, with nothing changed; or Error::NONE.
	template <std::derived_from<edits::ReversibleEdit> E>
	Error apply(E&& edit) {
		return apply(static_cast<edits::ReversibleEdit&>(edit));
	}

	/// @brief The step records the clip's scroll as it is now.
	void record_scroll() {
		if (step_ != nullptr) {
			step_->updateYScrollClipViewAfter(clip_);
		}
	}
	/// @return The gesture's undo step, or null when it opened none.
	[[nodiscard]] Action* step() const { return step_; }

private:
	InstrumentClip* clip_;
	Action* step_{nullptr};
	bool opened_{false};
};

/// The clip's id as the Edits name it.
[[nodiscard]] project::ClipId clip_id(const Clip& clip) {
	return project::ClipId{clip.id()};
}

/// @brief What naming a pad row does to it.
enum class RowHold : uint8_t {
	SELECT,   ///< select it without an audition
	AUDITION, ///< hold its audition, selecting it
	RESUME,   ///< hold its audition again after stopping it to change its drum or pitch
};

/// @brief What pad row @p y of the current clip shows: its row's id, or on a melodic clip with no bound row there, the
///        pitch the row shows; neither for a kit's pad row with no bound row.
struct ShownRow {
	std::optional<project::NoteRowId> row;
	std::optional<int16_t> pitch;
};
[[nodiscard]] ShownRow shown_row(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	ShownRow shown{};
	if (const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong); row != nullptr) {
		shown.row = row->row_id();
	}
	if (!shown.row.has_value() && clip->output->type != OutputType::KIT) {
		shown.pitch = static_cast<int16_t>(clip->getYNoteFromYDisplay(y, currentSong));
	}
	return shown;
}

/// @brief Name pad row @p y of the current clip to the note-edit session as @p how says: by its row's id, or on a
///        melodic clip with no bound row there, by the pitch the row shows.
void hold_display_row(uint8_t y, RowHold how) {
	const project::ClipId id = clip_id(*getCurrentInstrumentClip());
	const auto [row, pitch] = shown_row(y);
	switch (how) {
	case RowHold::SELECT:
		note_edit::select_row(y, id, row, pitch);
		break;
	case RowHold::AUDITION:
		note_edit::audition_press(y, id, row, pitch);
		break;
	case RowHold::RESUME:
		note_edit::audition_resume(y, id, row, pitch);
		break;
	}
}

/// @return The pad row melodic @p clip draws @p pitch on, scrolled: its own, or for an accidental hidden in a
/// scale-mode
///         clip, the in-scale row it is drawn on (below it in a sharp key, above it in a flat one).
[[nodiscard]] int32_t pitch_display_y(InstrumentClip& clip, int32_t pitch) {
	const int32_t shown = clip.isScaleModeClip()
	                          ? deluge::music::SpelledKey{currentSong->project.scale.key}.display_anchor(pitch)
	                          : pitch;
	return clip.getYVisualFromYNote(shown, currentSong) - clip.yScroll;
}

/// The kit row @p drum is, or none.
[[nodiscard]] std::optional<project::KitRowId> kit_row_of(const Drum* drum) {
	return drum != nullptr && drum->id() ? std::optional{project::KitRowId{*drum->id()}} : std::nullopt;
}

/// @brief Whether the automation view is the root, in its note editor or on its params, whatever lies over it.
[[nodiscard]] bool automation_root() {
	const std::optional<note_edit::Surface> root = note_edit::root_surface();
	return root == note_edit::Surface::AUTOMATION_NOTES || root == note_edit::Surface::AUTOMATION_PARAMS;
}

/// @brief Whether the automation view's note editor is the root, whatever lies over it.
[[nodiscard]] bool automation_notes_root() {
	return note_edit::root_surface() == note_edit::Surface::AUTOMATION_NOTES;
}

/// @brief Whether the automation view takes note edits: it is the root and no menu note editor lies over it.
[[nodiscard]] bool automation_owns() {
	const std::optional<note_edit::Surface> owner = note_edit::owner();
	return owner == note_edit::Surface::AUTOMATION_NOTES || owner == note_edit::Surface::AUTOMATION_PARAMS;
}

/// @brief Whether the automation view takes note edits and is the current UI: nothing at all lies over it, not even a
///        menu that is no note editor (whose input is the menu's, though the owner stays the automation view's).
[[nodiscard]] bool automation_current() {
	return getCurrentUI() == getRootUI() && automation_owns();
}

/// @brief Whether the menu's note editor or note-row editor lies over the root.
[[nodiscard]] bool menu_note_editor_owns() {
	const std::optional<note_edit::Surface> owner = note_edit::owner();
	return owner == note_edit::Surface::MENU_NOTE || owner == note_edit::Surface::MENU_NOTE_ROW;
}

/// @brief Whether a velocity turn changes the notes on its first detent rather than only showing them: the automation
///        view is the current UI (either editor), or a menu note editor lies over the root.
[[nodiscard]] bool velocity_shown_live() {
	return automation_current() || menu_note_editor_owns();
}

} // namespace

PLACE_SDRAM_DATA InstrumentClipView instrumentClipView{};

namespace {

/// As InstrumentClipView::getOrCreateEmptyNoteRowForKit, a new row added by @p gesture's AddNoteRow.
NoteRow* addEmptyKitNoteRow(KitRowGesture& gesture, int32_t yDisplay, int32_t* getIndex) {
	InstrumentClip* clip = getCurrentInstrumentClip();

	// An existing row with no drum at the y first, as getOrCreateEmptyNoteRowForKit
	NoteRow* row = clip->getNoteRowOnScreen(yDisplay, currentSong, getIndex);
	if (row != nullptr && row->drum == nullptr) {
		instrumentClipView.recalculateColour(yDisplay);
		return row;
	}
	// Below the lowest row: a new lowest row, which keeps the others' colours
	const bool atStart = yDisplay < -clip->yScroll;
	const int32_t index = atStart ? 0 : static_cast<int32_t>(std::ssize(clip->noteRows));
	edits::AddNoteRow add{clip_id(*clip), index, std::nullopt, std::nullopt,
	                      atStart ? std::optional{static_cast<int16_t>(clip->colourOffset() - 1)} : std::nullopt};
	if (gesture.apply(add) != Error::NONE) {
		return nullptr;
	}
	if (atStart) {
		clip->yScroll++;
	}
	if (getIndex) {
		*getIndex = index;
	}
	instrumentClipView.recalculateColour(yDisplay);
	instrumentClipView.reselect_display_row(); // a new lowest row moves every row up
	return &clip->noteRows[index];
}

} // namespace

InstrumentClipView::InstrumentClipView() {
	// newDrumOptionSelected = false;
	firstCopiedNoteRow = nullptr;
}

uint8_t InstrumentClipView::selected_row_y() {
	return note_edit::selected_y().value_or(0);
}

void InstrumentClipView::select_display_row(uint8_t y) {
	hold_display_row(y, RowHold::SELECT);
}

void InstrumentClipView::reselect_display_row() {
	if (const std::optional<uint8_t> y = note_edit::selected_y()) {
		hold_display_row(*y, RowHold::SELECT);
	}
}

bool InstrumentClipView::opened() {

	openedInBackground();

	focusRegained();

	return true;
}

void InstrumentClipView::openedInBackground() {
	take_note_edits();
	bool rendering_to_store = (currentUIMode == UI_MODE_ANIMATION_FADE);

	recalculateColours();

	AudioEngine::runRoutine(); // Renders only during boot, before the audio tier takes the render over.

	AudioEngine::logAction("InstrumentClipView::beginSession 2");

	if (rendering_to_store) {
		renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight],
		               true);
		renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[kDisplayHeight], &PadLEDs::occupancyMaskStore[kDisplayHeight]);
	}
	else {
		uiNeedsRendering(this);
	}
	getCurrentInstrumentClip()->onKeyboardScreen = false;
	getCurrentClip()->onAutomationClipView = false;
}

void InstrumentClipView::take_note_edits() {
	if (getRootUI() == this) {
		note_edit::take(note_edit::Surface::CLIP_GRID);
	}
}

// Initializes some stuff to begin a new editing session
void InstrumentClipView::focusRegained() {
	take_note_edits();
	ClipView::focusRegained();

	// A randomize left over from a previous visit would land its rows into this one.
	deluge::gui::randomizeDrums.cancelWalk();

	note_edit::set_silent(false); // Necessary?
	// The Session button release that would normally clear this can be missed if the view changed while it was held.
	sessionMacroSidebarActive = false;

	InstrumentClipMinder::focusRegained();

	setLedStates();
}

void InstrumentClipView::displayOrLanguageChanged() {
	InstrumentClipMinder::displayOrLanguageChanged();
}

void InstrumentClipView::setLedStates() {
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
	InstrumentClipMinder::setLedStates();
}

ActionResult InstrumentClipView::commandLearnUserScale() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!clip->inScaleMode) {
		commandEnterScaleMode();
	}
	(void)deluge::edits::change_scale(*currentSong, deluge::edits::scale::LearnUserScale{});
	recalculateColours();
	uiNeedsRendering(this);
	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_CHANGE_SCALE);
	display->popupTextTemporary("USER");
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandSelectScale() {
	(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::SelectScale);
	return ActionResult::DEALT_WITH;
}

void InstrumentClipView::onScaleChanged() {
	recalculateColours();
	uiNeedsRendering(this);
	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_CHANGE_SCALE);
}

ActionResult InstrumentClipView::commandFlashRootNote() {
	calculateDefaultRootNote(); // Calculate it now so we can show the user even before they've
	                            // released the button
	flashDefaultRootNoteOn = false;
	flashDefaultRootNote();
	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_CHANGE_SCALE);
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandEnterScaleModeWithRoot(uint8_t root) {
	cancelAllAuditioning();
	enterScaleMode(root);
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandChangeRootNote(uint8_t yDisplay) {
	// uiTimerManager.unsetTimer(TimerName::DEFAULT_ROOT_NOTE);
	cancelAllAuditioning();

	int32_t oldYVisual = getYVisualFromYDisplay(yDisplay);
	int32_t newRootNote = getCurrentInstrumentClip()->getYNoteFromYVisual(oldYVisual, currentSong);

	setupChangingOfRootNote(newRootNote, yDisplay);
	currentSong->displayCurrentRootNoteAndScaleName();

	recalculateColours();
	uiNeedsRendering(this);

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_CHANGE_ROOT_NOTE);

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandEnterScaleMode() {
	enterScaleMode();
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandExitScaleMode() {
	exitScaleMode();
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::buttonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	maybeStartShortcutOverview(b, on);

	// Scale mode button
	if (b == SCALE_MODE && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON) {
		return handleScaleButtonAction(on);
	}

	// Song view button
	else if (b == SESSION_VIEW) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE) {
				currentUIMode = UI_MODE_HOLDING_SONG_BUTTON;
				timeSongButtonPressed = AudioEngine::audioSampleTimer;
				// The macro sidebar colours are only drawn once the press passes the long-press threshold, so a short
				// press can transition straight to Session without flashing them. Macro pad presses still work
				// immediately, as they always have.
				sessionMacroSidebarActive = false;
				indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, true);
				uiTimerManager.setTimerSamples(TimerName::UI_SPECIFIC, kShortPressTime);
			}
		}
		else {
			if (!isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON)) {
				return ActionResult::DEALT_WITH;
			}
			uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
			exitUIMode(UI_MODE_HOLDING_SONG_BUTTON);

			bool sidebarNeedsClearing = sessionMacroSidebarActive;
			sessionMacroSidebarActive = false;

			if ((int32_t)(AudioEngine::audioSampleTimer - timeSongButtonPressed) >= (int32_t)kShortPressTime) {
				if (sidebarNeedsClearing) {
					uiNeedsRendering(this, 0, 0xFFFFFFFF);
				}
				indicator_leds::setLedState(IndicatorLED::SESSION_VIEW, false);
				return ActionResult::DEALT_WITH;
			}

			ClipMinder::transitionToArrangerOrSession();
		}
	}

	// Clip view button
	else if (b == CLIP_VIEW) {
		D_PRINTLN("InstrumentClipView::buttonAction(CLIP_VIEW) %d", (int)b);
		if (on && currentUIMode == UI_MODE_NONE) {
			D_PRINTLN("- yes");
			deluge::gui::shell_host::open_automation_from_clip();
		}
		else {
			D_PRINTLN("- no");
		}
	}

	// Keyboard button
	else if (b == KEYBOARD) {
		if (on && currentUIMode == UI_MODE_NONE) {
			changeRootUI(&keyboardScreen);
		}
	}

	// Wrap edit button
	else if (b == CROSS_SCREEN_EDIT) {
		if (!on && currentUIMode == UI_MODE_NONE) {
			// if another button wasn't pressed while cross screen was held
			if (Buttons::considerCrossScreenReleaseForCrossScreenMode) {
				if (getCurrentInstrumentClip()->wrapEditing) {
					getCurrentInstrumentClip()->wrapEditing = false;
				}
				else {
					getCurrentInstrumentClip()->wrapEditLevel =
					    currentSong->persistentView.xZoom[NAVIGATION_CLIP] * kDisplayWidth;
					// Ensure that there are actually multiple screens to edit across
					if (getCurrentInstrumentClip()->wrapEditLevel < getCurrentClip()->loopLength()) {
						getCurrentInstrumentClip()->wrapEditing = true;
					}
				}

				setLedStates();
			}
		}
	}

	// Record button if holding audition pad
	else if (b == RECORD && (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW || currentUIMode == UI_MODE_AUDITIONING)) {
		if (on && getCurrentOutputType() == OutputType::KIT
		    && AudioEngine::foregroundRecordingSource() == AudioInputChannel::NONE
		    && playbackHandler.recording == RecordingMode::OFF
		    && (!playbackHandler.isEitherClockActive() || !playbackHandler.ticksLeftInCountIn)) {

			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

			if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {

				currentUIMode = UI_MODE_NONE;

				// Make a new NoteRow
				int32_t noteRowIndex;
				NoteRow* newNoteRow = getOrCreateEmptyNoteRowForKit(modelStack, yDisplayOfNewNoteRow, &noteRowIndex);
				if (newNoteRow) {
					uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);

					int32_t noteRowId = getCurrentInstrumentClip()->getNoteRowId(newNoteRow, noteRowIndex);
					ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, newNoteRow);

					enterDrumCreator(modelStackWithNoteRow, true);
				}
			}

			else if (currentUIMode == UI_MODE_AUDITIONING) {
				cutAuditionedNotesToOne();

				ModelStackWithNoteRow* modelStackWithNoteRow =
				    getCurrentInstrumentClip()->getNoteRowOnScreen(selected_row_y(), modelStack);

				NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();
				if (noteRow->drum) {
					noteRow->drum->drumWontBeRenderedForAWhile();
				}
				cancelAllAuditioning();

				enterDrumCreator(modelStackWithNoteRow, true);
			}
		}
		// let parent handle record button press so that you can end recording while auditioning
		else {
			return ActionResult::NOT_DEALT_WITH;
		}
	}

	// trigger stem export when pressing record while holding save
	else if (b == RECORD && currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON) {
		if (on && getCurrentOutputType() == OutputType::KIT) {
			if (playbackHandler.isEitherClockActive() || playbackHandler.recording != RecordingMode::OFF
			    || currentPlaybackMode == &arrangement) {
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_EXPORT_STEMS));
			}
			else {
				stemExport.startStemExportProcess(StemExportType::DRUM);
				return ActionResult::DEALT_WITH;
			}
		}
	}

	// cancel stem export process
	else if (b == BACK && stemExport.processStarted) {
		if (on) {
			(void)deluge::gui::ui::openSongMenu(deluge::gui::ui::SongMenu::CancelStemExport);
		}
	}

	// Back button if adding Drum
	else if (b == BACK && currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
		if (on) {
			currentUIMode = UI_MODE_NONE;
			uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);
		}
	}

	// Load / Kit button if creating new NoteRow for Drum
	else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW && ((b == LOAD) || (b == KIT))) {
		if (on) {
			currentUIMode = UI_MODE_NONE;

			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

			// Make a new NoteRow
			int32_t noteRowIndex;
			NoteRow* newNoteRow = getOrCreateEmptyNoteRowForKit(modelStack, yDisplayOfNewNoteRow, &noteRowIndex);
			if (!newNoteRow) {
				display->displayError(Error::INSUFFICIENT_RAM);
				return ActionResult::DEALT_WITH;
			}

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowIndex, newNoteRow);

			enterDrumCreator(modelStackWithNoteRow, false);

			uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);
		}
	}

	// Load / kit button if auditioning
	else if (currentUIMode == UI_MODE_AUDITIONING && ((b == LOAD) || (b == KIT))
	         && (!playbackHandler.isEitherClockActive() || !playbackHandler.ticksLeftInCountIn)) {

		if (on) {
			// Auditioning drum
			if (getCurrentOutputType() == OutputType::KIT) {
				cutAuditionedNotesToOne();
				int32_t noteRowIndex;
				NoteRow* noteRow =
				    getCurrentInstrumentClip()->getNoteRowOnScreen(selected_row_y(), currentSong, &noteRowIndex);
				cancelAllAuditioning();
				if (noteRow->drum) {
					noteRow->drum->drumWontBeRenderedForAWhile();
				}

				alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithNoteRow* modelStack =
				    currentSong->setupModelStackWithCurrentClip(modelStackMemory)->addNoteRow(noteRowIndex, noteRow);

				enterDrumCreator(modelStack, false);
			}

			// Auditioning synth
			if (getCurrentOutputType() == OutputType::SYNTH) {
				cancelAllAuditioning();

				// Site 8 of `gui/ui/menu_entry.cpp`'s table, the only one that names a node rather than a root.
				// `file0SelectorMenu`'s port is `nodes::file0_selector`
				// (`ui/scenes/menu/nodes/sound_osc.h`), reached by its stable node id. The
				// context is a SYNTH instrument clip under a clip-minder root, i.e.
				// `Root::Sound`, which is the root that node lives under.
				(void)deluge::gui::ui::openMenu(getCurrentInstrumentClip(), /*sourceIndex=*/0,
				                                /*performanceView=*/false,
				                                /*sessionOrArrangerRoot=*/false,
				                                /*sessionViewRoot=*/false, /*kitGlobalFx=*/false,
				                                deluge::gui::ui::MenuNode::Osc0FileSelector);
			}
		}
	}

	// Kit button. Unlike the other instrument-type buttons, whose code is in InstrumentClipMinder, this one is only
	// allowed in the InstrumentClipView
	else if (b == KIT && currentUIMode == UI_MODE_NONE) {
		if (on) {
			handleInstrumentChange(OutputType::KIT);
		}
	}

	else if (b == SYNTH && currentUIMode != UI_MODE_HOLDING_SAVE_BUTTON
	         && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE) {
				handleInstrumentChange(OutputType::SYNTH);
			}
			else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW || currentUIMode == UI_MODE_AUDITIONING) {
				// hook to load synth preset
				createDrumForAuditionedNoteRow(DrumType::SOUND);
			}
		}
	}

	else if (b == MIDI && currentUIMode != UI_MODE_HOLDING_SAVE_BUTTON
	         && currentUIMode != UI_MODE_HOLDING_LOAD_BUTTON) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE) {
				changeOutputType(OutputType::MIDI_OUT);

				// Drop out of scale mode if the clip is now routed to MIDI transpose,
				// and the transposer is set to chromatic.
				InstrumentClip* clip = getCurrentInstrumentClip();
				if (clip->output->type == OutputType::MIDI_OUT
				    && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
				    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
					exitScaleMode();
					clip->inScaleMode = false;
				}
			}
			else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW || currentUIMode == UI_MODE_AUDITIONING) {
				createDrumForAuditionedNoteRow(DrumType::MIDI);
			}
		}
	}

	else if (b == CV) {
		if (on) {
			if (currentUIMode == UI_MODE_NONE) {
				changeOutputType(OutputType::CV);
			}
			else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW || currentUIMode == UI_MODE_AUDITIONING) {
				createDrumForAuditionedNoteRow(DrumType::GATE);
			}
		}
	}
	else if (b == SAVE && currentUIMode == UI_MODE_AUDITIONING) {
		// Saving an auditioned row is for kit rows with a sound drum. In other clips there may be no NoteRow on that
		// row, and kit rows can have no Drum.
		if (!on || getCurrentOutputType() != OutputType::KIT) {
			return ActionResult::DEALT_WITH;
		}
		NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(selected_row_y(), currentSong, nullptr);
		if (noteRow != nullptr && noteRow->drum != nullptr && noteRow->drum->type == DrumType::SOUND) {
			auto* const drum = static_cast<SoundDrum*>(noteRow->drum);
			AudioEngine::stopAnyPreviewing();
			cancelAllAuditioning();
			display->cancelPopup();
			(void)deluge::gui::ui::openKitRowSaveBrowser(*drum, noteRow->paramManager);
		}
	}
	// Save / delete button if NoteRow held down
	else if (b == SAVE && currentUIMode == UI_MODE_NOTES_PRESSED) {
		InstrumentClip* clip = getCurrentInstrumentClip();

		if (on && note_edit::count() == 1 && getCurrentOutputType() == OutputType::KIT && clip->getNumNoteRows() >= 2) {

			for (uint8_t i = 0; i < note_edit::kSlots; i++) {
				if (const std::optional<note_edit::Press> press = note_edit::at(i)) {

					int32_t yDisplay = press->y;

					end_edit_pad_press(i);
					checkIfAllEditPadPressesEnded(false);
					reassessAuditionStatus(yDisplay);

					int32_t noteRowIndex = yDisplay + clip->yScroll;

					// Deleting a NoteRow outside the array would corrupt memory - skip this press instead
					if (noteRowIndex < 0 || noteRowIndex >= std::ssize(clip->noteRows)) {
						if (ALPHA_OR_BETA_VERSION) {
							FREEZE_WITH_ERROR("E323");
						}
						continue;
					}

					if (clip->isActiveOnOutput()) {
						NoteRow* noteRow = &clip->noteRows[noteRowIndex];
						if (noteRow->drum) {
							noteRow->drum->drumWontBeRenderedForAWhile();
						}
					}

					// One undo step; its drum stays in the kit (a save prunes it)
					KitRowGesture gesture{clip};
					const std::optional<project::NoteRowId> rowId = clip->noteRows[noteRowIndex].row_id();
					if (!rowId || gesture.apply(edits::RemoveNoteRow{clip_id(*clip), *rowId}) != Error::NONE) {
						break;
					}

					// Note: I should fix this - if deleting a NoteRow of a MIDI drum that we're auditioning via MIDI,
					// this will leave a stuck note...

					// If NoteRow was bottom half of screen...
					if (yDisplay < (kDisplayHeight >> 1)) {
						if (!noteRowIndex || std::ssize(clip->noteRows) >= (kDisplayHeight >> 1)) {
							clip->yScroll--;
						}
					}

					// Or top half of screen...
					else {
						if (!noteRowIndex && std::ssize(clip->noteRows) < (kDisplayHeight >> 1)) {
							clip->yScroll--;
						}
					}

					setSelectedDrum(nullptr, true);

					recalculateColours();
					uiNeedsRendering(this);

					// Can't remember why repopulateNoteRowsOnScreen() doesn't do the sidebar automatically?

					currentUIMode = UI_MODE_NONE;

					AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;

					break;
				}
			}
		}
	}

	// Kit + Shift + Save/Delete: shorcut that will delete all Kit rows that does not contain notes
	// (instead of pressing Note + Delete to do it one by one)
	else if (b == SAVE && currentUIMode != UI_MODE_NOTES_PRESSED && Buttons::isShiftButtonPressed()
	         && Buttons::isButtonPressed(KIT) && getCurrentOutputType() == OutputType::KIT
	         && (runtimeFeatureSettings.get(RuntimeFeatureSettingType::DeleteUnusedKitRows)
	             == RuntimeFeatureStateToggle::On)) {
		if (on) {
			InstrumentClip* clip = getCurrentInstrumentClip();

			if (!clip->containsAnyNotes()) {
				display->displayPopup(
				    deluge::l10n::get(deluge::l10n::String::STRING_FOR_AT_LEAST_ONE_ROW_NEEDS_TO_HAVE_NOTES));
			}
			else {
				// One undo step, from the end down, keeping one row
				KitRowGesture gesture{clip};
				for (int32_t i = std::ssize(clip->noteRows) - 1; i >= 0; i--) {
					NoteRow* noteRow = &clip->noteRows[i];
					if (noteRow->hasNoNotes() && std::ssize(clip->noteRows) > 1 && noteRow->row_id()) {
						(void)gesture.apply(edits::RemoveNoteRow{clip_id(*clip), *noteRow->row_id()});
					}
				}

				clip->yScroll = 0; // Reset scroll position
				gesture.record_scroll();

				setSelectedDrum(nullptr, true);

				recalculateColours();
				uiNeedsRendering(this);

				// Show popup to make it clear what just happened
				display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_DELETED_UNUSED_ROWS));
			}
		}
	}

	// Horizontal encoder button if learn button pressed. Make sure you let the "off" action slide past to the Editor
	else if (b == X_ENC && on && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		if (Buttons::isShiftButtonPressed()) {
			pasteNotes();
		}
		else {
			copyNotes(nullptr, false);
		}
	}
	else if (b == TEMPO_ENC && isUIModeActive(UI_MODE_AUDITIONING)
	         && runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize) == RuntimeFeatureStateToggle::On) {
		// Prevent Tempo pop-up when auditioning: audition + tempo press is how quantize/humanize all starts.
		// Intentionally not using PopupType::QUANITZE, so we display the info for the direction on first detent.
		display->popupTextTemporary(deluge::l10n::get(deluge::l10n::String::STRING_FOR_HUMANIZE_OR_QUANTIZE_ALL));
	}
	// Horizontal encoder button
	else if (b == X_ENC) {

		// If user wants to "multiple" Clip contents
		if (on && Buttons::isShiftButtonPressed() && !isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
			if (isNoUIModeActive()) {
				if (Buttons::isButtonPressed(deluge::hid::button::CROSS_SCREEN_EDIT)) {
					pasteNotes(false);
				}
				else {
					// Zoom to max if we weren't already there...

					if (!zoomToMax()) {
						// Or if we didn't need to do that, double Clip length
						doubleClipLengthAction();
					}
					else {
						displayZoomLevel();
					}
				}
			}
			// Whether or not we did the "multiply" action above, we need to be in this UI mode, e.g. for rotating
			// individual NoteRow
			enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
		}

		// Otherwise...
		else {
			if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
				if (on) {
					nudgeNotes(0);
				}
				else {
doCancelPopup:
					display->cancelPopup();
				}
			}
			else if (isUIModeActive(UI_MODE_AUDITIONING)) {
				if (!on) {
					note_edit::horizontal_released();
					goto doCancelPopup;
				}
			}
			goto passToOthers; // For exiting the UI mode, I think
		}
	}

	// Vertical encoder button
	else if (b == Y_ENC) {

		// If holding notes down...
		if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
			if (on) {
				// Just pop up number - don't do anything
				// Wait, why?
				editNoteRepeat(0);
				goto passToOthers;
			}
			else {
				goto doCancelPopup;
			}
		}

		// Or if auditioning...
		if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
			if (on) {

				// If in a Kit and multiple Drums auditioned, re-order them
				if (getCurrentOutputType() == OutputType::KIT) {
					const uint8_t selected_y = selected_row_y();
					for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
						if (yDisplay != selected_y && note_edit::row_auditioned(yDisplay)) {
							cancelAllAuditioning();
							InstrumentClip* clip = getCurrentInstrumentClip();
							const int32_t from = yDisplay + clip->yScroll;
							if (from >= 0 && from < std::ssize(clip->noteRows) && clip->noteRows[from].row_id()) {
								KitRowGesture gesture{clip};
								(void)gesture.apply(edits::MoveNoteRow{clip_id(*clip), *clip->noteRows[from].row_id(),
								                                       selected_y + clip->yScroll});
								reselect_display_row();
							}
							recalculateColours();
							uiNeedsRendering(this);
							goto passToOthers;
						}
					}
				}

				// Just pop up number - don't do anything
				// Wait, why?
				if (const std::optional<project::RowTarget> row = note_edit::selected_row()) {
					show_euclidean_events(*row);
				}
				goto passToOthers;
			}
			else {
				goto doCancelPopup;
			}
		}
	}

	else if (b == SELECT_ENC) {
		if (on) {
			if (currentUIMode == UI_MODE_NOTES_PRESSED) {
				if (enterNoteEditor()) {
					return ActionResult::DEALT_WITH;
				}
			}
			else if (currentUIMode == UI_MODE_AUDITIONING) {
				if (enterNoteRowEditor()) {
					return ActionResult::DEALT_WITH;
				}
			}
			goto passToOthers;
		}
	}
	else {
passToOthers:
		ActionResult result = InstrumentClipMinder::buttonAction(b, on);
		if (result != ActionResult::NOT_DEALT_WITH) {
			return result;
		}

		return ClipView::buttonAction(b, on);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::timerCallback() {
	using namespace deluge::hid::button;

	// Reveal the macro sidebar only once the Session button has been held past the long-press threshold.
	if (isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON) && !sessionMacroSidebarActive
	    && Buttons::isButtonPressed(SESSION_VIEW)) {
		sessionMacroSidebarActive = true;
		uiNeedsRendering(this, 0, 0xFFFFFFFF);
	}

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::handleScaleButtonAction(bool on) {
	// Kits can't do scales!
	if (getCurrentOutputType() == OutputType::KIT) {
		if (on) {
			indicator_leds::indicateAlertOnLed(IndicatorLED::KIT);
		}
		return ActionResult::DEALT_WITH;
	}

	// Held grid pads are tied to their notes by screen row and changing the scale moves notes to other rows
	// just end the presses for sanity
	if (on && note_edit::count() > 0) {
		endAllEditPadPresses();
	}

	actionLogger.deleteAllLogs(); // Can't undo past this!

	bool inScaleMode = getCurrentInstrumentClip()->inScaleMode;

	if (on && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		if (!inScaleMode) {
			commandEnterScaleMode();
		}
		return commandLearnUserScale();
	}
	else if (on && inScaleMode && Buttons::isShiftButtonPressed()) {
		// If we're note in scale mode, we defer to commands that
		// will instead enter the scale mode.
		return commandSelectScale();
	}
	else if (on && oneNoteAuditioning()) {
		if (inScaleMode) {
			return commandChangeRootNote(selected_row_y());
		}
		else {
			return commandEnterScaleModeWithRoot(selected_row_y());
		}
	}
	else if (on) {
		currentUIMode = UI_MODE_SCALE_MODE_BUTTON_PRESSED;
		toggleScaleModeOnButtonRelease = true;
		scaleButtonPressTime = AudioEngine::audioSampleTimer;
		// if you're already in scale mode, display the current scale
		if (getCurrentInstrumentClip()->inScaleMode) {
			currentSong->displayCurrentRootNoteAndScaleName();
		}
		return commandFlashRootNote();
	}
	else {
		// Button release
		exitUIMode(UI_MODE_SCALE_MODE_BUTTON_PRESSED);
		if (toggleScaleModeOnButtonRelease && isShortPress(scaleButtonPressTime)) {
			toggleScaleModeOnButtonRelease = false;
			if (inScaleMode) {
				display->cancelPopup();
				return commandExitScaleMode();
			}
			else {
				return commandEnterScaleMode();
			}
		}
	}
	return ActionResult::DEALT_WITH;
}

bool InstrumentClipView::handleInstrumentChange(OutputType outputType,
                                                deluge::storage::PresetConsumer newInstrumentConsumer,
                                                deluge::storage::PresetConsumer changeTypeConsumer) {
	bool is_fm = false;
	bool isMIDIorCV = util::one_of(outputType, {OutputType::MIDI_OUT, OutputType::CV});

	if (outputType == OutputType::SYNTH) {
		is_fm = Buttons::isButtonPressed(deluge::hid::button::MOD7);
	}

	if (!isMIDIorCV && (is_fm || Buttons::isShiftButtonPressed())) {
		return createNewInstrument(outputType, is_fm, newInstrumentConsumer);
	}
	else {
		// Its own consumer, not the creation one: the two branches deliver different gestures and each
		// caller's tail runs from its own completion. See handleInstrumentChange()'s doc.
		return changeOutputType(outputType, changeTypeConsumer);
	}
}

void InstrumentClipView::createDrumForAuditionedNoteRow(DrumType drumType) {
	if (getCurrentOutputType() != OutputType::KIT) {
		return;
	}

	if (playbackHandler.isEitherClockActive() && playbackHandler.ticksLeftInCountIn) {
		return;
	}

	Error error;
	NoteRow* noteRow;
	int32_t noteRowIndex;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// A MIDI or gate drum's row and kit row are one undo step; a sound drum ends in a preset load, which clears the
	// history
	Kit* kit = getCurrentKit();
	if (drumType != DrumType::SOUND && !kit->id()) {
		return; // the records hold no rows for a kit with no id
	}
	KitRowGesture gesture{getCurrentInstrumentClip()};
	if (drumType == DrumType::SOUND) {
		actionLogger.deleteAllLogs();
	}

	// The row auditioned again once it has its drum: the new row, which may lie off the screen, or the selected one
	bool resume_audition = true;
	if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
		currentUIMode = UI_MODE_AUDITIONING;

		// Make a new NoteRow
		noteRow = drumType == DrumType::SOUND
		              ? getOrCreateEmptyNoteRowForKit(modelStack, yDisplayOfNewNoteRow, &noteRowIndex)
		              : addEmptyKitNoteRow(gesture, yDisplayOfNewNoteRow, &noteRowIndex);
		if (!noteRow) {
ramError:
			error = Error::INSUFFICIENT_RAM;
			display->displayError(Error::INSUFFICIENT_RAM);
			return;
		}

		uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);

		select_display_row(yDisplayOfNewNoteRow);
		resume_audition = yDisplayOfNewNoteRow < kDisplayHeight;
	}

	else {
		cutAuditionedNotesToOne();
		noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(selected_row_y(), currentSong, &noteRowIndex);
		if (noteRow->drum) {
			if (drumType != DrumType::SOUND && noteRow->drum->type == drumType) {
				// If it's already that kind of Drum, well, no need to do it again
				return;
			}
			noteRow->drum->drumWontBeRenderedForAWhile();
		}

		note_edit::audition_release(selected_row_y());
		reassessAuditionStatus(selected_row_y());
	}

	if (drumType == DrumType::SOUND) {
		SoundDrum* drum;
		if (noteRow->drum && noteRow->drum->type == DrumType::SOUND) {
			drum = (SoundDrum*)noteRow->drum;
		}
		else {
			drum = nullptr;
		}

		(void)deluge::gui::ui::openSynthToKitRowBrowser(*kit, *getCurrentInstrumentClip(), drum, *noteRow);
	}

	else {

		// A kit row of the drum's kind, and the row playing it
		edits::AddKitRow addEdit{project::TrackId{*kit->id()}, INT32_MAX,
		                         project::DocDrum{.drum_type = drumType,
		                                          .channel = static_cast<uint8_t>(drumType == DrumType::GATE ? 2 : 0)}};
		if (gesture.apply(addEdit) != Error::NONE || !addEdit.id() || !noteRow->row_id()) {
			goto ramError;
		}
		// A failure leaves what was done in the gesture's step, which undoes it
		if (gesture.apply(
		        edits::SetNoteRowKitRow{clip_id(*getCurrentInstrumentClip()), *noteRow->row_id(), addEdit.id()})
		    != Error::NONE) {
			goto ramError;
		}
		Drum* newDrum = kit->drumWithId(std::to_underlying(*addEdit.id()));
		if (newDrum == nullptr) {
			goto ramError; // its drum could not be built
		}
		drawDrumName(newDrum);
		setSelectedDrum(newDrum, true);
	}

	if (resume_audition) {
		hold_display_row(selected_row_y(), RowHold::RESUME);
		reassessAuditionStatus(selected_row_y());
	}
}

void InstrumentClipView::modEncoderButtonAction(uint8_t whichModEncoder, bool on) {

	// Copy / paste uses presses; releases must still reach the sound to stop stutter.
	if (on && Buttons::isButtonPressed(deluge::hid::button::LEARN)) {
		if (Buttons::isShiftButtonPressed()) {
			pasteAutomation(whichModEncoder);
		}
		else {
			copyAutomation(whichModEncoder);
		}
	}
	else {
		deluge::gui::ui::root_knobs::push(whichModEncoder, on);
	}
}

void InstrumentClipView::copyAutomation(int32_t whichModEncoder, int32_t navSysId) {
	int32_t xScroll = currentSong->persistentView.xScroll[navSysId];
	int32_t xZoom = currentSong->persistentView.xZoom[navSysId];

	if (copiedParamAutomation.nodes) {
		delugeDealloc(copiedParamAutomation.nodes);
		copiedParamAutomation.nodes = nullptr;
		copiedParamAutomation.numNodes = 0;
	}

	int32_t startPos = getPosFromSquare(0, xScroll, xZoom);
	int32_t endPos = getPosFromSquare(kDisplayWidth, xScroll, xZoom);
	if (startPos == endPos) {
		return;
	}

	const std::optional<deluge::project::ParamAddress> address =
	    deluge::gui::ui::root_knobs::knob_address(whichModEncoder);
	if (!address) {
		return;
	}

	// The knob's param as a read shows it: the take's while the arrangement records the clip.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* modelStack = deluge::bridge::paramStackFollowingTake(*currentSong, *address, memory);
	if (modelStack && modelStack->autoParam) {

		// Ok this is cursed, but will work fine so long as
		// the possibly invalid memory here doesn't accidentally
		// equal modelStack->paramCollection.
		bool isPatchCable = (modelStack->paramCollection == modelStack->paramManager->getPatchCableSetAllowJibberish());
		modelStack->autoParam->copy(startPos, endPos, &copiedParamAutomation, isPatchCable, modelStack);

		if (copiedParamAutomation.nodes) {
			display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUTOMATION_COPIED));
			return;
		}
	}

	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_AUTOMATION_TO_COPY));
}

void InstrumentClipView::copyNotes(Serializer* writer, bool selectedDrumOnly) {

	bool copyToFile = false;
	if (writer) {
		copyToFile = true;
		writer->reset();
	}

	// Clear out previously copied stuff
	deleteCopiedNoteRows();

	int32_t startPos = getPosFromSquare(0);
	int32_t endPos = getPosFromSquare(kDisplayWidth);

	copiedScreenWidth = endPos - startPos;
	if (copiedScreenWidth == 0) {
		return;
	}

	copiedScaleType = getCurrentInstrumentClip()->getScaleType();
	// getCurrentClip()->yScroll;
	copiedYNoteOfBottomRow = getCurrentInstrumentClip()->getYNoteFromYDisplay(0, currentSong);

	if (copyToFile) {
		writer->writeOpeningTag("pattern");
		writer->writeOpeningTagBeginning("attributes");

		writer->writeAttribute("patternVersion", PATTERN_FILE_VERSION);
		writer->writeAttribute("screenWidth", copiedScreenWidth);
		writer->writeAttribute("scaleType", static_cast<int32_t>(copiedScaleType));
		writer->writeAttribute("yNoteOfBottomRow", getCurrentInstrumentClip()->getYNoteFromYDisplay(0, currentSong));

		writer->closeTag();

		writer->writeArrayStart("noteRows");
	}

	CopiedNoteRow** prevPointer = &firstCopiedNoteRow;
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	uint8_t isFilteredCopy = note_edit::auditioned_count() > 0; // any note rows pesseed

	for (int32_t i = 0; i < std::ssize(getCurrentInstrumentClip()->noteRows); i++) {
		NoteRow* thisNoteRow = &getCurrentInstrumentClip()->noteRows[i];
		/* this is a little hacky, ideally we could get the yDisplay
		   of thisNoteRow efficiently, but the one we calculate will have to do now

		   considered isNoteRowAuditioning but that required a modelstack and this was leaner
		*/
		int32_t noteRowYDisplay;
		int32_t accidentalOffset = 0;
		if (getCurrentOutputType() == OutputType::KIT) { // yDisplay for Kits
			noteRowYDisplay = i - getCurrentInstrumentClip()->yScroll;
		}
		else { // Or for non-Kits
			// An accidental is copied along with the in-scale row it is displayed on
			accidentalOffset =
			    thisNoteRow->y() - getCurrentInstrumentClip()->getDisplayAnchorYNote(thisNoteRow->y(), currentSong);
			int32_t yVisual = currentSong->project.scale.key.getYVisualFromYNote(
			    thisNoteRow->y() - accidentalOffset, getCurrentInstrumentClip()->inScaleMode);
			noteRowYDisplay = yVisual - getCurrentInstrumentClip()->yScroll;
		}
		if (isFilteredCopy) {
			if (noteRowYDisplay < 0 || noteRowYDisplay >= kDisplayHeight || !note_edit::row_auditioned(noteRowYDisplay))
				continue;
		}
		if (getCurrentOutputType() == OutputType::KIT && thisNoteRow->drum != getCurrentKit()->selected_drum()
		    && selectedDrumOnly) {
			continue;
		}
		if (getCurrentOutputType() == OutputType::KIT && selectedDrumOnly) {
			noteRowYDisplay = 0;
		}

		// If this NoteRow has any notes...
		if (!thisNoteRow->hasNoNotes()) {

			// And if any of them are in the right zone...
			int32_t startI = thisNoteRow->notes.firstAtOrAfter(startPos);
			int32_t endI = thisNoteRow->notes.firstAtOrAfter(endPos);

			int32_t numNotes = endI - startI;

			if (numNotes > 0) {
				// Paul: Might make sense to put these into Internal?
				void* copiedNoteRowMemory = deluge::memory::alloc_sdram(sizeof(CopiedNoteRow));
				if (!copiedNoteRowMemory) {
ramError:
					deleteCopiedNoteRows();
					display->displayError(Error::INSUFFICIENT_RAM);
					return;
				}

				// Make the new CopiedNoteRow object
				CopiedNoteRow* newCopiedNoteRow = new (copiedNoteRowMemory) CopiedNoteRow();

				// Put that on the list
				*prevPointer = newCopiedNoteRow;
				prevPointer = &newCopiedNoteRow->next;

				// Allocate some memory for the notes
				// Paul: Might make sense to put these into Internal?
				newCopiedNoteRow->notes = (Note*)deluge::memory::alloc_sdram(sizeof(Note) * numNotes);

				if (!newCopiedNoteRow->notes) {
					goto ramError;
				}

				// Fill in some details for the row
				newCopiedNoteRow->numNotes = numNotes;
				newCopiedNoteRow->yNote = thisNoteRow->y();
				newCopiedNoteRow->yDisplay = noteRowYDisplay;
				newCopiedNoteRow->accidentalOffset = accidentalOffset;

				if (copyToFile) {
					writer->writeOpeningTagBeginning("noteRow");

					writer->writeAttribute("numNotes", numNotes);
					writer->writeAttribute("yNote", thisNoteRow->y());
					writer->writeAttribute("yDisplay", noteRowYDisplay);
					writer->insertCommaIfNeeded();
					writer->write("\n");
					writer->printIndents();
					writer->writeTagNameAndSeperator("noteDataWithSplitProb");
					writer->write("\"0x");
				}

				// Fill in all the Notes' details
				for (int32_t n = 0; n < numNotes; n++) {
					Note* noteToCopy = &thisNoteRow->notes[n + startI];
					Note* newNote = &newCopiedNoteRow->notes[n];
					newNote->pos = noteToCopy->pos - startPos;
					newNote->length = std::min(noteToCopy->length,
					                           endPos - noteToCopy->pos); // Ensure we don't copy the portion of the
					                                                      // tail that extends beyond the screen
					newNote->velocity = noteToCopy->velocity;
					newNote->probability = noteToCopy->probability;
					newNote->lift = noteToCopy->lift;
					newNote->iterance = noteToCopy->iterance;
					newNote->fill = noteToCopy->fill;

					if (copyToFile) {

						char buffer[9];

						intToHex(newNote->pos, buffer);
						writer->write(buffer);

						intToHex(newNote->getLength(), buffer);
						writer->write(buffer);

						intToHex(newNote->getVelocity(), buffer, 2);
						writer->write(buffer);

						intToHex(newNote->getLift(), buffer, 2);
						writer->write(buffer);

						intToHex(newNote->getProbability(), buffer, 2);
						writer->write(buffer);

						intToHex(newNote->getIterance().packed(), buffer, 4);
						writer->write(buffer);

						intToHex(newNote->getFill(), buffer, 2);
						writer->write(buffer);
					}
				}

				if (copyToFile) {
					writer->write("\"");
					writer->closeTag();
				}
			}
		}
	}

	if (copyToFile) {
		writer->writeArrayEnding("noteRows");
		writer->writeClosingTag("pattern");
	}

	if (copyToFile) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_PATTERN_SAVED));
	}
	else {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NOTES_COPIED));
	}
}

void InstrumentClipView::copyNotesToFile(Serializer& writer, bool selectedDrumOnly) {
	copyNotes(&writer, selectedDrumOnly);
}

void InstrumentClipView::deleteCopiedNoteRows() {
	while (firstCopiedNoteRow) {
		CopiedNoteRow* toDelete = firstCopiedNoteRow;
		firstCopiedNoteRow = firstCopiedNoteRow->next;
		toDelete->~CopiedNoteRow();
		delugeDealloc(toDelete);
	}
}

void InstrumentClipView::pasteAutomation(int32_t whichModEncoder, int32_t navSysId) {
	int32_t xScroll = currentSong->persistentView.xScroll[navSysId];
	int32_t xZoom = currentSong->persistentView.xZoom[navSysId];

	if (!copiedParamAutomation.nodes) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NO_AUTOMATION_TO_PASTE));
		return;
	}

	int32_t startPos = getPosFromSquare(0, xScroll, xZoom);
	int32_t endPos = getPosFromSquare(kDisplayWidth, xScroll, xZoom);

	int32_t pastedAutomationWidth = endPos - startPos;
	if (pastedAutomationWidth == 0) {
		return;
	}

	float scaleFactor = (float)pastedAutomationWidth / copiedParamAutomation.width;

	// The knob's param, made where it is a cable not made yet, in the take while the arrangement records.
	const std::optional<deluge::project::ParamAddress> address =
	    deluge::gui::ui::root_knobs::knob_address(whichModEncoder);
	if (!address) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION));
		return;
	}
	deluge::edits::Context editCtx{*currentSong, currentSong->project};
	deluge::edits::PasteParamAutomation paste{*address, startPos, endPos, scaleFactor, &copiedParamAutomation};
	if (deluge::edits::apply(editCtx, paste) != Error::NONE) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION));
		return;
	}

	display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_AUTOMATION_PASTED));
	if (playbackHandler.isEitherClockActive()) {
		currentPlaybackMode->reversionDone(); // Re-gets automation and stuff
	}
}

void InstrumentClipView::patternPreview() {
	if (!playbackHandler.playbackState) {
		playbackHandler.setupPlaybackUsingInternalClock(0, false, true, false);
	}
	else {
		playbackHandler.endPlayback();
	}
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstack-usage="
void InstrumentClipView::pasteNotes(bool overwriteExisting, bool pasteFromFile, bool noScaling, bool previewOnly,
                                    bool selectedDrumOnly) {

	if (!firstCopiedNoteRow) {
		return;
	}

	if (false) {
ramError:
		display->displayError(Error::INSUFFICIENT_RAM);
		return;
	}

	int32_t startPos = getPosFromSquare(0);
	int32_t endPos = getPosFromSquare(kDisplayWidth);

	int32_t pastedScreenWidth = endPos - startPos;
	if (pastedScreenWidth == 0) {
		return;
	}

	ScaleType pastedScaleType = getCurrentInstrumentClip()->getScaleType();

	float scaleFactor = (float)pastedScreenWidth / (uint32_t)copiedScreenWidth;

	if (noScaling) {
		scaleFactor = 1;
		if (pastedScreenWidth > copiedScreenWidth) {
			if (copiedScreenWidth <= (uint32_t)kMaxSequenceLength) {
				lengthenClip(copiedScreenWidth);
			}
		}
		else if (pastedScreenWidth < copiedScreenWidth) {
			if (copiedScreenWidth > 0) {
				shortenClip(copiedScreenWidth);
			}
		}
		// Zoom to Windowsize for pasting
		zoomToMax();
		endPos = getPosFromSquare(kDisplayWidth);
		pastedScreenWidth = endPos - startPos;
	}

	Action* action;

	// If pasting from File, preview changes should be grouped to one Action
	if (pasteFromFile) {
		action = actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED);
	}
	else {
		action = actionLogger.getNewAction(ActionType::NOTES_PASTE, ActionAddition::NOT_ALLOWED);
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	if (overwriteExisting && !selectedDrumOnly) {
		getCurrentInstrumentClip()->clearArea(modelStack, startPos, endPos, action);
	}

	// Kit
	if (getCurrentOutputType() == OutputType::KIT) {
		for (CopiedNoteRow* thisCopiedNoteRow = firstCopiedNoteRow; thisCopiedNoteRow;
		     thisCopiedNoteRow = thisCopiedNoteRow->next) {
			// the vertical offset of the copied y note added to the current yscr
			int32_t noteRowId = thisCopiedNoteRow->yDisplay + getCurrentInstrumentClip()->yScroll;

			if (noteRowId < 0) {
				continue;
			}
			if (noteRowId >= std::ssize(getCurrentInstrumentClip()->noteRows)) {
				break;
			}
			if (selectedDrumOnly) {
				// Paste into the selected drum's NoteRow. Its place in the Kit's rows is not a NoteRow index
				// (the two orders differ, and it's -1 with no drum selected).
				Drum* selectedDrum = getCurrentKit()->selected_drum();
				if (!selectedDrum || !getCurrentInstrumentClip()->getNoteRowForDrum(selectedDrum, &noteRowId)) {
					break;
				}
			}

			NoteRow* thisNoteRow = &getCurrentInstrumentClip()->noteRows[noteRowId];

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);

			if (overwriteExisting && selectedDrumOnly) {
				thisNoteRow->clearArea(startPos, endPos - startPos, modelStackWithNoteRow, action,
				                       getCurrentInstrumentClip()->loopLength()); // No cross-screen
			}

			deluge::edits::Context pasteCtx{*currentSong, currentSong->project};
			deluge::edits::PasteNoteRow pasteEdit{deluge::edits::noteRowAddressFor(*modelStackWithNoteRow),
			                                      thisCopiedNoteRow,
			                                      scaleFactor,
			                                      endPos,
			                                      action,
			                                      modelStackWithNoteRow};
			if (deluge::edits::apply(pasteCtx, pasteEdit) != Error::NONE) {
				goto ramError;
			}
		}
	}

	// Non-kit
	else {

		// If neither the source nor the destination was a kit Clip, and one had a scale and the other didn't, we want
		// to preserve some scale information which we otherwise wouldn't
		bool shouldPreserveScale = (copiedScaleType != ScaleType::KIT && copiedScaleType != pastedScaleType);

		for (CopiedNoteRow* thisCopiedNoteRow = firstCopiedNoteRow; thisCopiedNoteRow;
		     thisCopiedNoteRow = thisCopiedNoteRow->next) {
			int32_t yNote;

			if (shouldPreserveScale) {
				yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(0, currentSong) + thisCopiedNoteRow->yNote
				        - copiedYNoteOfBottomRow;
			}
			else {
				yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(thisCopiedNoteRow->yDisplay, currentSong)
				        + thisCopiedNoteRow->accidentalOffset;
			}

			ModelStackWithNoteRow* modelStackWithNoteRow =
			    getCurrentInstrumentClip()->getOrCreateNoteRowForYNote(yNote, modelStack);
			NoteRow* thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();
			if (!thisNoteRow) {
				goto ramError;
			}

			deluge::edits::Context pasteCtx{*currentSong, currentSong->project};
			deluge::edits::PasteNoteRow pasteEdit{deluge::edits::noteRowAddressFor(*modelStackWithNoteRow),
			                                      thisCopiedNoteRow,
			                                      scaleFactor,
			                                      endPos,
			                                      action,
			                                      modelStackWithNoteRow};
			if (deluge::edits::apply(pasteCtx, pasteEdit) != Error::NONE) {
				goto ramError;
			}
		}
	}

getOut:
	recalculateColours();
	uiNeedsRendering(this);
	if (previewOnly) {
		if (copiedScreenWidth / 16 != currentSong->persistentView.xZoom[getNavSysId()]) {
			char buffer[29];
			etl::string<30> from;
			etl::string<30> to;
			currentSong->getNoteLengthName(from, copiedScreenWidth / 16, "-notes", true);
			currentSong->getNoteLengthName(to, currentSong->persistentView.xZoom[getNavSysId()], "-notes", true);
			snprintf(buffer, sizeof(buffer), "%s -> %s", from.data(), to.data());
			display->displayPopup(buffer, 5);
		}
	}
	else {
		// final Paste of Pattern
		actionLogger.closeAction(ActionType::PATTERN_PASTE);
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_NOTES_PASTED));
	}
}
#pragma GCC diagnostic pop

Error InstrumentClipView::pasteNotesFromFile(Deserializer& reader, bool overwriteExisting, bool noScaling,
                                             bool previewOnly, bool selectedDrumOnly) {
	Error error = Error::NONE;

	if (false) {
ramError:
		display->displayError(Error::INSUFFICIENT_RAM);
		return Error::INSUFFICIENT_RAM;
	}

	reader.match('{');

	char const* tagName;

	deleteCopiedNoteRows();

	CopiedNoteRow** prevPointer = &firstCopiedNoteRow;
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	int32_t readAutomationUpToPos = kMaxSequenceLength;

	int32_t startPos = instrumentClipView.getPosFromSquare(0);
	int32_t endPos = instrumentClipView.getPosFromSquare(kDisplayWidth);

	int32_t pastedScreenWidth = endPos - startPos;
	float scaleFactor = 0;
	std::string patternVersion;

	if (pastedScreenWidth == 0) {
		return Error::NONE;
	}

	while (*(tagName = reader.readNextTagOrAttributeName())) {
		uint16_t noteHexLength;
		if (!strcmp(tagName, "attributes")) {
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "patternVersion")) {
					reader.readTagOrAttributeValueString(patternVersion);
					if (!(patternVersion == PATTERN_FILE_VERSION)) {
						display->displayError(Error::INVALID_PATTERN_VERSION);
						return Error::INVALID_PATTERN_VERSION;
					}
				}
				else if (!strcmp(tagName, "scaleType")) {
					copiedScaleType = static_cast<ScaleType>(reader.readTagOrAttributeValueInt());
				}
				else if (!strcmp(tagName, "yNoteOfBottomRow")) {
					copiedYNoteOfBottomRow = reader.readTagOrAttributeValueInt();
				}
				else if (!strcmp(tagName, "screenWidth")) {
					copiedScreenWidth = reader.readTagOrAttributeValueInt();
				}
			}
		}
		else if (!strcmp(tagName, "noteRows")) {
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "noteRow")) {

					void* copiedNoteRowMemory = deluge::memory::alloc_sdram(sizeof(CopiedNoteRow));
					if (!copiedNoteRowMemory) {
						deleteCopiedNoteRows();
						display->displayError(Error::INSUFFICIENT_RAM);
						return Error::INSUFFICIENT_RAM;
					}

					// Make the new CopiedNoteRow object
					CopiedNoteRow* newCopiedNoteRow = new (copiedNoteRowMemory) CopiedNoteRow();

					// Put that on the list
					*prevPointer = newCopiedNoteRow;
					prevPointer = &newCopiedNoteRow->next;

					int32_t currentNote = 0;

					while (*(tagName = reader.readNextTagOrAttributeName())) {
						if (!strcmp(tagName, "numNotes")) {

							int32_t numNotes = reader.readTagOrAttributeValueInt();

							// The file is untrusted: a repeated tag mustn't leak, and the size mustn't wrap (0 would
							// ask the allocator for its biggest block)
							if (newCopiedNoteRow->notes) {
								deluge::memory::dealloc(newCopiedNoteRow->notes);
								newCopiedNoteRow->notes = nullptr;
							}
							newCopiedNoteRow->numNotes = 0;
							currentNote = 0;

							if (numNotes > 0 && numNotes <= INT32_MAX / (int32_t)sizeof(Note)) {
								newCopiedNoteRow->notes = (Note*)deluge::memory::alloc_sdram(sizeof(Note) * numNotes);
								if (!newCopiedNoteRow->notes) {
									deleteCopiedNoteRows();
									display->displayError(Error::INSUFFICIENT_RAM);
									return Error::INSUFFICIENT_RAM;
								}
								newCopiedNoteRow->numNotes = numNotes;
							}
						}
						else if (!strcmp(tagName, "yNote")) {
							int16_t yNote = reader.readTagOrAttributeValueInt();
							newCopiedNoteRow->yNote = yNote;
						}
						else if (!strcmp(tagName, "yDisplay")) {
							int16_t yDisplay = reader.readTagOrAttributeValueInt();
							newCopiedNoteRow->yDisplay = yDisplay;
						}
						else if (!strcmp(tagName, "noteDataWithSplitProb")) {

							noteHexLength = 28;
							int32_t minPos = 0;
							int32_t numElementsToAllocateFor = 0;

							if (!reader.prepareToReadTagOrAttributeValueOneCharAtATime()) {
								goto getOut;
							}

							{
								char const* firstChars = reader.readNextCharsOfTagOrAttributeValue(2);
								if (!firstChars || *(uint16_t*)firstChars != charsToIntegerConstant('0', 'x')) {
									goto getOut;
								}
							}

							while (true) {

								char const* hexChars = reader.readNextCharsOfTagOrAttributeValue(noteHexLength);
								if (!hexChars) {

									goto getOut;
								}

								// Never write past what numNotes allocated (or at all, if it hasn't been read). Keep
								// reading so the rest of the value is consumed.
								if (currentNote >= newCopiedNoteRow->numNotes) {
									continue;
								}

								Note* newNote = &newCopiedNoteRow->notes[currentNote];

								int32_t pos = hexToIntFixedLength(hexChars, 8);
								int32_t length = hexToIntFixedLength(&hexChars[8], 8);
								uint8_t velocity = hexToIntFixedLength(&hexChars[16], 2);
								uint8_t lift, probability, fill;
								Iterance iterance;
								fill = hexToIntFixedLength(&hexChars[26], 2);
								iterance =
								    deluge::project::Iterance::from_packed(hexToIntFixedLength(&hexChars[22], 4));
								probability = hexToIntFixedLength(&hexChars[20], 2);
								lift = hexToIntFixedLength(&hexChars[18], 2);
								if (lift == 0 || lift > 127) {
									lift = kDefaultLiftValue;
								}

								newNote->pos = pos;
								newNote->length = length;
								newNote->velocity = velocity;
								newNote->probability = probability;
								newNote->lift = lift;
								newNote->iterance = iterance;
								newNote->fill = fill;

								currentNote++;
							}
getOut: {}
						}
					}

					// Only paste notes that were actually read - the rest of the allocation is uninitialised
					newCopiedNoteRow->numNotes = std::min(newCopiedNoteRow->numNotes, currentNote);
				}
			}
		}
	}

	// Pasting notes to the View
	pasteNotes(overwriteExisting, true, noScaling, previewOnly, selectedDrumOnly);

	return Error::NONE;
}

void InstrumentClipView::doubleClipLengthAction() {

	// If too big...
	if (getCurrentClip()->loopLength() > (kMaxSequenceLength >> 1)) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_MAXIMUM_LENGTH_REACHED));
		return;
	}

	// MultiplyClip opens the Action, records the ConsequenceInstrumentClipMultiply before the mutation, and
	// doubles the clip. action() gives us the Action back to stamp its AFTER zoom/scroll (Action view-state).
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, getCurrentClip());
	deluge::edits::Context clipCtx{*currentSong, currentSong->project};
	deluge::edits::MultiplyClip multiplyEdit{deluge::edits::clipAddressFor(*getCurrentClip()), modelStack};
	deluge::edits::apply(clipCtx, multiplyEdit);
	Action* action = multiplyEdit.action();

	zoomToMax(false);

	if (action) {
		action->xZoomClip[AFTER] = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
		action->xScrollClip[AFTER] = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	}

	displayZoomLevel();

	display->consoleText("Clip multiplied");
}

// The acquisition reads the card (InstrumentLoad's walk finds an unused slot name), so InstrumentLoad
// runs it; the follow-up runs in completeNewInstrument() instead -- see this function's declaration
// for why the return is always false.
bool InstrumentClipView::createNewInstrument(OutputType newOutputType, bool is_dx,
                                             deluge::storage::PresetConsumer consumer) {
	InstrumentClipMinder::beginNewInstrumentAcquisition(newOutputType, is_dx, consumer);
	return false;
}

bool InstrumentClipView::completeNewInstrument(InstrumentClip* clip, OutputType newOutputType, bool is_dx,
                                               const deluge::storage::AcquireResult& acquired) {
	if (InstrumentClipMinder::createNewInstrument(clip, newOutputType, is_dx, acquired)) {
		recalculateColours();
		uiNeedsRendering(getRootUI());

		if (newOutputType == OutputType::KIT) {
			alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* modelStack =
			    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);

			NoteRow* noteRow = &clip->noteRows[0];

			ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(0, noteRow);

			enterDrumCreator(modelStackWithNoteRow);
		}

		return true;
	}

	return false;
}

bool InstrumentClipView::changeOutputType(OutputType newOutputType, deluge::storage::PresetConsumer consumer) {

	if (getCurrentOutputType() == newOutputType) {
		return false;
	}

	// The redraw cannot run right here: for Synth/Kit this bool means "dispatched", not "swapped", so
	// running it here would repaint the CLIP'S OLD instrument. completeChangeOutputType() below runs
	// it instead, once the swap (if any) has actually happened,
	// whether that was synchronous (MIDI/CV) or deferred (Synth/Kit). A consumer is always passed
	// explicitly: InstrumentClipMinder::changeOutputType()'s default (ViewChangeTypeMinder) is for
	// callers that reach IT directly, bypassing this class -- this call is not one of those.
	return InstrumentClipMinder::changeOutputType(newOutputType, consumer);
}

bool InstrumentClipView::completeChangeOutputType(OutputType newOutputType, InstrumentClip* clip, bool doBlink,
                                                  const deluge::storage::AcquireResult* acquired) {
	bool success = view.completeChangeOutputType(newOutputType, clip, doBlink, acquired);
	if (success) {
		// Qualified deliberately: InstrumentClipMinder::changeOutputType()'s old eager tail called
		// setLedStates() from ITS OWN (non-virtual) scope, which always resolved to this base version,
		// never InstrumentClipView::setLedStates()'s extra KEYBOARD-LED bit -- an unqualified call here
		// would silently pick up that extra behaviour instead of reproducing what actually ran before.
		InstrumentClipMinder::setLedStates();
		recalculateColours();
		uiNeedsRendering(getRootUI());
	}
	return success;
}

void InstrumentClipView::selectEncoderAction(int8_t offset) {

	exitedShortcutOverview = true;
	uiNeedsRendering(this);
	// User may be trying to edit noteCode...
	if (currentUIMode == UI_MODE_AUDITIONING) {
		if (Buttons::isButtonPressed(deluge::hid::button::SELECT_ENC)) {

			if (playbackHandler.isEitherClockActive() && playbackHandler.ticksLeftInCountIn) {
				return;
			}

			cutAuditionedNotesToOne();
			offsetNoteCodeAction(offset);
		}
		else {
			handleProbabilityOrIteranceEditing(offset, true);
		}
	}

	// Or set / create a new Drum
	else if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
		if (Buttons::isButtonPressed(deluge::hid::button::SELECT_ENC)) {
			drumForNewNoteRow = flipThroughAvailableDrums(offset, drumForNewNoteRow, true);
			// setSelectedDrum(drumForNewNoteRow); // Can't - it doesn't have a NoteRow, and so we don't really know
			// where its ParamManager is!
			drawDrumName(drumForNewNoteRow);
		}
	}

	// Or, if user holding a note(s) down, we'll adjust probability / iterance instead
	else if (currentUIMode == UI_MODE_NOTES_PRESSED) {
		handleProbabilityOrIteranceEditing(offset, false);
	}
	// Or, normal option - trying to change Instrument presets
	else {
		InstrumentClipMinder::selectEncoderAction(offset);

		InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip->output->type == OutputType::MIDI_OUT
		    && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
		    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
			exitScaleMode();
			clip->inScaleMode = false;
		}
	}
}

void InstrumentClipView::handleProbabilityOrIteranceEditing(int8_t offset, bool editNoteRow) {
	const std::optional<project::NoteParam> param = deluge::gui::shell_host::probability_or_iterance_turn(offset);
	if (!param.has_value()) {
		return;
	}
	if (!editNoteRow) {
		change_notes(note_edit::note_targets(), {.param = *param, .offset = offset, .through_custom = false});
	}
	else if (const std::optional<project::RowTarget> row = note_edit::selected_row()) {
		(void)change_row(*row, {.param = *deluge::gui::shell_host::probability_or_iterance_row_turn(offset),
		                        .offset = offset,
		                        .through_custom = false});
	}
}

const uint32_t editPadActionUIModes[] = {UI_MODE_NOTES_PRESSED, UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON, 0};

const uint32_t mutePadActionUIModes[] = {UI_MODE_AUDITIONING, UI_MODE_STUTTERING, 0};

const uint32_t auditionPadActionUIModes[] = {UI_MODE_AUDITIONING,
                                             UI_MODE_ADDING_DRUM_NOTEROW,
                                             UI_MODE_HORIZONTAL_SCROLL,
                                             UI_MODE_RECORD_COUNT_IN,
                                             UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                             UI_MODE_HOLDING_LOAD_BUTTON,
                                             0};

ActionResult InstrumentClipView::padAction(int32_t x, int32_t y, int32_t velocity) {

	// Drum Randomizer. The gesture is LOAD held, which sets UI_MODE_HOLDING_LOAD_BUTTON, so this refuses only a
	// randomize already running -- the mode potentiallyRandomizeDrumSamples() closes over its walk. Asking for
	// UI_MODE_NONE here refused every press instead, including its own gesture's.
	if (x == 15 && y == 2 && velocity > 0 && currentUIMode != UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES
	    && runtimeFeatureSettings.get(RuntimeFeatureSettingType::DrumRandomizer) == RuntimeFeatureStateToggle::On
	    && getCurrentOutputType() == OutputType::KIT && Buttons::isButtonPressed(deluge::hid::button::LOAD)) {

		ActionResult result = potentiallyRandomizeDrumSamples();
		if (result == ActionResult::DEALT_WITH) {
			return result;
		}
	}

	// Edit pad action...
	if (x < kDisplayWidth) {
		// Perhaps the user wants to enter the SoundEditor via a shortcut. They can do this by holding an audition pad
		// too - but this gets deactivated if they've done any "euclidean" or per-NoteRow editing already by holding
		// down that audition pad, because if they've done that, they're probably not intending to deliberately go into
		// the SoundEditor, but might be trying to edit notes. Which they currently can't do...
		if (velocity && (!isUIModeActive(UI_MODE_AUDITIONING) || !note_edit::row_edited())) {
			// are we trying to enter the automation view velocity note editor
			// by pressing audition pad + velocity shortcut?
			if (isUIModeActive(UI_MODE_AUDITIONING) && deluge::gui::shell_host::velocity_shortcut_at(x, y)) {
				return commandEnterNoteVelocityEditor(x, y);
			}
			// otherwise let's check for another shortcut pad action
			else {
				ActionResult shortcutResult = deluge::gui::ui::menuShortcutPadAction(x, y, velocity);

				if (shortcutResult == ActionResult::NOT_DEALT_WITH) {
					goto doRegularEditPadActionProbably;
				}
				else {
					return shortcutResult;
				}
			}
		}

		// Regular edit-pad action
		else {
doRegularEditPadActionProbably:
			if (isUIModeWithinRange(editPadActionUIModes)) {
				editPadAction(velocity, y, x, currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
			}
		}
	}

	// If mute pad action
	else if (x == kDisplayWidth) {
		if (currentUIMode == UI_MODE_MIDI_LEARN) [[unlikely]] {
			return commandLearnMutePad(y, velocity);
		}
		else if (isUIModeActive(UI_MODE_HOLDING_SONG_BUTTON)) {
			return commandActivateSongMacro(y, velocity);
		}
		else if (getCurrentOutputType() == OutputType::KIT && selected_row_y() == y
		         && isUIModeActive(UI_MODE_AUDITIONING) && note_edit::auditioned_count() == 1) {
			if (velocity != 0) {
				if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
					enterUIMode(UI_MODE_DRAGGING_KIT_NOTEROW);
				}
				else {
					goto maybeRegularMutePress;
				}
			}
			else {
				if (isUIModeActive(UI_MODE_DRAGGING_KIT_NOTEROW)) {
					exitUIMode(UI_MODE_DRAGGING_KIT_NOTEROW);
				}
				else {
					goto maybeRegularMutePress;
				}
			}
		}
		else {
maybeRegularMutePress:
			if (isUIModeWithinRange(mutePadActionUIModes) && velocity) {
				mutePadPress(y);
			}
		}
	}

	// Audition pad action
	else {
possiblyAuditionPad:
		if (x == kDisplayWidth + 1) {

			// "Learning" to this audition pad:
			if (isUIModeActiveExclusively(UI_MODE_MIDI_LEARN)) [[unlikely]] {
				if (getCurrentUI() == this) {
					InstrumentClip* clip = getCurrentInstrumentClip();
					Output* output = clip->output;
					OutputType outputType = output->type;
					return commandLearnAuditionPad(clip, output, outputType, y, velocity);
				}
			}

			// Changing the scale:
			else if (isUIModeActiveExclusively(UI_MODE_SCALE_MODE_BUTTON_PRESSED)) [[unlikely]] {
				if (velocity && getCurrentOutputType() != OutputType::KIT) { // We probably couldn't have got this far
					                                                         // if it was a Kit, but let's just check
					toggleScaleModeOnButtonRelease = false;
					currentUIMode = UI_MODE_NONE;
					if (getCurrentInstrumentClip()->inScaleMode) {
						return commandChangeRootNote(y);
					}
					else {
						return commandEnterScaleModeWithRoot(y);
					}
				}
			}
			else if (currentUIMode == UI_MODE_HOLDING_SAVE_BUTTON && velocity) [[unlikely]] {
				InstrumentClip* clip = getCurrentInstrumentClip();
				Output* output = clip->output;
				OutputType outputType = output->type;
				return commandSaveKitRow(clip, output, outputType, y);
			}
			// We're quantizing: either adding a new note to the set being quantized, or removing.
			// In the first case we simply defer to auditionPadAction.
			else if (isUIModeActive(UI_MODE_QUANTIZE)) {
				if (velocity != 0) {
					return auditionPadAction(velocity, y, true);
				}
				else {
					return commandStopQuantize(y);
				}
			}

			// Actual basic audition pad press:
			else if (!velocity || isUIModeWithinRange(auditionPadActionUIModes)) {
				return auditionPadAction(velocity, y, Buttons::isShiftButtonPressed());
			}
		}
	}

	return ActionResult::DEALT_WITH;
}

bool InstrumentClipView::drumIsRandomizable(Drum* drum) {
	// we can only randomize a sound drum as only sound drum's have a sample
	if (drum == nullptr || drum->type != DrumType::SOUND) {
		return false;
	}
	SoundDrum* soundDrum = (SoundDrum*)drum;
	MultiRange* r = soundDrum->sourceResources[0].getRange(0);
	if (r == nullptr) {
		return false;
	}
	AudioFileHolder* afh = r->getAudioFileHolder();
	if (afh == nullptr) {
		return false;
	}
	if (afh->filePath.empty()) {
		return false;
	}
	return true;
}

deluge::gui::RandomizeRequest InstrumentClipView::randomize_request() {
	InstrumentClip* instrumentClip = getCurrentInstrumentClip();
	Kit* kit = (Kit*)instrumentClip->output;
	deluge::gui::RandomizeRequest request{};
	request.kit = kit;
	request.instrumentClip = instrumentClip;
	request.randomizeAll = Buttons::isButtonPressed(deluge::hid::button::AFFECT_ENTIRE);
	request.auditioning = isUIModeActive(UI_MODE_AUDITIONING);
	request.auditioned = note_edit::auditioned_rows();
	request.selectedDrum = kit->selected_drum();
	return request;
}

ActionResult InstrumentClipView::potentiallyRandomizeDrumSamples() {
	if (isUIModeActive(UI_MODE_HOLDING_LOAD_BUTTON)) {
		exitUIMode(UI_MODE_HOLDING_LOAD_BUTTON);
	}

	// Snapshot the row-selection criteria as the gesture is pressed: the walk spans ticks, and must never re-read these
	// live fields.
	const deluge::gui::RandomizeRequest request = randomize_request();
	InstrumentClip* instrumentClip = request.instrumentClip;

	// Card-free eligibility: is there at least one candidate row whose drum could be randomized at all? This decides
	// the gesture's ActionResult without touching the card. If nothing is eligible, behave exactly as before this
	// gesture existed: fall through to a regular edit pad press.
	bool anyEligible = false;
	if (request.randomizeAll) {
		int32_t nRows = std::ssize(instrumentClip->noteRows);
		for (int32_t i = 0; i < nRows && !anyEligible; i++) {
			NoteRow& thisNoteRow = instrumentClip->noteRows[i];
			if (!thisNoteRow.muted() && !thisNoteRow.hasNoNotes() && drumIsRandomizable(thisNoteRow.drum)) {
				anyEligible = true;
			}
		}
	}
	else if (request.auditioning) {
		for (int32_t i = 0; i < kDisplayHeight && !anyEligible; i++) {
			if (request.auditioned[i]) {
				NoteRow* thisNoteRow = instrumentClip->getNoteRowOnScreen(i, currentSong);
				if (thisNoteRow != nullptr && drumIsRandomizable(thisNoteRow->drum)) {
					anyEligible = true;
				}
			}
		}
	}
	else {
		anyEligible = drumIsRandomizable(request.selectedDrum);
	}

	if (!anyEligible) {
		// if no row was selected and shift was not pressed, we assume it was a regular edit pad press
		return ActionResult::NOT_DEALT_WITH;
	}

	// The gate, until the walk ends: a repeat LOAD+pad(15,2) is refused by padAction()'s own check of this mode, and
	// edit, mute and audition pad presses by their allowed-mode lists, which do not include it.
	currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
	deluge::gui::randomizeDrums.request(request);
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandEnterNoteVelocityEditor(int32_t x, int32_t y) {
	deluge::gui::shell_host::open_automation_note_velocity(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandLearnMutePad(int32_t y, int32_t velocity) {
	if (getCurrentOutputType() != OutputType::KIT) {
		return ActionResult::DEALT_WITH;
	}

	NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
	if (!noteRow || !noteRow->drum) {
		return ActionResult::DEALT_WITH;
	}

	view.noteRowMuteMidiLearnPadPressed(velocity, noteRow);

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandLearnAuditionPad(InstrumentClip* clip, Output* output, OutputType outputType,
                                                         int32_t y, int32_t velocity) {
	if (outputType == OutputType::KIT) {
		NoteRow* thisNoteRow = clip->getNoteRowOnScreen(y, currentSong);
		if (!thisNoteRow || !thisNoteRow->drum) {
			return ActionResult::DEALT_WITH;
		}
		view.drumMidiLearnPadPressed(velocity, thisNoteRow->drum, (Kit*)output);
	}
	else {
		view.instrumentMidiLearnPadPressed(velocity, (MelodicInstrument*)output);
	}
	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::commandSaveKitRow(InstrumentClip* clip, Output* output, OutputType outputType,
                                                   int32_t y) {
	(void)save_kit_row(y);
	return ActionResult::DEALT_WITH;
}

bool InstrumentClipView::save_kit_row(int32_t y) {
	Instrument* instrument = getCurrentInstrument();

	bool isKit = (instrument->type == OutputType::KIT);
	if (isKit) {
		// this is fine - since it's a kit we don't need the song, it's only used to check scale for
		// instrument clips
		NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(y, nullptr, nullptr); // On *current* clip!

		if (noteRow && noteRow->drum && noteRow->drum->type == DrumType::SOUND) {
			auto* drum = static_cast<SoundDrum*>(noteRow->drum);
			currentUIMode = UI_MODE_NONE;
			indicator_leds::setLedState(IndicatorLED::SAVE, false);
			return deluge::gui::ui::openKitRowSaveBrowser(*static_cast<SoundDrum*>(drum), noteRow->paramManager);
		}
	}

	return false;
}

ActionResult InstrumentClipView::commandActivateSongMacro(int32_t y, int32_t velocity) {
	// render that you're holding the macro
	if (velocity) {
		uiNeedsRendering(this, 0, 0xFFFFFFFF);
	}
	// activate macro on release
	else {
		view.activateMacro(y);
	}
	return ActionResult::DEALT_WITH;
}

uint8_t InstrumentClipView::getEditPadPressXDisplayOnScreen(uint8_t yDisplay) {
	for (uint8_t i = 0; i < note_edit::kSlots; i++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(i); press && press->y == yDisplay) {
			return press->x;
		}
	}

	return 0; // Presumably impossible case
}

void InstrumentClipView::editPadAction(bool state, uint8_t yDisplay, uint8_t xDisplay, uint32_t xZoom) {
	RootUI* rootUI = getRootUI();

	uint32_t squareStart = getPosFromSquare(xDisplay);

	InstrumentClip* clip = getCurrentInstrumentClip();
	Instrument* instrument = (Instrument*)clip->output;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// If button down
	if (state) {

		// Don't allow further new presses if already done nudging
		if (note_edit::count() != 0 && doneAnyNudgingSinceFirstEditPadPress) {
			return;
		}

		if (!isSquareDefined(xDisplay)) {
			return;
		}

		// Get existing NoteRow if there was one
		ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

		// In a scale-mode clip the pad may be showing an accidental (a note outside the scale, drawn on this row):
		// then the press goes to that hidden row.
		std::optional<int16_t> yNoteOverride;
		if (const AccidentalRows::Layout accidentalLayout; accidentalLayout.hiddenYNotes(yDisplay)) {
			bool routed = false;
			// A second press to the right of a held accidental is a note-length edit of that accidental
			if (note_edit::count_on_row(yDisplay) == 1 && note_edit::held_long_enough()) {
				for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
					const std::optional<note_edit::Press> held = note_edit::at(slot);
					if (held && held->y == yDisplay) {
						if (held->x < xDisplay) {
							// The length edit of the held press's own row, accidental or not: the hidden rows are not
							// probed, or the edit would go to one of them
							routed = true;
							if (held->accidental_pitch) {
								yNoteOverride = held->accidental_pitch;
								modelStackWithNoteRow = clip->getNoteRowForYNote(*yNoteOverride, modelStack);
							}
						}
						break;
					}
				}
			}
			if (!routed) {
				yNoteOverride = accidentalLayout.pressedHiddenYNote(yDisplay, xDisplay,
				                                                    modelStackWithNoteRow->getNoteRowAllowNull(),
				                                                    modelStackWithNoteRow->getLoopLength());
				if (yNoteOverride) {
					modelStackWithNoteRow = clip->getNoteRowForYNote(*yNoteOverride, modelStack);
				}
			}
		}

		// If no NoteRow yet...
		if (!modelStackWithNoteRow->getNoteRowAllowNull()) {

			// Just check we're not beyond Clip length
			if (squareStart >= clip->loopLength()) {
				return;
			}

			bool inNoteRowEditor = deluge::gui::ui::noteRowEditorOpen();

			// if you're in note row editor, don't create new note row's for kit's
			if (inNoteRowEditor && instrument->type == OutputType::KIT) {
				return;
			}

			// And create the new NoteRow
			modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, yDisplay);
			if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
				if (instrument->type == OutputType::KIT) {
					setSelectedDrum(nullptr);
				}
				return;
			}

			// If that just created a new NoteRow for a Kit, then we can't undo any further back than this
			if (instrument->type == OutputType::KIT) {
				actionLogger.deleteAllLogs();
			}
		}

		int32_t effectiveLength = modelStackWithNoteRow->getLoopLength();

		// Now that we've definitely got a NoteRow, check against NoteRow "effective" length here (though it'll very
		// possibly be the same as the Clip length we may have tested against above).
		if (squareStart >= effectiveLength) {
			return;
		}

		uint32_t squareWidth = getSquareWidth(xDisplay, effectiveLength);

		NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

		ParamManagerForTimeline* paramManager = nullptr;
		if (instrument->type == OutputType::SYNTH) {
			paramManager = &clip->paramManager;
		}
		else if (instrument->type == OutputType::KIT) {
			paramManager = &noteRow->paramManager;
		}

		// If this is a note-length-edit press...and you're not in the note editor
		if (!deluge::gui::ui::noteEditorOpen() && note_edit::count_on_row(yDisplay) == 1
		    && note_edit::held_long_enough() && clip->allowNoteTails(modelStackWithNoteRow)
		    && getEditPadPressXDisplayOnScreen(yDisplay) < xDisplay) {

			// Find that original press
			uint8_t i;
			std::optional<note_edit::Press> original;
			for (i = 0; i < note_edit::kSlots; i++) {
				original = note_edit::at(i);
				if (original && original->y == yDisplay) {
					break;
				}
			}

			// If we found it...
			if (i < note_edit::kSlots) {

				int32_t oldLength;
				int32_t noteStartPos;
				bool haveNote = false;

				// If multiple notes, pick the last one
				if (original->blurred) {
					int32_t noteI = noteRow->notes.firstAtOrAfter(squareStart + squareWidth) - 1;
					Note* note = noteRow->notes.tryGet(noteI);
					if (note) {
						oldLength = note->getLength();
						noteStartPos = note->pos;
						haveNote = true;
					}
				}

				else {
					oldLength = original->length;
					noteStartPos = original->pos;
					haveNote = true;
				}

				if (haveNote) {

					// First, figure out the lengh to take the note up to the start of the pressed square. Put it in
					// newLength
					int32_t newLength = squareStart - noteStartPos;
					if (newLength < 0) {
						newLength += effectiveLength; // Wrapped note
					}

					// If current square wasn't occupied at all to begin with, fill it up
					if (oldLength <= newLength) {
						newLength += squareWidth;
					}

					if (newLength == 0) {
						newLength = squareWidth; // Protection - otherwise we could end up with a 0-length note!
					}

					Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
					newLength = set_note_length(modelStackWithNoteRow, noteStartPos, oldLength, newLength, action);

					if (!original->blurred) {
						original->length = newLength;
					}
					original->delete_on_release = false;
					note_edit::update(i, *original);
					if (rootUI == this) {
						uiNeedsRendering(this, 1 << yDisplay, 0);
					}

					if (instrument->type == OutputType::KIT) {
						setSelectedDrum(noteRow->drum);
					}

					read_press_squares(*noteRow, effectiveLength, yDisplay);
				}
			}
		}

		// Or, if this is a regular create-or-select press...
		else {

			// If there is a free slot in the press buffer
			if (note_edit::count() < note_edit::kSlots) {

				ParamManagerForTimeline* paramManagerDummy;
				Sound* sound = getSoundForNoteRow(noteRow, &paramManagerDummy);

				uint32_t whichRowsToReRender = (1 << yDisplay);

				Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

				uint32_t desiredNoteLength = squareWidth;
				if (sound) {

					int32_t yNote;

					if (instrument->type == OutputType::KIT) {
						yNote = 60;
					}
					else {
						yNote = modelStackWithNoteRow->getNoteRow()->y();
					}

					// If a time-synced sample...
					uint32_t sampleLength = sound->hasAnyTimeStretchSyncing(paramManager, true, yNote);
					if (sampleLength) {
						uint32_t sampleLengthInTicks =
						    ((uint64_t)sampleLength << 32) / currentSong->project.transport.samples_per_timer_tick_big;

						// Previously I was having it always jump to a "square" number, but as James Meharry pointed
						// out, what if the Clip is deliberately a non-square length?
						desiredNoteLength = effectiveLength;
						while (!(desiredNoteLength & 1)) {
							desiredNoteLength >>= 1;
						}

						while (desiredNoteLength * 1.41 < sampleLengthInTicks) {
							desiredNoteLength <<= 1;
						}

						// If desired note length too long and no existing notes, extend the Clip (or if the NoteRow has
						// independent length, do that instead).
						if (noteRow->hasNoNotes() && !clip->wrapEditing && desiredNoteLength > effectiveLength) {
							squareStart = 0;
							if (noteRow->loopLengthIfIndependent()) {
								noteRow->setLoopLengthIfIndependent(desiredNoteLength);
							}
							else {
								deluge::edits::Context clipLenCtx{*currentSong, currentSong->project};
								deluge::edits::SetClipLength lengthEdit{deluge::edits::clipAddressFor(*clip),
								                                        (uint32_t)desiredNoteLength, action, clip};
								deluge::edits::apply(clipLenCtx, lengthEdit);

								// Clip length changing may visually change other rows too, so must re-render them all
								whichRowsToReRender = 0xFFFFFFFF;
							}
						}
					}

					// Or if general cut-mode samples - but only for kit Clips, not synth
					else if (instrument->type == OutputType::KIT) {
						bool anyLooping;
						sampleLength = sound->hasCutOrLoopModeSamples(paramManager, yNote, &anyLooping);
						if (sampleLength) {

							// If sample loops, we want to cut out before we get to the loop-point
							if (anyLooping) {
								desiredNoteLength = ((uint64_t)sampleLength << 32)
								                    / currentSong->project.transport.samples_per_timer_tick_big;
							}

							// Or if sample doesn't loop, we want to extend just past the end point
							else {
								desiredNoteLength =
								    (int32_t)((sampleLength - 2) / currentSong->getTimePerTimerTickFloat()) + 1;
							}
						}
					}

					desiredNoteLength = std::max(desiredNoteLength, squareWidth);
				}

				uint32_t maxNoteLengthHere = clip->getWrapEditLevel();
				desiredNoteLength = std::min(desiredNoteLength, maxNoteLengthHere);

				const SquarePlacement placed =
				    place_square(modelStackWithNoteRow, squareStart, squareWidth, desiredNoteLength, action,
				                 isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON));
				const uint8_t squareType = placed.type;
				Note* firstNote = placed.first;
				Note* lastNote = placed.last;

				// If error (no ram left), get out
				if (!squareType) {
					display->displayError(Error::INSUFFICIENT_RAM);
					return;
				}

				// Otherwise, we've selected a note
				else {

					// If this is the first press, start the hold's nudging afresh
					if (note_edit::count() == 0) {
						doneAnyNudgingSinceFirstEditPadPress = false;
						offsettingNudgeNumberDisplay = false;
					}

					const bool blurred = squareType == SQUARE_BLURRED;
					const note_edit::Press press{
					    .x = xDisplay,
					    .y = yDisplay,
					    .row = deluge::bridge::address_of(*clip, *noteRow).value_or(project::NoteRowAddress{}),
					    .accidental_pitch = yNoteOverride,
					    .blurred = blurred,
					    .pos = blurred ? squareStart : static_cast<uint32_t>(lastNote->pos),
					    .length = blurred ? squareWidth : static_cast<uint32_t>(lastNote->getLength()),
					    .first_note = blurred ? std::optional{static_cast<uint32_t>(firstNote->pos)} : std::nullopt,
					    .velocity = static_cast<uint8_t>(firstNote->getVelocity()),
					    .probability = static_cast<uint8_t>(firstNote->getProbability()),
					    .iterance = firstNote->getIterance(),
					    .fill = static_cast<project::FillMode>(firstNote->getFill()),
					    .delete_on_release =
					        blurred || squareType == SQUARE_NOTE_HEAD || squareType == SQUARE_NOTE_TAIL_UNMODIFIED,
					    .delete_on_scroll = true,
					    .pressed_ms = note_edit::now_ms(),
					};
					(void)begin_edit_pad_press(press);
					enterUIMode(UI_MODE_NOTES_PRESSED);

					// Edit mod knob values for this Note's region
					int32_t distanceToNextNote = clip->getDistanceToNextNote(lastNote, modelStackWithNoteRow);

					if (instrument->type == OutputType::KIT) {
						setSelectedDrum(noteRow->drum);
					}

					// Can only set the mod region after setting the selected drum! Otherwise the params' currentValues
					// don't end up right
					view.setModRegion(
					    firstNote->pos,
					    std::max((uint32_t)distanceToNextNote + lastNote->pos - firstNote->pos, squareWidth),
					    deluge::bridge::address_of(*clip, *noteRow));

					// Now that we're holding a note down, get set up for if the user wants to edit its MPE values.
					for (int32_t t = 0; t < MPE_RECORD_LENGTH_FOR_NOTE_EDITING; t++) {
						mpeValuesAtHighestPressure[t][0] = 0;
						mpeValuesAtHighestPressure[t][1] = 0;
						mpeValuesAtHighestPressure[t][2] = -1; // -1 means not valid yet
					}
					mpeMostRecentPressure = 0;
					mpeRecordLastUpdateTime = AudioEngine::audioSampleTimer;

					reassessAuditionStatus(yDisplay);

					read_press_squares(*noteRow, effectiveLength, yDisplay);
				}

				// Might need to re-render row, if it was changed
				if (rootUI == this && (squareType == SQUARE_NEW_NOTE || squareType == SQUARE_NOTE_TAIL_MODIFIED)) {
					uiNeedsRendering(this, whichRowsToReRender, 0);
				}
			}
			// With every slot held the press is refused, but it is still the latest press
			else {
				(void)note_edit::press({.x = xDisplay, .y = yDisplay, .pressed_ms = note_edit::now_ms()});
			}
		}
	}

	// Or if pad press ended...
	else {

		// Find the corresponding press, if there is one
		uint8_t i;
		for (i = 0; i < note_edit::kSlots; i++) {
			if (const std::optional<note_edit::Press> held = note_edit::at(i);
			    held && held->y == yDisplay && held->x == xDisplay) {
				break;
			}
		}

		// If we found it...
		if (i < note_edit::kSlots) {

			display->cancelPopup(); // Crude way of getting rid of the probability-editing permanent popup

			// Must mark it as inactive first, otherwise, the note-deletion code may do so and then we'd do it again
			// here
			const note_edit::Press released = *end_edit_pad_press(i);
			uint8_t velocity = released.velocity;

			// if you're holding multiple notes across multiple rows, we don't want to delete any of them
			// because you might be trying to, for example, edit the probability of multiple notes
			// or just view their values in the note row editor
			// removing the chance of any of the notes being deleted ensures no accidents
			bool shouldDeleteOnDepress = note_edit::count_on_row(yDisplay) == note_edit::count();

			// If we're meant to be deleting it on depress...
			if (shouldDeleteOnDepress && released.delete_on_release
			    && note_edit::now_ms() - note_edit::last_press_ms().value_or(0) < kEditPadTapMs) {

				ModelStackWithNoteRow* modelStackWithNoteRow = AccidentalRows::noteRowForPress(released, modelStack);
				clear_square(modelStackWithNoteRow, static_cast<int32_t>(squareStart),
				             getSquareWidth(xDisplay, modelStackWithNoteRow->getLoopLength()));

				if (rootUI == this) {
					uiNeedsRendering(this, 1 << yDisplay, 0);
				}
			}

			// Or if not deleting...
			else {
				if (rootUI == this) {
					instrument->setDefaultVelocity(velocity);
				}
			}

			// Close last note nudge action, if there was one - so each such action is for one consistent set of notes
			actionLogger.closeAction(ActionType::NOTE_NUDGE);

			// If *all* presses are now ended
			checkIfAllEditPadPressesEnded();

			reassessAuditionStatus(yDisplay);
		}
	}
}

InstrumentClipView::SquarePlacement InstrumentClipView::place_square(ModelStackWithNoteRow* model_stack,
                                                                     int32_t square_start, int32_t square_width,
                                                                     int32_t length, Action* action,
                                                                     bool extend_previous) {
	auto* clip = static_cast<InstrumentClip*>(model_stack->getTimelineCounter());
	NoteRow* note_row = model_stack->getNoteRow();
	SquarePlacement placed{};
	placed.type = note_row->getSquareType(
	    square_start, square_width, &placed.first, &placed.last, model_stack, clip->allowNoteTails(model_stack), length,
	    action, playbackHandler.isEitherClockActive() && currentSong->isClipActive(clip), extend_previous);

	// A new note while cross-screen editing makes the other screens' corresponding notes too
	if (placed.type == SQUARE_NEW_NOTE && clip->wrapEditing) {
		Error error = note_row->addCorrespondingNotes(square_start, length, placed.first->getVelocity(), model_stack,
		                                              clip->allowNoteTails(model_stack), action);
		if (error != Error::NONE) {
			display->displayError(Error::INSUFFICIENT_RAM);
		}
		// addCorrespondingNotes() rebuilds the note array and can free the old one, so the new note at square_start
		// must be found again in the new array
		placed.first = placed.last = note_row->notes.tryGet(note_row->notes.firstAtOrAfter(square_start));
	}
	return placed;
}

int32_t InstrumentClipView::set_note_length(ModelStackWithNoteRow* model_stack, int32_t note_start_pos,
                                            int32_t old_length, int32_t new_length, Action* action) {
	auto* clip = static_cast<InstrumentClip*>(model_stack->getTimelineCounter());
	NoteRow* note_row = model_stack->getNoteRow();
	int32_t area_start = 0;
	int32_t area_width = 0;
	const bool extend_at_start = (new_length > old_length);

	if (extend_at_start) { // Increasing length
		// Make sure it doesn't eat into the next note
		int32_t max_length = note_row->getDistanceToNextNote(note_start_pos, model_stack);
		new_length = std::min(new_length, max_length);

		area_start = note_start_pos;
		area_width = new_length;
	}
	else { // Decreasing length
		area_start = note_start_pos + new_length;
		area_width = old_length - new_length;
	}

	note_row->clearArea(area_start, area_width, model_stack, action, clip->getWrapEditLevel(), extend_at_start);
	return new_length;
}

void InstrumentClipView::clear_square(ModelStackWithNoteRow* model_stack, int32_t square_start, int32_t square_width) {
	auto* clip = static_cast<InstrumentClip*>(model_stack->getTimelineCounter());
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
	NoteRow* note_row = model_stack->getNoteRow();
	const int32_t wrap_edit_level = clip->getWrapEditLevel();
	note_row->clearArea(square_start, square_width, model_stack, action, wrap_edit_level);
	note_row->clearMPEUpUntilNextNote(model_stack, square_start, wrap_edit_level, true);
}

Sound* InstrumentClipView::getSoundForNoteRow(NoteRow* noteRow, ParamManagerForTimeline** getParamManager) {
	if (getCurrentOutputType() == OutputType::SYNTH) {
		*getParamManager = &getCurrentClip()->paramManager;
		return (SoundInstrument*)getCurrentOutput();
	}
	else if (getCurrentOutputType() == OutputType::KIT && noteRow && noteRow->drum
	         && noteRow->drum->type == DrumType::SOUND) {
		if (!noteRow) {
			return nullptr;
		}
		*getParamManager = &noteRow->paramManager;
		return (SoundDrum*)noteRow->drum;
	}
	else {
		*getParamManager = nullptr;
		return nullptr;
	}
}

std::optional<uint8_t> InstrumentClipView::begin_edit_pad_press(const note_edit::Press& press) {
	const std::optional<uint8_t> slot = note_edit::press(press);
	if (slot.has_value()) {
		clear_press_caches(*slot);
	}
	return slot;
}

std::optional<note_edit::Press> InstrumentClipView::end_edit_pad_press(uint8_t slot) {
	std::optional<note_edit::Press> released = note_edit::release(slot);
	if (released.has_value()) {
		clear_press_caches(slot);
	}
	return released;
}

void InstrumentClipView::clear_press_caches(uint8_t slot) {
	press_squares_[slot] = {};
	MpeCapture& capture = mpe_capture_[slot];
	for (StolenParamNodes& stolen : capture.stolen) {
		if (stolen.num) {
			delugeDealloc(stolen.nodes);
		}
		stolen = {};
	}
	capture.cached = false;
}

void InstrumentClipView::read_press_squares(NoteRow& noteRow, int32_t effectiveLength, uint8_t yDisplay) {
	std::array<SquareInfo, kDisplayWidth> row{};
	noteRow.getRowSquareInfo(effectiveLength, row.data());
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(slot);
		    press && press->y == yDisplay && press->x < kDisplayWidth) {
			press_squares_[slot] = row[press->x];
		}
	}
}

void InstrumentClipView::endAllEditPadPresses() {
	for (uint8_t i = 0; i < note_edit::kSlots; i++) {
		if (const std::optional<note_edit::Press> released = end_edit_pad_press(i)) {
			checkIfAllEditPadPressesEnded(false);
			// don't reassess audition status if clock is active
			if (!playbackHandler.isEitherClockActive()) {
				reassessAuditionStatus(released->y);
			}
		}
	}
}

void InstrumentClipView::checkIfAllEditPadPressesEnded(bool mayRenderSidebar) {
	if (note_edit::count() == 0) {
		view.setModRegion();
		exitUIMode(UI_MODE_NOTES_PRESSED);
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		quantizeAmount = 0;
	}
}

// adjust a note's velocity when pressing and holding a pad with a note in it and turning the horizontal encoder <>
// this function is also called from the automation velocity editing view
void InstrumentClipView::adjustVelocity(std::span<const project::NoteSpan> notes, int32_t velocityChange,
                                        bool display_value) {
	// adjust velocity of note's pressed or remembered (if you're in note editor menu)
	NoteEditTargets targets = note_edit_targets(notes);
	auto& edit_targets = targets.presses;
	int32_t velocityValue = 0;

	// The velocity changes when a popup already shows it, or when the surface taking the turn shows it as it changes;
	// otherwise the first turn only shows it. No action is needed for a turn that changes nothing.
	const bool changes_velocity = display->hasPopup() || velocity_shown_live();

	Action* action;
	if (changes_velocity) {
		action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		if (!action) {
			return; // Necessary why?
		}
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	for (uint8_t i = 0; i < edit_targets.size(); i++) {
		if (edit_targets[i].has_value()) {
			edit_targets[i]->delete_on_release = false;

			ModelStackWithNoteRow* modelStackWithNoteRow = get_note_edit_row(modelStack, targets, i);
			NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

			// Multiple notes in square
			if (edit_targets[i]->blurred) {

				uint32_t velocitySumThisSquare = 0;
				uint32_t numNotesThisSquare = 0;

				int32_t noteI = noteRow->notes.firstAtOrAfter(edit_targets[i]->pos);
				Note* note = noteRow->notes.tryGet(noteI);
				while (note && note->pos - edit_targets[i]->pos < edit_targets[i]->length) {
					// Sean: check for pop-up so that you don't change encoder turn (cause you may just want to see the
					// value) in automation view we change it right away because you see the value on the display when
					// pressing pad
					if (changes_velocity) {
						noteRow->changeNotesAcrossAllScreens(note->pos, modelStackWithNoteRow, action,
						                                     CORRESPONDING_NOTES_ADJUST_VELOCITY, velocityChange);
					}

					updateVelocityValue(velocityValue, note->getVelocity());

					numNotesThisSquare++;
					velocitySumThisSquare += note->getVelocity();

					noteI++;
					note = noteRow->notes.tryGet(noteI);
				}

				// Sean: We're adjusting the press's velocity here because this is the velocity that is used to audition
				// the pad press note so you can hear the velocity changes as you're holding the note down
				if (numNotesThisSquare != 0) {
					edit_targets[i]->velocity = note_edit::mean_velocity(velocitySumThisSquare, numNotesThisSquare);
				}
			}

			// Only one note in square
			else {
				if (changes_velocity) {
					// Sean: We're adjusting the press's velocity here because this is the velocity that is used to
					// audition the pad press note so you can hear the velocity changes as you're holding the note down
					edit_targets[i]->velocity =
					    std::clamp<int32_t>((int32_t)edit_targets[i]->velocity + velocityChange, 1, 127);
					noteRow->changeNotesAcrossAllScreens(edit_targets[i]->pos, modelStackWithNoteRow, action,
					                                     CORRESPONDING_NOTES_ADJUST_VELOCITY, velocityChange);
				}

				updateVelocityValue(velocityValue, edit_targets[i]->velocity);
			}

			// a press's square is read only while it is held
			if (const std::optional<uint8_t> slot = targets.slots[i]) {
				press_squares_[*slot].averageVelocity = edit_targets[i]->velocity;
			}
			uiNeedsRendering(this, 0xFFFFFFFF, 0);
		}
	}
	store_note_edit_targets(targets);

	// the only time this is false is if you're calling this function from the note editor
	// so we don't want to refresh menu twice
	if (display_value) {
		bool velocity_menu_displayed = false; // default is to show velocity change as a popup

		// check if we're currently in the sound editor
		if (deluge::gui::ui::noteModeVelocityShown()) {
			// See `gui/ui/shell_note_mode.h`
			velocity_menu_displayed = true;
			deluge::gui::ui::noteModeReadValueAgain();
		}

		// if velocity menu is not displayed, then you're on 7seg or in oled vertical menu
		// so display popup
		if (!velocity_menu_displayed) {
			displayVelocity(velocityValue, velocityChange);
		}
	}

	// update instrument default velocity value
	if (velocityValue != 255) {
		getCurrentInstrument()->setDefaultVelocity(velocityValue);
	}

	reassessAllAuditionStatus();
}

// determines whether or not you're trying to adjust the velocities of multiple notes
// with different starting velocities (prior to adjustment)
// used to determine whether to display the updated velocity value or a generalized
// "velocity increased / decreased" message
void InstrumentClipView::updateVelocityValue(int32_t& velocityValue, int32_t newVelocity) {
	// Compares velocityValue to newVelocity
	// Sets velocityValue to newVelocity if velocityValue is 0.
	// Keeps velocityValue the same if they're equal
	// Sets velocityValue to 255 if they're different
	// -> which means there's multiple notes with different velocities in a square
	if (velocityValue == 0) {
		velocityValue = newVelocity;
	}
	else {
		if (velocityValue != newVelocity) {
			velocityValue = 255; // Means "multiple"
		}
	}
}

// display updated velocity value for note(s) edited or generalized "velocity increased / decreased" message
void InstrumentClipView::displayVelocity(int32_t velocityValue, int32_t velocityChange) {
	if (velocityValue) {
		char buffer[22];
		char const* displayString;
		if (velocityValue == 255) {
			// this happens when you're holding two or more notes that have two different velocities, so it can't show
			// the current velocity value (so it just says note velocities have increased or decreased)
			if (velocityChange >= 0) {
				displayString = deluge::l10n::get(deluge::l10n::String::STRING_FOR_VELOCITY_INCREASED);
			}
			else {
				displayString = deluge::l10n::get(deluge::l10n::String::STRING_FOR_VELOCITY_DECREASED);
			}

			popupVelocity(displayString);

			// Rohan: Don't bother trying to think of some smart way to update lastVelocityInteractedWith. It'll get
			// updated when user releases last press.
		}
		else {
			// if we're not in automation view, show popup
			// automation view is currently only used in this context with velocity view
			// which takes care of drawing velocity changes on the display
			if (!automation_current()) {
				strcpy(buffer, "Velocity: ");
				intToString(velocityValue, buffer + strlen(buffer));

				displayString = buffer;

				popupVelocity(displayString);
			}
		}
	}
}

// display velocity popup
void InstrumentClipView::popupVelocity(char const* displayString) {
	display->popupText(displayString);
}

void InstrumentClipView::change_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change) {
	switch (change.param) {
	case project::NoteParam::VELOCITY:
		adjustVelocity(notes, change.offset);
		break;
	case project::NoteParam::PROBABILITY:
		adjustNoteParameterValue(notes, change.offset, -1, CORRESPONDING_NOTES_SET_PROBABILITY, 1,
		                         deluge::project::kProbabilityValueCount);
		break;
	case project::NoteParam::ITERANCE:
		if (change.iterance.has_value()) {
			adjustNoteParameterValue(notes, 0, change.iterance->packed(), CORRESPONDING_NOTES_SET_ITERANCE, 0,
			                         deluge::project::kIterancePresetCount + 1);
		}
		else {
			adjustNoteParameterValue(notes, change.offset, -1, CORRESPONDING_NOTES_SET_ITERANCE, 0,
			                         deluge::project::kIterancePresetCount + 1, change.through_custom);
		}
		break;
	case project::NoteParam::FILL:
		adjustNoteParameterValue(notes, change.offset, -1, CORRESPONDING_NOTES_SET_FILL,
		                         std::to_underlying(deluge::project::FillMode::OFF), deluge::project::kFillModeCount);
		break;
	}
}

// used with the note probability, iterance and fill note editing menu
// when adjusting multiple notes, the value displayed is the value of the left most note
Note* InstrumentClipView::getLeftMostNotePressed() {
	// if we're not currently pressing notes and we're in note editor, get remembered note instead
	const uint8_t held = note_edit::count();
	if (held == 0 && deluge::gui::ui::noteEditorOpen()) {
		return get_remembered_note();
	}
	Note* leftMostNote = nullptr;
	// are we pressing any notes
	if (held != 0) {
		int32_t leftMostPos = 2147483647;
		for (uint8_t i = 0; i < note_edit::kSlots; i++) {
			if (const std::optional<note_edit::Press> press = note_edit::at(i)) {
				NoteRow* row = AccidentalRows::noteRowForPress(*press);
				if (row) {
					int32_t index = row->notes.firstAtOrAfter(press->pos);
					Note* firstNote = row->notes.tryGet(index);
					if (firstNote && firstNote->pos < leftMostPos) {
						leftMostPos = firstNote->pos;
						leftMostNote = firstNote;
					}
				}
				// if there's no more pad presses, we're done
				if (held == 1) {
					break;
				}
			}
		}
	}
	return leftMostNote;
}

// adjusts note probability, iterance, fill for notes
//  - either via offset, providing values -1 or 1 (provide 0 if you don't want to use this parameter)
//  - or via finalValue, providing value 0 or up (provide -1 if you don't want to use this parameter)
void InstrumentClipView::adjustNoteParameterValue(std::span<const project::NoteSpan> notes, int32_t withOffset,
                                                  int32_t withFinalValue, int32_t changeType, int32_t parameterMinValue,
                                                  int32_t parameterMaxValue,
                                                  bool allowTogglingBetweenPresetsAndCustom) {
	// the pressed or remembered notes the edit acts on
	NoteEditTargets targets = note_edit_targets(notes);
	auto& edit_targets = targets.presses;
	int32_t num_edit_targets = 0;
	// count the number of active presses (either physical or remembered)
	for (const auto& target : edit_targets) {
		num_edit_targets += target.has_value();
	}
	// if we don't have any active targets, then return early
	if (!num_edit_targets) {
		return;
	}
	// the edits below change the targets in place: put them back however this returns
	auto store_targets = util::finally([&] { store_note_edit_targets(targets); });
	// ensure offset is valid (offset acceleration not permitted here)
	if (withOffset < 0) {
		withOffset = -1;
	}
	else if (withOffset > 0) {
		withOffset = 1;
	}
	int32_t parameterValue = -1;

	bool prevBase = false; // only used by probability parameter for latching states

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	bool inNoteEditor = menu_note_editor_owns();

	bool hasPopup = display->hasPopupOfType(PopupType::PROBABILITY) || display->hasPopupOfType(PopupType::ITERANCE)
	                || display->hasPopupOfType(PopupType::FILL);

	// If just one press...
	if (num_edit_targets == 1) {
		// Find it
		for (uint8_t i = 0; i < edit_targets.size(); i++) {
			if (edit_targets[i].has_value()) {
				edit_targets[i]->delete_on_release = false;

				if (edit_targets[i]->blurred) {
					goto multiplePresses;
				}

				int32_t originalParameter = 0;
				bool parameterHasBeenEdited = false;

				if (withOffset != 0) {
					if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
						originalParameter = edit_targets[i]->probability;
						parameterValue = originalParameter & 127; // probability param is 8 bits
						prevBase = (originalParameter & 128);
					}
					else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						originalParameter = edit_targets[i]->iterance.packed();
						parameterValue = originalParameter; // iterance param is 16 bits
						// transform into preset index temporarily, to inc/dec offset
						parameterValue = deluge::project::Iterance::from_packed(parameterValue).preset_index();
					}
					else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
						originalParameter = std::to_underlying(edit_targets[i]->fill);
						parameterValue = originalParameter & 127; // fill param is 8 bits
					}
				}
				else if (withFinalValue >= 0) {
					if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
						originalParameter = edit_targets[i]->probability;
					}
					else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						originalParameter = edit_targets[i]->iterance.packed();
					}
					else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
						originalParameter = std::to_underlying(edit_targets[i]->fill);
					}
					parameterValue = withFinalValue;
					parameterHasBeenEdited = originalParameter != withFinalValue;
				}

				// If editing, continue edit
				if (hasPopup || inNoteEditor) {
					Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
					if (!action) {
						return;
					}

					// Covers probabily, iterance, and fill (set based on offset)
					if (withOffset != 0) {
						// Incrementing
						if (withOffset == 1) {
							if (parameterValue < parameterMaxValue) {
								if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
									if (prevBase) {
										parameterValue++;
										prevBase = false;
										parameterHasBeenEdited = true;
									}
									else {
										// For percentage-probabilities we set prevBase if there are
										// previous notes with the same probability
										if (parameterValue < parameterMaxValue
										    && getCurrentInstrumentClip()->doesProbabilityExist(
										        edit_targets[i]->pos, parameterValue,
										        parameterMaxValue - parameterValue)) {
											prevBase = true;
											parameterHasBeenEdited = true;
										}
										else {
											parameterValue++;
											parameterHasBeenEdited = true;
										}
									}
								}
								else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
									bool isLastPreset = parameterValue == deluge::project::kIterancePresetCount;
									if (!isLastPreset || allowTogglingBetweenPresetsAndCustom) {
										parameterValue++;
										parameterHasBeenEdited = true;
									}
								}
								else {
									parameterValue++;
									parameterHasBeenEdited = true;
								}
							}
							// Wrap around for FILL when at max value
							else if (parameterValue == parameterMaxValue && changeType == CORRESPONDING_NOTES_SET_FILL
							         && !inNoteEditor) {
								parameterValue = parameterMinValue;
								parameterHasBeenEdited = true;
							}
						}
						// Decrementing
						else {
							if (parameterValue > parameterMinValue || prevBase) {
								if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
									if (prevBase) {
										prevBase = false;
										parameterHasBeenEdited = true;
									}
									else {
										parameterValue--;
										// From any other percentage-probability we set prevBase if there are
										// previous notes with the same probability
										prevBase = (parameterValue < parameterMaxValue
										            && getCurrentInstrumentClip()->doesProbabilityExist(
										                edit_targets[i]->pos, parameterValue,
										                parameterMaxValue - parameterValue));
										parameterHasBeenEdited = true;
									}
								}
								else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
									bool isCustom = parameterValue == deluge::project::kCustomIterancePreset;
									if (!isCustom || allowTogglingBetweenPresetsAndCustom) {
										parameterValue--;
										parameterHasBeenEdited = true;
									}
								}
								else {
									parameterValue--;
									parameterHasBeenEdited = true;
								}
							}
						}

						if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
							if (prevBase) {
								parameterValue |= 128;
							}
							edit_targets[i]->probability = parameterValue;
						}
						else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							// transform back from preset to real value (only if not CUSTOM)
							if (parameterHasBeenEdited) {
								parameterValue = deluge::project::Iterance::from_preset_index(parameterValue).packed();
							}
							else {
								// Respect the original iterance (could be a Custom one)
								parameterValue = originalParameter;
							}
							edit_targets[i]->iterance = deluge::project::Iterance::from_packed(parameterValue);
						}
						else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
							edit_targets[i]->fill = static_cast<project::FillMode>(parameterValue);
						}
					}
					// Covers probability, iterance, and fill (set based on final value)
					else if (withFinalValue >= 0) {
						if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
							if (prevBase) {
								parameterValue |= 128;
							}
							edit_targets[i]->probability = parameterValue;
						}
						else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							edit_targets[i]->iterance = deluge::project::Iterance::from_packed(parameterValue);
						}
						else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
							edit_targets[i]->fill = static_cast<project::FillMode>(parameterValue);
						}
					}

					ModelStackWithNoteRow* modelStackWithNoteRow = get_note_edit_row(modelStack, targets, i);
					NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

					noteRow->changeNotesAcrossAllScreens(edit_targets[i]->pos, modelStackWithNoteRow, action,
					                                     changeType, parameterValue);

					// if we're in the note editor, refresh grid to show edited note(s)
					if (deluge::gui::ui::noteEditorOpen()) {
						// we may have edited multiple notes across multiple rows, so refresh the whole grid
						uiNeedsRendering(this, 0xFFFFFFFF, 0);
					}
				}
				else {
					// In the case the operation didn't change anything, we need to transform Iterance back from preset
					// to real value anyway, for the Popup code at the end of this method
					if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						parameterValue = deluge::project::Iterance::from_preset_index(parameterValue).packed();
					}
				}
				break;
			}
		}
	}

	// Or if multiple presses...
	else {
multiplePresses:

		int32_t leftMostPos = 2147483647;
		int32_t leftMostIndex = -1;
		// Find the leftmost one. There may be more than one...
		for (uint8_t i = 0; i < edit_targets.size(); i++) {
			if (edit_targets[i].has_value()) {
				edit_targets[i]->delete_on_release = false;

				// "blurred square" with multiple notes
				if (edit_targets[i]->blurred) {
					NoteRow* noteRow = get_note_edit_row(modelStack, targets, i)->getNoteRow();
					int32_t noteI = noteRow->notes.firstAtOrAfter(edit_targets[i]->pos);
					Note* note = noteRow->notes.tryGet(noteI);
					if (note) {
						// re-get parameters as they might not have been grabbed properly initially
						if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
							edit_targets[i]->probability = note->getProbability();
						}
						else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							edit_targets[i]->iterance = note->getIterance();
						}
						else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
							edit_targets[i]->fill = static_cast<project::FillMode>(note->getFill());
						}

						if (note->pos < leftMostPos) {
							leftMostPos = note->pos;
							leftMostIndex = i;
						}
					}
				}

				// Or, just 1 note in square
				else {

					if (edit_targets[i]->pos < leftMostPos) {
						leftMostPos = edit_targets[i]->pos;
						leftMostIndex = i;
					}
				}
			}
		}

		// A blurred square whose notes can't be found sets no index; with no leftmost note there's nothing to base the
		// edit on
		if (leftMostIndex < 0) {
			return;
		}

		int32_t originalParameter = 0;
		bool parameterHasBeenEdited = false;

		// decide the parameter value, based on the existing parameter value of the leftmost note
		if (withOffset != 0) {
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				originalParameter = edit_targets[leftMostIndex]->probability;
				parameterValue = originalParameter & 127; // probability param is 8 bits
				prevBase = (originalParameter & 128);
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				originalParameter = edit_targets[leftMostIndex]->iterance.packed();
				parameterValue = originalParameter; // iterance param is 16 bits
				// transform into preset index temporarily, to inc/dec offset
				parameterValue = deluge::project::Iterance::from_packed(parameterValue).preset_index();
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				originalParameter = std::to_underlying(edit_targets[leftMostIndex]->fill);
				parameterValue = originalParameter & 127; // fill param is 8 bits
			}
		}
		else if (withFinalValue >= 0) {
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				originalParameter = edit_targets[leftMostIndex]->probability;
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				originalParameter = edit_targets[leftMostIndex]->iterance.packed();
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				originalParameter = std::to_underlying(edit_targets[leftMostIndex]->fill);
			}
			parameterValue = withFinalValue;
			parameterHasBeenEdited = originalParameter != withFinalValue;
		}

		// If editing, continue edit
		if (hasPopup || inNoteEditor) {
			Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
			if (!action) {
				return;
			}

			// Covers probabily, iterance, and fill (set based on offset)
			if (withOffset != 0) {
				// Incrementing
				if (withOffset == 1) {
					// increment parameter value
					if (parameterValue < parameterMaxValue) {
						if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							bool isLastPreset = parameterValue == deluge::project::kIterancePresetCount;
							if (!isLastPreset || allowTogglingBetweenPresetsAndCustom) {
								parameterValue++;
								parameterHasBeenEdited = true;
							}
						}
						else {
							parameterValue++;
							parameterHasBeenEdited = true;
							if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
								// As we are treating multiple notes, we need to reset prevBase and remove the
								// "latching" state for leftMostNote
								prevBase = false;
							}
						}
					}
					// Wrap around for FILL when at max value
					else if (parameterValue == parameterMaxValue && changeType == CORRESPONDING_NOTES_SET_FILL
					         && !inNoteEditor) {
						parameterValue = parameterMinValue;
						parameterHasBeenEdited = true;
					}
				}
				// Decrementing
				else {
					// decrement parameter value
					if (parameterValue > parameterMinValue) {
						if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
							bool isCustom = parameterValue == deluge::project::kCustomIterancePreset;
							if (!isCustom || allowTogglingBetweenPresetsAndCustom) {
								parameterValue--;
								parameterHasBeenEdited = true;
							}
						}
						else {
							parameterValue--;
							parameterHasBeenEdited = true;
							if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
								// As we are treating multiple notes, we need to reset prevBase and remove the
								// "latching" state for leftMostNote
								prevBase = false;
							}
						}
					}
				}
			}

			int32_t parameterValueForMultipleNotes = parameterValue;
			if (withOffset != 0) {
				if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
					if (prevBase) {
						parameterValueForMultipleNotes |= 128;
					}
				}
				else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
					// transform back from preset to real value (only if not CUSTOM)
					if (parameterHasBeenEdited) {
						parameterValue = deluge::project::Iterance::from_preset_index(parameterValue).packed();
					}
					else {
						// Respect the original iterance (could be a Custom one)
						parameterValue = originalParameter;
					}
					parameterValueForMultipleNotes = parameterValue;
				}
			}

			// Set the parameter value of the other presses, and update all parameter values with the actual notes
			for (uint8_t i = 0; i < edit_targets.size(); i++) {
				if (edit_targets[i].has_value()) {
					if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
						edit_targets[i]->probability = parameterValueForMultipleNotes;
					}
					else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						edit_targets[i]->iterance =
						    deluge::project::Iterance::from_packed(parameterValueForMultipleNotes);
					}
					else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
						edit_targets[i]->fill = static_cast<project::FillMode>(parameterValueForMultipleNotes);
					}

					ModelStackWithNoteRow* modelStackWithNoteRow = get_note_edit_row(modelStack, targets, i);
					NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

					// "blurred square" with multiple notes
					if (edit_targets[i]->blurred) {

						int32_t noteI = noteRow->notes.firstAtOrAfter(edit_targets[i]->pos);
						Note* note = noteRow->notes.tryGet(noteI);
						while (note && note->pos - edit_targets[i]->pos < edit_targets[i]->length) {
							int32_t changeValue = parameterValueForMultipleNotes;
							if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
								// And if not one of the leftmost notes, make it a prev-base one - if we're doing actual
								// percentage probabilities
								if (parameterValue < parameterMaxValue && note->pos != leftMostPos) {
									edit_targets[i]->probability |= 128;
									changeValue = edit_targets[i]->probability;
								}
							}
							noteRow->changeNotesAcrossAllScreens(note->pos, modelStackWithNoteRow, action, changeType,
							                                     changeValue);

							noteI++;
							note = noteRow->notes.tryGet(noteI);
						}
					}
					// Or, just 1 note in square
					else {
						int32_t changeValue = parameterValueForMultipleNotes;
						if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
							// And if not one of the leftmost notes, make it a prev-base one - if we're doing actual
							// percentage probabilities
							if (parameterValue < parameterMaxValue && edit_targets[i]->pos != leftMostPos) {
								edit_targets[i]->probability |= 128;
								changeValue = edit_targets[i]->probability;
							}
						}
						noteRow->changeNotesAcrossAllScreens(edit_targets[i]->pos, modelStackWithNoteRow, action,
						                                     changeType, changeValue);
					}
				}
			}
		}
		else {
			// In the case the operation didn't change anything, we need to transform Iterance back from preset to real
			// value anyway, for the Popup code at the end of this method
			if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				parameterValue = deluge::project::Iterance::from_preset_index(parameterValue).packed();
			}
		}
	}

	if (!inNoteEditor && parameterValue != -1) {
		if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
			displayProbability(parameterValue, prevBase);
		}
		else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			displayIterance(deluge::project::Iterance::from_packed(parameterValue));
		}
		else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
			displayFill(parameterValue);
		}
	}
}

// GCC is fine with 29 or 5 for the size, but does not like that it could be either
#pragma GCC push
#pragma GCC diagnostic ignored "-Wstack-usage="

void InstrumentClipView::displayProbability(uint8_t probability, bool prevBase) {
	char buffer[29];

	// if it's a latching probability, remove latching from value
	if (probability > deluge::project::kProbabilityValueCount) {
		probability &= 127;
	}

	sprintf(buffer, "Probability %d%%", probability * 5);
	if (prevBase) {
		strcat(buffer, " latching");
	}
	display->popupText(buffer, PopupType::PROBABILITY);
}

void InstrumentClipView::displayIterance(Iterance iterance) {
	char buffer[29];
	static_cast<void>(deluge::project::format_preset(iterance.preset_index(), buffer, "Iterance: ", " of ",
	                                                 deluge::project::Iterance::Label::LONG));

	display->popupText(buffer, PopupType::ITERANCE);
}

void InstrumentClipView::displayFill(uint8_t mode) {
	char buffer[29];

	strncpy(buffer, getFillString(mode), sizeof(buffer));

	display->popupText(buffer, PopupType::FILL);
}

const char* InstrumentClipView::getFillString(uint8_t fill) {
	// FILL mode
	if (fill == std::to_underlying(deluge::project::FillMode::FILL)) {
		return "FILL";
	}

	// NO-FILL mode
	if (fill == std::to_underlying(deluge::project::FillMode::NOT_FILL)) {
		return "NOT FILL";
	}

	// OFF
	return "OFF";
}

#pragma gcc pop

/// used with note editor to get remembered notes
Note* InstrumentClipView::get_remembered_note(int32_t selection_index) {
	// if we're not looking for a specific remembered note
	// return the left most remembered one
	if (selection_index < 0) {
		Note* leftmost_note = nullptr;
		// iterate through all remembered notes
		for (int32_t index = 0; index < note_edit::remembered_count(); ++index) {
			Note* note = get_remembered_note(index);
			// is this note left of the previous note found?
			if (note && (!leftmost_note || note->pos < leftmost_note->pos)) {
				// note is further left, store it
				leftmost_note = note;
			}
		}
		// return leftmost remembered note found
		return leftmost_note;
	}

	// if we're trying to get a note at an index which is greater than number of notes remembered
	// return nullptr (no remembered note found)
	const std::optional<note_edit::Press> kept = note_edit::remembered(static_cast<uint8_t>(selection_index));
	if (!kept.has_value()) {
		return nullptr;
	}

	// if we're here we're trying to get a specific remembered square
	// get the remembered square and its corresponding note row id
	const note_edit::Press& remembered_note = *kept;
	NoteRow* row = remembered_row(selection_index);

	// if we don't have a valid note row, return nullptr
	if (!row) {
		return nullptr;
	}

	// check if any note still exists starting from the remembered squares position
	int32_t index = row->notes.firstAtOrAfter(remembered_note.pos);
	Note* note = row->notes.tryGet(index);
	// no note found, return nullptr
	if (!note) {
		return nullptr;
	}

	// ok we found a note either at the started of the remembered note square or somewhere ahead
	// now we want to check if the note we found falls within the square we pressed

	// if it's a blurred square, it means there could be one or more notes within the square pressed
	// check if this note falls within the remembered note square's length
	if (remembered_note.blurred) {
		// if note we found doesn't fall within the remembered square, return nullptr
		// it means the note is passed the remembered notes square
		return note->pos - remembered_note.pos < remembered_note.length ? note : nullptr;
	}
	// if it's not a blurred square, it means there's a single note
	// so check that the note we found is that note (e.g. position is the same)
	return note->pos == remembered_note.pos ? note : nullptr;
}

InstrumentClipView::NoteEditTargets InstrumentClipView::note_edit_targets(std::span<const project::NoteSpan> notes) {
	NoteEditTargets targets;
	InstrumentClip* clip = getCurrentInstrumentClip();
	std::bitset<note_edit::kSlots> copied;
	for (size_t i = 0; i < notes.size() && i < note_edit::kSlots; ++i) {
		const project::NoteSpan& span = notes[i];
		// a held press that reaches the span: its copy, put back after the edit
		for (uint8_t slot = 0; slot < note_edit::kSlots && !targets.slots[i].has_value(); slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			if (press && !copied[slot] && note_edit::span_of(*press) == span) {
				targets.presses[i] = press;
				targets.slots[i] = slot;
				copied.set(slot);
			}
		}
		if (targets.slots[i].has_value() || clip == nullptr || span.row.clip != clip_id(*clip)) {
			continue;
		}
		// otherwise the span's notes as the clip holds them: the first note's params, a square's mean velocity
		NoteRow* row = clip->find_row(span.row.row);
		if (row == nullptr) {
			continue;
		}
		int32_t index = row->notes.firstAtOrAfter(static_cast<int32_t>(span.pos));
		Note* first = row->notes.tryGet(index);
		if (first == nullptr || !note_edit::in_span(first->pos, span)) {
			continue;
		}
		uint32_t velocity_sum = 0;
		uint32_t note_count = 0;
		for (Note* note = first; note != nullptr && note_edit::in_span(note->pos, span);
		     note = row->notes.tryGet(++index)) {
			velocity_sum += note->getVelocity();
			++note_count;
		}
		targets.presses[i] = note_edit::Press{
		    .row = span.row,
		    .blurred = span.length > 0,
		    .pos = span.pos,
		    .length = span.length > 0 ? span.length : static_cast<uint32_t>(first->getLength()),
		    .velocity = note_edit::mean_velocity(velocity_sum, note_count),
		    .probability = static_cast<uint8_t>(first->getProbability()),
		    .iterance = first->getIterance(),
		    .fill = static_cast<project::FillMode>(first->getFill()),
		};
	}
	return targets;
}

void InstrumentClipView::store_note_edit_targets(const NoteEditTargets& targets) {
	for (size_t i = 0; i < note_edit::kSlots; i++) {
		if (targets.presses[i].has_value() && targets.slots[i].has_value()) {
			note_edit::update(*targets.slots[i], *targets.presses[i]);
		}
	}
}

NoteRow* InstrumentClipView::remembered_row(int32_t selection_index, int32_t* place) {
	const std::optional<note_edit::Press> kept = note_edit::remembered(static_cast<uint8_t>(selection_index));
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!kept || clip == nullptr || std::to_underlying(kept->row.clip) != clip->id()) {
		return nullptr;
	}
	return clip->find_row(kept->row.row, place);
}

ModelStackWithNoteRow* InstrumentClipView::get_note_edit_row(ModelStackWithTimelineCounter* model_stack,
                                                             const NoteEditTargets& targets, uint8_t i) {
	// a held press's row is on screen, under the pad (or the accidental the pad stands for)
	if (targets.slots[i].has_value()) {
		return AccidentalRows::noteRowForPress(*targets.presses[i], model_stack);
	}
	// any other target's row may be off screen now, so it is found by its id
	InstrumentClip* clip = getCurrentInstrumentClip();
	int32_t place = 0;
	NoteRow* row = clip->find_row(targets.presses[i]->row.row, &place);
	return model_stack->addNoteRow(row != nullptr ? clip->getNoteRowId(row, place) : 0, row);
}

bool InstrumentClipView::enterNoteEditor() {
	// check if you're holding one or more notes and we have a valid left-most note pressed
	if (note_edit::count() > 0 && getLeftMostNotePressed()) {
		dontDeleteNotesOnDepress();
		InstrumentClip* clip = getCurrentInstrumentClip();
		// Site 12 of `gui/ui/menu_entry.cpp`'s table. The open names the note editor as `NoteMode::NoteEditor`
		// (the root `setup()` picks under `UI_MODE_NOTES_PRESSED`, a UI mode `src/ui/scenes` may not read), and
		// `openMenu` does the kit `affectEntire` clear itself. What follows is what follows legacy's open.
		if (deluge::gui::ui::openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false,
		                              /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
		                              /*kitGlobalFx=*/false, deluge::gui::ui::MenuNode::ContextRoot,
		                              deluge::gui::ui::NoteMode::NoteEditor)) {
			// entering the note editor while holding notes: there are no selections to "remember" yet
			note_edit::forget_remembered();
			stopSelectedNotePulsing();
			// refresh grid to potentially highlight already edited notes
			uiNeedsRendering(this, 0xFFFFFFFF, 0);
			return true;
		}
	}
	else {
		display->displayPopup("Select Note");
	}
	return false;
}

void InstrumentClipView::exitNoteEditor() {
	// if you're exiting the note editor, clear all remembered note edit targets
	note_edit::forget_remembered();
	// also end all edit pad presses to avoid any stuck notes
	endAllEditPadPresses();
	// stop selected note pulsing timer
	stopSelectedNotePulsing();
	// refresh grid to potentially unhighlight edited notes
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
}

void InstrumentClipView::handleNoteEditorEditPadAction(int32_t x, int32_t y, int32_t on) {
	alignas(ModelStackWithAutoParam) char model_stack_memory[MODEL_STACK_MAX_SIZE];
	auto* model_stack = currentSong->setupModelStackWithCurrentClip(model_stack_memory);
	// The pad may be holding an accidental hidden behind this row
	ModelStackWithNoteRow* row_stack = nullptr;
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(slot);
		    press && press->x == x && press->y == y) {
			row_stack = AccidentalRows::noteRowForPress(*press, model_stack);
			break;
		}
	}
	if (row_stack == nullptr) {
		row_stack = getCurrentInstrumentClip()->getNoteRowOnScreen(y, model_stack);
	}
	NoteRow* row = row_stack->getNoteRowAllowNull();
	// when pressing down, check if we're pressing on a valid note pad square
	if (on) {
		// did we press in a valid note row?
		if (!row) {
			// there can't be any notes if there's no note row, so return
			return;
		}
		// ok there's a note row, so there's notes somewhere
		// check if we're pressing on a square that has notes in it
		SquareInfo square;
		row->getSquareInfo(x, row_stack->getLoopLength(), square);
		if (!square.numNotes) {
			// we pressed on a square which as no notes, so no selection return
			return;
		}
		// ok we're pressing on a valid note square
		// if we previously selected that square and it is pulsing,
		// stop pulsing while holding down on that square
		stopSelectedNotePulsing();
	}
	// on release, we want to release previous presses but remember them so we can continue editing
	else if (row) {
		// find the presses we are releasing
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> held = note_edit::at(slot);
			// does this press we found corresponding to the pad we are letting go of?
			if (held && held->x == x && held->y == y) {
				const note_edit::Press& press = *held;
				// we found the edit pad press we're releasing
				// now find the note's within that square
				Note* note = row->notes.tryGet(row->notes.firstAtOrAfter(press.pos));
				const std::optional<deluge::project::NoteRowAddress> address =
				    deluge::bridge::address_of(*getCurrentInstrumentClip(), *row);
				// a square with a note on a row the targets can find again is remembered, in place of the same square
				// remembered before; with every slot remembered, a new square is not
				if (note && address
				    && note_edit::remember({.x = press.x,
				                            .y = press.y,
				                            .row = *address,
				                            .blurred = press.blurred,
				                            .pos = press.pos,
				                            .length = press.length,
				                            .first_note = press.first_note})) {
					note_pulse_progress = 1;
					note_pulse_increasing = true;
				}
				// exit out of the edit pad press search
				// we either stored the remembered note info or we didn't
				break;
			}
		}
	}
	// remember if this is a new note pad selection press
	bool starting_selection = on && note_edit::count() == 0;
	// forward edit pad press to instrument clip view
	editPadAction(on, y, x, currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	// if we just selected a note, initialize the remember note count
	// because we'll want to refresh it entirely when we let go of current selection
	if (starting_selection && note_edit::count() != 0) {
		note_edit::forget_remembered();
	}
	// because we're forwarding note presses to instrument clip view
	// we want to make sure notes don't get deleted
	// the note editor is used for quickly selecting notes and not for deleting them
	dontDeleteNotesOnDepress();
	// after updating note selection, we want to update the parameter values shown in the menu
	if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
		deluge::gui::ui::noteModeReadValueAgain();
	}
	// refresh grid in case selection has changed
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	pulseSelectedNote();
}

// before scrolling, we need to reset the note selection
// if we're in a submenu or horizontal menu, we'll need to go up a level
void InstrumentClipView::deselectNoteAndGoUpOneLevel() {
	exitNoteEditor();
	if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
		// See `gui/ui/shell_note_mode.h`
		if (!deluge::gui::ui::noteModeCurrentMenuItemIs(deluge::gui::ui::NoteModeMenuItem::NoteEditorRoot)) {
			deluge::gui::ui::noteModeGoUpOneLevel();
		}
	}
}

ActionResult InstrumentClipView::handleNoteEditorVerticalEncoderAction(int32_t offset) {
	return verticalEncoderAction(offset);
}

ActionResult InstrumentClipView::handleNoteEditorHorizontalEncoderAction(int32_t offset) {
	return horizontalEncoderAction(offset);
}

ActionResult InstrumentClipView::handleNoteEditorButtonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	// to allow you to zoom in / out
	// to allow you to toggle fill
	if (b == X_ENC || b == SYNC_SCALING) {
		return buttonAction(b, on);
	}
	// to allow you to toggle playback on / off
	// to allow you to toggle shift on / off
	// to allow you to toggle mod encoders on / off
	if (b == PLAY || b == SHIFT || b == MOD_ENCODER_0 || b == MOD_ENCODER_1) {
		return ActionResult::NOT_DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

// if you've selected a single note row and pressed the select encoder, you can enter the note row editor menu
bool InstrumentClipView::enterNoteRowEditor(bool onPlayDirection) {
	if (note_edit::auditioned_count() == 1) {
		InstrumentClip* clip = getCurrentInstrumentClip();

		// a melodic pitch with no row yet is edited as it is: its first change makes the row
		if (editable_row_at(selected_row_y())) {
			// Site 13 of `gui/ui/menu_entry.cpp`'s table. The open names the note row editor as
			// `NoteMode::NoteRowEditor` (the root `setup()` picks under `UI_MODE_AUDITIONING`). With the guest open it
			// re-roots the open menu (`openShellNoteRowEditor`). What follows is what follows legacy's open.
			if (deluge::gui::ui::openShellNoteRowEditor(clip, onPlayDirection)) {
				// Not auditioning silently: cancel the audition and re-audition silently, so nothing re-auditions.
				if (!note_edit::silent()) {
					auditionPadAction(0, selected_row_y(), true);
					auditionPadAction(1, selected_row_y(), true);
				}
				blinkSelectedNoteRow();
				return true;
			}
		}
		else {
			display->displayPopup("Select valid row");
		}
	}
	else {
		display->displayPopup("Please select only one row");
	}

	return false;
}

void InstrumentClipView::exitNoteRowEditor() {
	if (isUIModeActive(UI_MODE_AUDITIONING)) {
		auditionPadAction(0, selected_row_y(), true);
	}
	resetSelectedNoteRowBlinking();
}

bool InstrumentClipView::handleNoteRowEditorPadAction(int32_t x, int32_t y, int32_t on) {
	// main pad action
	if (x < kDisplayWidth) {
		return handleNoteRowEditorMainPadAction(x, y, on);
	}
	// sidebar pad action
	else {
		if (on) {
			if (x == kDisplayWidth) {
				mutePadPress(y);
			}
			else {
				handleNoteRowEditorAuditionPadAction(y);
			}
		}
	}
	return true;
}

// handles editing notes on the grid
bool InstrumentClipView::handleNoteRowEditorMainPadAction(int32_t x, int32_t y, int32_t on) {
	bool wasntHoldingNote = !isUIModeActive(UI_MODE_NOTES_PRESSED);

	editPadAction(on, y, x, currentSong->persistentView.xZoom[NAVIGATION_CLIP]);

	bool nowHoldingNote = isUIModeActive(UI_MODE_NOTES_PRESSED);

	// toggle note menu if you weren't holding note and now you are
	// or if you were holding note and now you aren't
	bool toggleMenu = (wasntHoldingNote && nowHoldingNote) || (!wasntHoldingNote && !nowHoldingNote);

	// if we selected a note / created a note
	// update the row selection
	// so that menu can be potentially refreshed
	int32_t selected_y = kNoSelection;
	int32_t preferred_y = on ? y : selected_row_y();
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(slot)) {
			if (selected_y == kNoSelection || press->y == preferred_y) {
				selected_y = press->y;
			}
		}
	}
	if (selected_y != kNoSelection) {
		handleNoteRowEditorAuditionPadAction(selected_y);
	}

	if (toggleMenu) {
		// toggle showing note editor param menu while holding / release note pad
		if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
			deluge::gui::ui::noteModeToggleNoteEditorParamMenu(on);
		}
	}
	else {
		// if you were holding a note and are still holding a note
		// it means you were holding more than one note and released one
		// so refresh parameter menu so it reflects the note remaining
		if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
			deluge::gui::ui::noteModeReadValueAgain();
		}
	}

	return true;
}

void InstrumentClipView::handleNoteRowEditorAuditionPadAction(int32_t y) {
	// did you press a different pad?
	// if no, ignore press
	if (!isUIModeActive(UI_MODE_AUDITIONING) || y != selected_row_y()) {
		// a melodic pitch with no row yet is edited as it is: its first change makes the row
		if (editable_row_at(y)) {
			// update note row selection and refresh menu
			// but first, release previous press and make new press
			exitNoteRowEditor();

			// now make new press for new note row selection
			auditionPadAction(1, y, true);

			// update menu selection
			if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
				deluge::gui::ui::noteModeReadValueAgain();
			}
			blinkSelectedNoteRow();
		}
	}
}

ActionResult InstrumentClipView::handleNoteRowEditorVerticalEncoderAction(int32_t offset) {
	bool isHoldingVerticalEncoder = Buttons::isButtonPressed(deluge::hid::button::Y_ENC);
	bool isInHorizontalMenu = runtimeFeatureSettings.get(HorizontalMenus) == On;

	// if you haven't selected a row and you are holding down vertical encoder
	// ignore this action because it makes it too easy to transpose by mistake
	if (!isUIModeActive(UI_MODE_AUDITIONING) && isHoldingVerticalEncoder) {
		return ActionResult::DEALT_WITH;
	}

	if (!isHoldingVerticalEncoder) {
		note_edit::unblock_turns(note_edit::Axis::VERTICAL);
		actionLogger.closeAction(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT);
		actionLogger.closeAction(ActionType::NOTEROW_ROTATE);
	}

	ActionResult result = verticalEncoderAction(offset);

	// if you're not pressing vertical encoder, then you did some vertical scrolling
	// if you're in a parameter menu or in the horizontal note row editor menu, update value displayed
	if (!isHoldingVerticalEncoder) {
		if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
			// See `gui/ui/shell_note_mode.h`
			if (isInHorizontalMenu
			    || !deluge::gui::ui::noteModeCurrentMenuItemIs(deluge::gui::ui::NoteModeMenuItem::NoteRowEditorRoot)) {
				deluge::gui::ui::noteModeReadValueAgain();
			}
		}
	}
	return result;
}

ActionResult InstrumentClipView::handleNoteRowEditorHorizontalEncoderAction(int32_t offset) {
	if (!isUIModeActive(UI_MODE_AUDITIONING)) {
		return ActionResult::DEALT_WITH;
	}

	if (Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		// nudge notes
		if (isUIModeActive(UI_MODE_NOTES_PRESSED)) {
			nudgeNotes(offset);
			return ActionResult::DEALT_WITH;
		}
		// rotate row
		else if (!matrixDriver.isPadPressed(kDisplayWidth + 1, selected_row_y())) {
			if (const std::optional<project::RowTarget> row = note_edit::selected_row()) {
				rotateNoteRowHorizontally(*row, offset);
			}
			return ActionResult::DEALT_WITH;
		}
	}
	else {
		// adjust velocity
		if (isUIModeActive(UI_MODE_NOTES_PRESSED)) {
			change_notes(note_edit::note_targets(), {.param = project::NoteParam::VELOCITY, .offset = offset});
			return ActionResult::DEALT_WITH;
		}
		// edit note row length
		else if (matrixDriver.isPadPressed(kDisplayWidth + 1, selected_row_y())) {
			if (const std::optional<project::RowTarget> row = note_edit::selected_row()) {
				editNoteRowLength(*row, offset);
			}
			return ActionResult::DEALT_WITH;
		}
	}

	// horizontal scroll / zoom
	return ClipView::horizontalEncoderAction(offset);
}

ActionResult InstrumentClipView::handleNoteRowEditorButtonAction(deluge::hid::Button b, bool on) {
	using namespace deluge::hid::button;

	// to allow you to zoom in / out
	// to allow you to toggle fill
	if (b == X_ENC || b == SYNC_SCALING) {
		return buttonAction(b, on);
	}
	// to allow you to toggle affect entire on / off in kits
	if (on && b == AFFECT_ENTIRE) {
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (clip->output->type == OutputType::KIT) {
			clip->affectEntire = !clip->affectEntire;
			view.setActiveModControllableTimelineCounter(clip);
		}
	}
	// to allow you to toggle playback on / off
	// to allow you to toggle shift on / off
	// to allow you to toggle mod encoders on / off
	else if (b == PLAY || b == SHIFT || b == MOD_ENCODER_0 || b == MOD_ENCODER_1) {
		return ActionResult::NOT_DEALT_WITH;
	}

	return ActionResult::DEALT_WITH;
}

bool InstrumentClipView::change_row(project::RowTarget row, project::RowParamChange change) {
	switch (change.param) {
	case project::RowParam::PROBABILITY:
		return setNoteRowParameterValue(row, change.offset, -1, CORRESPONDING_NOTES_SET_PROBABILITY, 1,
		                                deluge::project::kProbabilityValueCount)
		       != -1;
	case project::RowParam::ITERANCE:
		if (change.iterance.has_value()) {
			return setNoteRowParameterValue(row, 0, change.iterance->packed(), CORRESPONDING_NOTES_SET_ITERANCE, 0,
			                                deluge::project::kIterancePresetCount + 1)
			       != -1;
		}
		return setNoteRowParameterValue(row, change.offset, -1, CORRESPONDING_NOTES_SET_ITERANCE, 0,
		                                deluge::project::kIterancePresetCount + 1, change.through_custom)
		       != -1;
	case project::RowParam::FILL:
		return setNoteRowParameterValue(row, change.offset, -1, CORRESPONDING_NOTES_SET_FILL,
		                                std::to_underlying(deluge::project::FillMode::OFF),
		                                std::to_underlying(deluge::project::FillMode::FILL))
		       != -1;
	}
	return false;
}

ModelStackWithNoteRow* InstrumentClipView::selected_row_for_write(void* memory) {
	const std::optional<project::RowTarget> row = note_edit::selected_row();
	return row.has_value() ? note_edit_row(memory, *row, /*create=*/true) : nullptr;
}

project::RowTarget InstrumentClipView::row_target_at(uint8_t y) {
	const project::ClipId clip = clip_id(*getCurrentInstrumentClip());
	const auto [row, pitch] = shown_row(y);
	if (pitch.has_value()) {
		return project::PitchRow{.clip = clip, .pitch = *pitch};
	}
	return project::NoteRowAddress{.clip = clip, .row = row.value_or(project::NoteRowId{})};
}

std::optional<int32_t> InstrumentClipView::row_display_y(const project::RowTarget& row) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		return std::nullopt;
	}
	// The selected row shows where the selection does.
	const bool selected = note_edit::selected_row() == row;
	const bool kit = clip->output->type == OutputType::KIT;
	if (const auto* address = std::get_if<project::NoteRowAddress>(&row)) {
		int32_t index = 0;
		const NoteRow* found =
		    address->clip == clip_id(*clip) ? deluge::bridge::row_at(*currentSong, *address, &index) : nullptr;
		if (found == nullptr) {
			return std::nullopt;
		}
		if (selected) {
			return selected_row_y();
		}
		return kit ? index - clip->yScroll : pitch_display_y(*clip, found->y());
	}
	const auto& pitch = std::get<project::PitchRow>(row);
	if (kit || pitch.clip != clip_id(*clip)) {
		return std::nullopt;
	}
	if (selected) {
		return selected_row_y();
	}
	return pitch_display_y(*clip, pitch.pitch);
}

void InstrumentClipView::mute_row(project::RowTarget row) {
	// the pad row only repaints, so it is read before a pitch's row is made
	const std::optional<int32_t> y = row_display_y(row);
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	if (ModelStackWithNoteRow* modelStackWithNoteRow = note_edit_row(modelStackMemory, row, /*create=*/true);
	    modelStackWithNoteRow != nullptr && modelStackWithNoteRow->getNoteRowAllowNull() != nullptr) {
		toggle_row_mute(modelStackWithNoteRow, y.value_or(-1));
	}
	// a kit's pad row with no row: the press deselects the drum as it does on the pad itself
	else if (getCurrentOutputType() == OutputType::KIT && std::holds_alternative<project::NoteRowAddress>(row)
	         && std::get<project::NoteRowAddress>(row).clip == clip_id(*getCurrentInstrumentClip())) {
		mute_pad_with_no_row();
	}
}

bool InstrumentClipView::editable_row_at(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	return clip->getNoteRowOnScreen(y, currentSong) != nullptr || clip->output->type != OutputType::KIT;
}

ModelStackWithNoteRow* InstrumentClipView::note_edit_row(void* memory, project::RowTarget row, bool create) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		return nullptr;
	}
	if (const auto* address = std::get_if<project::NoteRowAddress>(&row)) {
		return address->clip == clip_id(*clip) ? deluge::bridge::row_stack_at(memory, *currentSong, *address) : nullptr;
	}
	const auto& pitch = std::get<project::PitchRow>(row);
	if (pitch.clip != clip_id(*clip) || clip->output->type == OutputType::KIT) {
		return nullptr;
	}
	if (NoteRow* existing = clip->getNoteRowForYNote(pitch.pitch); existing != nullptr) {
		return deluge::bridge::row_stack_of(memory, *currentSong, *clip, *existing);
	}
	if (!create) {
		return nullptr;
	}
	// made by pitch: a hidden accidental gets a row of its own, not the in-scale row it is drawn on
	NoteRow* made = clip->create_note_row_for_pitch(pitch.pitch);
	if (made == nullptr) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return nullptr;
	}
	if (note_edit::selected_row() == project::RowTarget{pitch}) {
		// the selection named this pitch, which now has a row: name that row, on the pad row the selection shows
		note_edit::select_row(selected_row_y(), pitch.clip, made->row_id(), std::nullopt);
	}
	else {
		reselect_display_row(); // the selected pad row's pitch may now have its row
	}
	return deluge::bridge::row_stack_of(memory, *currentSong, *clip, *made);
}

// adjusts note probability, iterance, fill for note rows
//  - either via offset, providing values -1 or 1 (provide 0 if you don't want to use this parameter)
//  - or via finalValue, providing value 0 or up (provide -1 if you don't want to use this parameter)
int32_t InstrumentClipView::setNoteRowParameterValue(project::RowTarget row, int32_t withOffset, int32_t withFinalValue,
                                                     int32_t changeType, int32_t parameterMinValue,
                                                     int32_t parameterMaxValue,
                                                     bool allowTogglingBetweenPresetsAndCustom) {
	// ensure offset is valid (offset acceleration not permitted here)
	if (withOffset < 0) {
		withOffset = -1;
	}
	else if (withOffset > 0) {
		withOffset = 1;
	}
	// a melodic pitch with no row yet gets one, before the edit's undo step opens
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* modelStackWithNoteRow = note_edit_row(modelStackMemory, row, /*create=*/true);
	NoteRow* noteRow = modelStackWithNoteRow != nullptr ? modelStackWithNoteRow->getNoteRowAllowNull() : nullptr;
	if (!noteRow) {
		return -1; // Get out if NoteRow doesn't exist and can't be created
	}

	bool hasPopup = display->hasPopupOfType(PopupType::PROBABILITY) || display->hasPopupOfType(PopupType::ITERANCE)
	                || display->hasPopupOfType(PopupType::FILL);

	uint16_t original_parameter{0};
	bool parameter_has_been_edited = false;
	int32_t parameter_value{0};

	if (withOffset != 0) {
		if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
			original_parameter = noteRow->probabilityValue;
			parameter_value = original_parameter & 127; // probability param is 8 bits
		}
		else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			original_parameter = noteRow->iteranceValue.packed();
			parameter_value = original_parameter; // iterance param is 16 bits
			// transform into preset index temporarily, to inc/dec offset
			parameter_value = deluge::project::Iterance::from_packed(parameter_value).preset_index();
		}
		else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
			original_parameter = noteRow->fillValue;
			parameter_value = original_parameter & 127; // fill param is 8 bits
		}
	}
	else if (withFinalValue >= 0) {
		if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
			original_parameter = noteRow->probabilityValue;
		}
		else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			original_parameter = noteRow->iteranceValue.packed();
		}
		else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
			original_parameter = noteRow->fillValue;
		}
		parameter_value = withFinalValue;
		parameter_has_been_edited = original_parameter != withFinalValue;
	}

	bool inNoteRowEditor = note_edit::owner() == note_edit::Surface::MENU_NOTE_ROW;

	// If editing, continue edit
	if (hasPopup || inNoteRowEditor) {
		ActionAddition actionAddition =
		    inNoteRowEditor ? ActionAddition::ALLOWED : ActionAddition::ALLOWED_ONLY_IF_NO_TIME_PASSED;
		Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, actionAddition);
		if (!action) {
			return -1;
		}

		action->recordNoteArrayChangeIfNotAlreadySnapshotted(
		    static_cast<InstrumentClip*>(modelStackWithNoteRow->getTimelineCounter()), modelStackWithNoteRow->noteRowId,
		    &noteRow->notes, false); // Snapshot for undoability. Don't steal data.

		// Covers probabily, iterance, and fill (set based on offset)
		if (withOffset != 0) {
			// Incrementing
			if (withOffset == 1) {
				if (parameter_value < parameterMaxValue) {
					if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						bool isLastPreset = parameter_value == deluge::project::kIterancePresetCount;
						if (!isLastPreset || allowTogglingBetweenPresetsAndCustom) {
							parameter_value++;
							parameter_has_been_edited = true;
						}
					}
					else {
						parameter_value++;
						parameter_has_been_edited = true;
					}
				}
				// Wrap around for FILL when at max value
				else if (parameter_value == parameterMaxValue && changeType == CORRESPONDING_NOTES_SET_FILL
				         && !inNoteRowEditor) {
					parameter_value = parameterMinValue;
					parameter_has_been_edited = true;
				}
			}
			// Decrementing
			else {
				if (parameter_value > parameterMinValue) {
					if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
						bool isCustom = parameter_value == deluge::project::kCustomIterancePreset;
						if (!isCustom || allowTogglingBetweenPresetsAndCustom) {
							parameter_value--;
							parameter_has_been_edited = true;
						}
					}
					else {
						parameter_value--;
						parameter_has_been_edited = true;
					}
				}
			}
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				noteRow->probabilityValue = parameter_value;
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				// transform back from preset to real value (only if not CUSTOM)
				if (parameter_has_been_edited) {
					parameter_value = deluge::project::Iterance::from_preset_index(parameter_value).packed();
				}
				else {
					// Respect the original iterance (could be a Custom one)
					parameter_value = original_parameter;
				}
				noteRow->iteranceValue = deluge::project::Iterance::from_packed(parameter_value);
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				noteRow->fillValue = parameter_value;
			}
		}
		// Covers probability, iterance, and fill (set based on final value)
		else if (withFinalValue >= 0) {
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				noteRow->probabilityValue = parameter_value;
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				noteRow->iteranceValue = deluge::project::Iterance::from_packed(parameter_value);
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				noteRow->fillValue = parameter_value;
			}
		}

		uint32_t numNotes = std::ssize(noteRow->notes);
		for (int i = 0; i < numNotes; i++) {
			Note* note = &noteRow->notes[i];
			if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
				note->setProbability(parameter_value);
			}
			else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
				note->setIterance(deluge::project::Iterance::from_packed(parameter_value));
			}
			else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
				note->setFill(parameter_value);
			}
		}
	}
	else {
		// In the case the operation didn't change anything, we need to transform Iterance back from preset
		// to real value anyway, for the Popup code at the end of this method
		if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			parameter_value = deluge::project::Iterance::from_preset_index(parameter_value).packed();
		}
	}

	if (!inNoteRowEditor) {
		if (changeType == CORRESPONDING_NOTES_SET_PROBABILITY) {
			displayProbability(parameter_value, false);
		}
		else if (changeType == CORRESPONDING_NOTES_SET_ITERANCE) {
			displayIterance(deluge::project::Iterance::from_packed(parameter_value));
		}
		else if (changeType == CORRESPONDING_NOTES_SET_FILL) {
			displayFill(parameter_value);
		}
	}

	return parameter_value;
}

void InstrumentClipView::mutePadPress(uint8_t yDisplay) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	// Try getting existing NoteRow.
	ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

	// If no existing NoteRow...
	if (!modelStackWithNoteRow->getNoteRowAllowNull()) {

		// For Kits, get out.
		if (clip->output->type == OutputType::KIT) {
			mute_pad_with_no_row();
			return;
		}

		// Create new NoteRow.
		modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, yDisplay);
		if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
			return;
		}
	}

	toggle_row_mute(modelStackWithNoteRow, yDisplay);
}

void InstrumentClipView::toggle_row_mute(ModelStackWithNoteRow* model_stack, int32_t y_display) {
	auto* clip = static_cast<InstrumentClip*>(model_stack->getTimelineCounter());
	NoteRow* note_row = model_stack->getNoteRow();

	clip->toggleNoteRowMute(model_stack);

	if (may_select_drum_on_mute() && clip->output->type == OutputType::KIT) {
		setSelectedDrum(note_row->drum);
	}

	// getRootUI() in case called from automation view
	if (y_display >= 0 && y_display < kDisplayHeight) {
		uiNeedsRendering(getRootUI(), 0, 1 << y_display);
	}
}

bool InstrumentClipView::may_select_drum_on_mute() {
	// Not while stutter is happening: the user needs to keep controlling, and eventually stop stuttering on, their
	// current selected drum. Nor in the automation view's note editor or the note row editor menu, whose row is the
	// last auditioned one, which the selected drum must stay in sync with.
	return !isUIModeActive(UI_MODE_STUTTERING) && !automation_notes_root() && !deluge::gui::ui::noteRowEditorOpen();
}

void InstrumentClipView::mute_pad_with_no_row() {
	if (may_select_drum_on_mute()) {
		setSelectedDrum(nullptr);
	}
}

NoteRow* InstrumentClipView::getOrCreateEmptyNoteRowForKit(ModelStackWithTimelineCounter* modelStack, int32_t yDisplay,
                                                           int32_t* getIndex) {
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	// We check for existing no-sound rows at the y first. Even if we try not to create any, existing
	// songs may have them!
	NoteRow* row = clip->getNoteRowOnScreen(yDisplay, modelStack->song, getIndex);
	if (row == nullptr || row->drum != nullptr) {
		// No row, or the row isn't empty - create a new one.
		row = clip->createNewNoteRowForKit(modelStack, (yDisplay < -clip->yScroll), getIndex);
		reselect_display_row(); // a new lowest row moves every row up
	}

	recalculateColour(yDisplay);

	return row;
}

ModelStackWithNoteRow* InstrumentClipView::getOrCreateNoteRowForYDisplay(ModelStackWithTimelineCounter* modelStack,
                                                                         int32_t yDisplay) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

	if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
		modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, yDisplay);
	}

	return modelStackWithNoteRow;
}

ModelStackWithNoteRow* InstrumentClipView::createNoteRowForYDisplay(ModelStackWithTimelineCounter* modelStack,
                                                                    int32_t yDisplay) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	NoteRow* noteRow = nullptr;
	int32_t noteRowId;

	// If *not* a kit
	if (clip->output->type != OutputType::KIT) {

		noteRow = clip->createNewNoteRowForYVisual(getYVisualFromYDisplay(yDisplay), modelStack->song);

		if (!noteRow) { // If memory full
doDisplayError:
			display->displayError(Error::INSUFFICIENT_RAM);
		}
		else {
			noteRowId = noteRow->y();
			reselect_display_row(); // the selected pitch may now have its row
		}
	}

	// If a kit, prevents creating a new kit row beyond the adjacent empty rows
	else {
		// If it's more than one row below, we can't do it
		if (yDisplay < -1 - clip->yScroll) {
			goto getOut;
		}

		// If it's more than one row above, we can't do it
		if (yDisplay > clip->getNumNoteRows() - clip->yScroll) {
			goto getOut;
		}
	}

getOut:
	return modelStack->addNoteRow(noteRowId, noteRow);
}

void InstrumentClipView::recalculateColours() {
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		recalculateColour(yDisplay);
	}
}

void InstrumentClipView::recalculateColour(uint8_t yDisplay) {
	int32_t colourOffset = 0;
	NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);
	if (noteRow) {
		colourOffset = noteRow->getColourOffset(getCurrentInstrumentClip());
	}
	rowColour[yDisplay] = getCurrentInstrumentClip()->getMainColourFromY(
	    getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong), colourOffset);
	rowTailColour[yDisplay] = rowColour[yDisplay].forTail();
	rowBlurColour[yDisplay] = rowColour[yDisplay].forBlur();

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_RECALCULATE_COLOUR);
}

ActionResult InstrumentClipView::scrollVertical(int32_t scrollAmount, bool draggingNoteRow,
                                                ModelStackWithTimelineCounter* modelStack) {

	if (modelStack == nullptr) {
		return ActionResult::DEALT_WITH;
	}

	InstrumentClip* clip = getCurrentInstrumentClip();
	Output* output = clip->output;
	OutputType outputType = output->type;

	int32_t noteRowToShiftI;
	int32_t noteRowToSwapWithI;

	bool isKit = outputType == OutputType::KIT;

	bool inAutomationView = automation_root();
	bool inNoteRowEditor = deluge::gui::ui::noteRowEditorOpen();
	bool inAutomationNoteEditor = automation_notes_root();

	bool draggingNote = (note_edit::count() > 0);

	// if we're in the note row editor or in the automation note editor
	// we don't want to over-scroll so that selected row is not a valid note row
	bool preventOverScrolling = inNoteRowEditor || inAutomationNoteEditor;
	// check if we've reached vertical scrolling limit
	ActionResult result = scrollVertical_limit(scrollAmount, draggingNoteRow, modelStack, clip, isKit,
	                                           preventOverScrolling, noteRowToShiftI, noteRowToSwapWithI);
	if (result == ActionResult::DEALT_WITH) {
		return result;
	}

	bool currentClipIsActive = currentSong->isClipActive(clip);

	Action* dragStep = nullptr;
	// Switch off any auditioned notes. But leave on the one whose NoteRow we're moving, if we are
	scrollVertical_potentiallySwitchOffAuditionedNotes(draggingNoteRow, modelStack, clip, currentClipIsActive);

	// if we're not in automation view (note rows aren't moved around in automation view)
	if (!inAutomationView) {
		// If any presses happening, grab those Notes...
		if (draggingNote) {
			scrollVertical_grabNotesPressed(modelStack, clip);

			// Held notes land on the in-scale row under the pad after the scroll, even if they were accidentals. Forget
			// the overrides now, so the audition switched on below does not sound the old hidden pitch.
			for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
				if (std::optional<note_edit::Press> press = note_edit::at(slot)) {
					press->accidental_pitch.reset();
					note_edit::update(slot, *press);
				}
			}
		}

		// Shift the selected NoteRow, if that's what we're doing. We know we're in Kit mode then
		if (draggingNoteRow) {
			dragStep = scrollVertical_dragSelectedNoteRow(clip, output, isKit, noteRowToShiftI, noteRowToSwapWithI);
		}
	}

	// Do actual scroll
	clip->yScroll += scrollAmount;
	reselect_display_row();
	if (dragStep != nullptr) {
		dragStep->updateYScrollClipViewAfter(clip); // a redo of the drag scrolls with it
	}

	// Don't render - we'll do that after we've dealt with presses (potentially creating Notes)
	recalculateColours();

	// Switch on any auditioned notes - remembering that the one we're shifting (if we are) was left on before
	bool renderDisplay = !inAutomationNoteEditor; // note code already on display in automation note editor
	bool updateDrumSelection = !inNoteRowEditor && !inAutomationNoteEditor;
	scrollVertical_potentiallySwitchOnAuditionedNotes(draggingNoteRow, modelStack, clip, output, outputType, isKit,
	                                                  currentClipIsActive, renderDisplay, updateDrumSelection);

	// if we're not in automation view (note rows aren't moved around in automation view)
	if (!inAutomationView) {
		// If presses happening, place the Notes on the newly-aligned NoteRows
		if (draggingNote) {
			scrollVertical_placeNotesPressed(modelStack, clip, isKit);
		}
	}

	uiNeedsRendering(getRootUI()); // Might be in waveform view

	return ActionResult::DEALT_WITH;
}

ActionResult InstrumentClipView::scrollVertical_limit(int32_t scrollAmount, bool draggingNoteRow,
                                                      ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip,
                                                      bool isKit, bool preventOverScrolling, int32_t& noteRowToShiftI,
                                                      int32_t& noteRowToSwapWithI) {
	// If a Kit...
	if (isKit) {
		// Limit scrolling
		if (scrollAmount >= 0) {
			if ((int16_t)(clip->yScroll + scrollAmount) > (int16_t)(clip->getNumNoteRows() - 1)) {
				return ActionResult::DEALT_WITH;
			}
		}
		else {
			if (clip->yScroll + scrollAmount < 1 - kDisplayHeight) {
				return ActionResult::DEALT_WITH;
			}
		}

		// if we're in the note row editor or automation note editor
		// we don't want to over-scroll so that selected row is not a valid note row
		if (preventOverScrolling) {
			int32_t selected_y_scrolled = selected_row_y() + scrollAmount;
			ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(selected_y_scrolled, modelStack);
			// over-scrolled, no valid note row, so return and don't do the actual scrolling
			if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
				return ActionResult::DEALT_WITH;
			}
			// we have a valid note row, so let's set selected drum equal to previous auditioned y display
			else {
				NoteRow* noteRow = clip->getNoteRowOnScreen(selected_y_scrolled, currentSong);
				if (noteRow) {
					setSelectedDrum(noteRow->drum, true);
				}
			}
		}

		// Limit how far we can shift a NoteRow
		if (draggingNoteRow) {
			noteRowToShiftI = selected_row_y() + clip->yScroll;
			if (noteRowToShiftI < 0 || noteRowToShiftI >= std::ssize(clip->noteRows)) {
				return ActionResult::DEALT_WITH;
			}

			if (scrollAmount >= 0) {
				if (noteRowToShiftI >= std::ssize(clip->noteRows) - 1) {
					return ActionResult::DEALT_WITH;
				}
				noteRowToSwapWithI = noteRowToShiftI + 1;
			}
			else {
				if (noteRowToShiftI == 0) {
					return ActionResult::DEALT_WITH;
				}
				noteRowToSwapWithI = noteRowToShiftI - 1;
			}
		}
	}

	// Or if not a Kit...
	else {
		int32_t newYNote;
		if (scrollAmount > 0) {
			newYNote = clip->getYNoteFromYDisplay(kDisplayHeight - 1 + scrollAmount, currentSong);
		}
		else {
			newYNote = clip->getYNoteFromYDisplay(scrollAmount, currentSong);
		}

		if (!clip->isScrollWithinRange(scrollAmount, newYNote)) {
			return ActionResult::DEALT_WITH;
		}
	}

	return ActionResult::NOT_DEALT_WITH;
}

void InstrumentClipView::scrollVertical_potentiallySwitchOffAuditionedNotes(bool draggingNoteRow,
                                                                            ModelStackWithTimelineCounter* modelStack,
                                                                            InstrumentClip* clip,
                                                                            bool currentClipIsActive) {
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (note_edit::row_velocity(yDisplay).has_value() && (!draggingNoteRow || selected_row_y() != yDisplay)) {
			sendAuditionNote(false, yDisplay, 127, 0);

			ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);
			NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

			if (noteRow) {
				// If recording, record a note-off for this NoteRow, if one exists
				if (playbackHandler.shouldRecordNotesNow() && currentClipIsActive) {
					clip->recordNoteOff(modelStackWithNoteRow);
				}
			}
		}
	}
}

void InstrumentClipView::scrollVertical_grabNotesPressed(ModelStackWithTimelineCounter* modelStack,
                                                         InstrumentClip* clip) {
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

	for (uint8_t i = 0; i < note_edit::kSlots; i++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(i)) {
			if (press->blurred) {
				end_edit_pad_press(i); // We can't deal with multiple notes per square
				checkIfAllEditPadPressesEnded(false);
				reassessAuditionStatus(press->y);
			}
			else {
				if (press->delete_on_scroll) {
					int32_t pos = press->pos;
					ModelStackWithNoteRow* modelStackWithNoteRow = AccidentalRows::noteRowForPress(*press, modelStack);
					NoteRow* thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();
					// If the row has gone from under the press, there's no note to carry along - let go of it
					if (thisNoteRow == nullptr) {
						end_edit_pad_press(i);
						checkIfAllEditPadPressesEnded(false);
						reassessAuditionStatus(press->y);
						continue;
					}
					deluge::edits::Context noteCtx{*currentSong, currentSong->project};
					deluge::edits::RemoveNote remEdit{deluge::edits::noteRowAddressFor(*modelStackWithNoteRow), pos,
					                                  modelStackWithNoteRow};
					deluge::edits::apply(noteCtx, remEdit);

					ParamCollectionSummary* mpeParamsSummary = thisNoteRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
					if (mpeParams != nullptr) {
						int32_t distanceToNextNote = thisNoteRow->getDistanceToNextNote(pos, modelStackWithNoteRow);
						int32_t loopLength = modelStackWithNoteRow->getLoopLength();
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    modelStackWithNoteRow->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);

						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							StolenParamNodes* stolenNodeRecord = nullptr;
							if (!mpe_capture_[i].cached) {
								stolenNodeRecord = &mpe_capture_[i].stolen[m];
							}
							AutoParam* param = &mpeParams->params[m];
							ModelStackWithAutoParam* modelStackWithAutoParam =
							    modelStackWithParamCollection->addAutoParam(m, param);

							param->stealNodes(modelStackWithAutoParam, pos, distanceToNextNote, loopLength, action,
							                  stolenNodeRecord);
						}
					}

					mpe_capture_[i].cached = true;
				}
			}
		}
	}
}

Action* InstrumentClipView::scrollVertical_dragSelectedNoteRow(InstrumentClip* clip, Output* output, bool isKit,
                                                               int32_t noteRowToShiftI, int32_t noteRowToSwapWithI) {
	Action* step = nullptr;
	clip->noteRows[noteRowToShiftI].setY(-32768); // Need to remember not to try and use the yNote value
	                                              // of this NoteRow if we switch back out of Kit mode
	if (const std::optional<project::NoteRowId> rowId = clip->noteRows[noteRowToShiftI].row_id(); isKit && rowId) {
		KitRowGesture gesture{clip}; // each step of the drag is one undo step
		(void)gesture.apply(edits::MoveNoteRow{clip_id(*clip), *rowId, noteRowToSwapWithI});
		step = gesture.step();
	}
	else {
		actionLogger.deleteAllLogs(); // Can't undo past this!
		clip->noteRows.swapRows(noteRowToShiftI, noteRowToSwapWithI);
	}

	// If the Kit arpeggiator is active and playback is stopped, we must reset it so notes are reassigned
	// If playback is active, the rendering will take care of it
	if (isKit && !playbackHandler.isEitherClockActive()) {
		// Kit NoteRows can have no Drum
		for (int32_t i : {noteRowToShiftI, noteRowToSwapWithI}) {
			Drum* drum = clip->noteRows[i].drum;
			if (drum != nullptr) {
				drum->arpeggiator.reset();
			}
		}
		((Kit*)output)->arpeggiator.reset();
	}
	return step;
}

void InstrumentClipView::scrollVertical_potentiallySwitchOnAuditionedNotes(
    bool draggingNoteRow, ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, Output* output,
    OutputType outputType, bool isKit, bool currentClipIsActive, bool renderDisplay, bool updateDrumSelection) {
	// Switch on any auditioned notes - remembering that the one we're shifting (if we are) was left on before
	bool drawnNoteCodeYet = false;
	bool forceStoppedAnyAuditioning = false;
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (const std::optional<uint8_t> velocity = note_edit::row_velocity(yDisplay)) {
			// If shifting a NoteRow..
			if (draggingNoteRow && selected_row_y() == yDisplay) {}

			// Otherwise, switch its audition back on
			else {
				// Check NoteRow exists, incase we've got a Kit
				ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

				if (!isKit || modelStackWithNoteRow->getNoteRowAllowNull()) {

					if (modelStackWithNoteRow->getNoteRowAllowNull()
					    && modelStackWithNoteRow->getNoteRow()->sequenced) {}
					else {

						// Record note-on if we're recording
						if (playbackHandler.shouldRecordNotesNow() && currentClipIsActive) {

							// If no NoteRow existed before, try creating one
							if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
								modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, yDisplay);
							}

							if (modelStackWithNoteRow->getNoteRowAllowNull()) {
								clip->recordNoteOn(modelStackWithNoteRow, ((Instrument*)output)->defaultVelocity);
							}
						}

						// Should this technically grab the note-length of the note if there is one?
						sendAuditionNote(true, yDisplay, *velocity, 0);
					}
				}
				else {
					note_edit::audition_release(yDisplay);
					note_edit::set_row_velocity(yDisplay, std::nullopt);
					forceStoppedAnyAuditioning = true;
				}
			}

			// If we're shiftingNoteRow, no need to re-draw the noteCode, because it'll be the same
			if (!draggingNoteRow && !drawnNoteCodeYet && note_edit::row_auditioned(yDisplay)) {
				// don't draw note code if you're in the automation view note editor as the note is on the display
				if (renderDisplay) {
					drawNoteCode(yDisplay);
				}
				// don't update selected drum if you're in automation view note editor / note row editor
				// as the selected drum was already updated when vertical scrolling was limited
				if (isKit && updateDrumSelection) {
					Drum* newSelectedDrum = nullptr;
					NoteRow* noteRow = clip->getNoteRowOnScreen(yDisplay, currentSong);
					if (noteRow) {
						newSelectedDrum = noteRow->drum;
					}
					setSelectedDrum(newSelectedDrum, true);
				}

				if (outputType == OutputType::SYNTH) {
					if (deluge::gui::ui::rangePickerOpen()) {
						deluge::gui::ui::changeRangeForNote(clip->getYNoteFromYDisplay(yDisplay, currentSong)
						                                    + ((SoundInstrument*)output)->getTranspose());
					}
				}

				drawnNoteCodeYet = true;
			}
		}
	}
	if (forceStoppedAnyAuditioning) {
		someAuditioningHasEnded(true);
	}
}

void InstrumentClipView::scrollVertical_placeNotesPressed(ModelStackWithTimelineCounter* modelStack,
                                                          InstrumentClip* clip, bool isKit, bool keepYNoteOverride) {
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
	// getNewAction() returns null e.g. while recording to the arrangement, or if out of memory
	if (action) {
		action->updateYScrollClipViewAfter(clip);
	}

	for (uint8_t i = 0; i < note_edit::kSlots; i++) {
		if (std::optional<note_edit::Press> press = note_edit::at(i)) {

			// After a vertical scroll the note goes on the in-scale row now under the pad, even if it was an accidental
			if (!keepYNoteOverride) {
				press->accidental_pitch.reset();
				note_edit::update(i, *press);
			}

			// Try getting existing NoteRow. If none...
			ModelStackWithNoteRow* modelStackWithNoteRow = AccidentalRows::noteRowForPress(*press, modelStack);
			if (!modelStackWithNoteRow->getNoteRowAllowNull()) {

				// don't create note row if you're in a kit
				if (isKit) {
					goto cancelPress;
				}

				// Try creating NoteRow
				if (press->accidental_pitch) {
					modelStackWithNoteRow = clip->getOrCreateNoteRowForYNote(*press->accidental_pitch, modelStack);
				}
				else {
					modelStackWithNoteRow = createNoteRowForYDisplay(modelStack, press->y);
				}

				if (!modelStackWithNoteRow->getNoteRowAllowNull()) {
					display->displayError(Error::INSUFFICIENT_RAM);
cancelPress:
					end_edit_pad_press(i);
					continue;
				}
			}

			NoteRow* noteRow = modelStackWithNoteRow->getNoteRow();

			int32_t pos = press->pos;

			deluge::edits::Context noteCtx{*currentSong, currentSong->project};
			deluge::edits::AddNote addEdit{deluge::edits::noteRowAddressFor(*modelStackWithNoteRow),
			                               pos,
			                               static_cast<int32_t>(press->length),
			                               press->velocity,
			                               press->probability,
			                               press->iterance,
			                               std::to_underlying(press->fill),
			                               modelStackWithNoteRow};
			deluge::edits::apply(noteCtx, addEdit);
			bool success = addEdit.added();

			// The press now holds the note on the row it moved to. A row has no address only in a clip bound to no
			// records, whose presses never had one either, so the empty address loses nothing.
			press->row = deluge::bridge::address_of(*clip, *noteRow).value_or(project::NoteRowAddress{});
			press->delete_on_release = false;
			press->delete_on_scroll = success;
			note_edit::update(i, *press);

			if (success) {
				if (mpe_capture_[i].cached) {
					int32_t anyActualNodes = 0;
					for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
						anyActualNodes += mpe_capture_[i].stolen[m].num;
					}

					if (anyActualNodes) {
						// If this fails, we'll detect that below.
						noteRow->paramManager.ensureExpressionParamSetExists(isKit);
					}

					ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;

					if (mpeParams) {
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    modelStackWithNoteRow->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);

						int32_t distanceToNextNote = noteRow->getDistanceToNextNote(pos, modelStackWithNoteRow);
						int32_t loopLength = modelStackWithNoteRow->getLoopLength();

						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							AutoParam* param = &mpeParams->params[m];
							ModelStackWithAutoParam* modelStackWithAutoParam =
							    modelStackWithParamCollection->addAutoParam(m, param);

							param->insertStolenNodes(modelStackWithAutoParam, pos, distanceToNextNote, loopLength,
							                         action, &mpe_capture_[i].stolen[m]);
						}
					}
				}
			}
		}
	}
	// Don't allow to redraw sidebar - it's going to be redrawn below anyway
	checkIfAllEditPadPressesEnded(false);
}

void InstrumentClipView::reassessAllAuditionStatus() {
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		reassessAuditionStatus(yDisplay);
	}
}

void InstrumentClipView::reassessAuditionStatus(uint8_t yDisplay) {
	uint32_t sampleSyncLength;
	const std::optional<uint8_t> new_velocity = getVelocityForAudition(yDisplay, &sampleSyncLength);
	const std::optional<uint8_t> old_velocity = note_edit::row_velocity(yDisplay);
	// If some change in the NoteRow's audition status (it's come on or off or had its velocity changed)...
	if (new_velocity != old_velocity) {

		// Switch note off if it was on
		if (old_velocity.has_value()) {
			sendAuditionNote(false, yDisplay, 127, 0);
		}

		// Switch note on if we want it on (it may have a different velocity now)
		if (new_velocity.has_value()) {
			sendAuditionNote(true, yDisplay, *new_velocity, sampleSyncLength);
		}

		note_edit::set_row_velocity(yDisplay, new_velocity);
	}
}

// This may send it on a different Clip, if a different one is the activeClip
void InstrumentClipView::sendAuditionNote(bool on, uint8_t yDisplay, uint8_t velocity, uint32_t sampleSyncLength) {
	Instrument* instrument = getCurrentInstrument();

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	if (instrument->type == OutputType::KIT) {
		ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
		    modelStack->addTimelineCounter(getCurrentInstrumentClip());
		ModelStackWithNoteRow* modelStackWithNoteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(
		    yDisplay, modelStackWithTimelineCounter); // On *current* clip!

		NoteRow* noteRowOnCurrentClip = modelStackWithNoteRow->getNoteRowAllowNull();

		// There may be no NoteRow at all if a different Clip than the one we're viewing is the activeClip, and it
		// can't be changed
		if (noteRowOnCurrentClip) {

			Drum* drum = noteRowOnCurrentClip->drum;

			if (drum != nullptr && drum->lane()) {
				// The drum plays on the *active* clip, which needs its own row for it.
				auto* active = static_cast<InstrumentClip*>(instrument->getActiveClip());
				if (active == nullptr || (active != getCurrentClip() && active->getNoteRowForDrum(drum) == nullptr)) {
					return;
				}
				if (on) {
					((Kit*)instrument)->audition_on(*currentSong, active, *drum->lane(), velocity, zeroMPEValues);
				}
				else {
					((Kit*)instrument)->audition_off(*currentSong, active, *drum->lane());
				}
			}
		}
	}
	else {
		// If the pad is holding an accidental hidden behind this row, that is the pitch to audition
		int32_t yNote = accidentalRows.auditionYNote(
		    on, yDisplay, getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong));

		if (on) {
			((MelodicInstrument*)instrument)
			    ->beginAuditioningForNote(modelStack, yNote, velocity, zeroMPEValues, MIDI_CHANNEL_NONE,
			                              sampleSyncLength);
		}
		else {
			((MelodicInstrument*)instrument)->endAuditioningForNote(modelStack, yNote);
		}
	}
}

std::optional<uint8_t> InstrumentClipView::getVelocityForAudition(uint8_t yDisplay, uint32_t* sampleSyncLength) {
	int32_t numInstances = 0;
	uint32_t sum = 0;
	*sampleSyncLength = 0;
	if (note_edit::row_auditioned(yDisplay) && !note_edit::silent()) {
		sum += getCurrentInstrument()->defaultVelocity;
		numInstances++;
	}
	if (!playbackHandler.playbackState && note_edit::count_on_row(yDisplay) > 0) {

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

		if (makeCurrentClipActiveOnInstrumentIfPossible(modelStack)) { // Should always be true, cos playback is stopped

			for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
				if (const std::optional<note_edit::Press> press = note_edit::at(slot); press && press->y == yDisplay) {
					sum += press->velocity;
					numInstances++;
					*sampleSyncLength = press->length;
				}
			}
		}
	}

	if (numInstances == 0) {
		return std::nullopt;
	}
	return sum / numInstances;
}

uint8_t InstrumentClipView::oneNoteAuditioning() {
	return (currentUIMode == UI_MODE_AUDITIONING && note_edit::auditioned_count() == 1);
}

void InstrumentClipView::offsetNoteCodeAction(int32_t newOffset) {

	if (getCurrentOutputType() != OutputType::KIT) {
		actionLogger.deleteAllLogs(); // Can't undo past this! (A kit's flip is an undo step)
	}

	uint8_t yVisualWithinOctave;

	// If in scale mode, need to check whether we're allowed to change scale..
	if (getCurrentInstrumentClip()->isScaleModeClip()) {
		newOffset = std::clamp<int32_t>(newOffset, -1, 1);
		yVisualWithinOctave = getYVisualWithinOctaveFromYDisplay(selected_row_y());

		// If not allowed to move, blink the scale mode button to remind the user that that's why
		if (!currentSong->project.scale.key.mayMoveModeNote(yVisualWithinOctave, newOffset)) {
			indicator_leds::indicateAlertOnLed(IndicatorLED::SCALE_MODE);
			int32_t noteCode = getCurrentInstrumentClip()->getYNoteFromYDisplay(selected_row_y(), currentSong);
			drawActualNoteCode(noteCode); // Draw it again so that blinking stops temporarily
			return;
		}
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* modelStackWithNoteRow = selected_row_for_write(modelStackMemory);

	NoteRow* noteRow = modelStackWithNoteRow != nullptr ? modelStackWithNoteRow->getNoteRowAllowNull() : nullptr;

	// If we're in Kit mode, the NoteRow will exist, or else we wouldn't be auditioning it. But if in other mode, we
	// need to do this
	if (!noteRow) {
		return; // Get out if NoteRow doesn't exist and can't be created
	}

	// Stop current note-sound from the NoteRow in question
	if (playbackHandler.isEitherClockActive()) {
		noteRow->stopCurrentlyPlayingNote(modelStackWithNoteRow);
	}

	// Stop the auditioning
	note_edit::audition_release(selected_row_y());
	reassessAuditionStatus(selected_row_y());

	if (getCurrentOutputType() != OutputType::KIT) {
		// If in scale mode, edit the scale
		if (getCurrentInstrumentClip()->inScaleMode) {
			(void)deluge::edits::change_scale(
			    *currentSong, deluge::edits::scale::ChangeDegree{.y_visual_within_octave = yVisualWithinOctave,
			                                                     .by = static_cast<int8_t>(newOffset)});
			// If we're shifting the root note, compensate scrolling
			if (yVisualWithinOctave == 0) {
				getCurrentInstrumentClip()->yScroll += newOffset;
			}
			recalculateColour(selected_row_y()); // RGB will have changed slightly

			// Accidentals are drawn on a neighbouring row, and which one can change with the scale (and with whether
			// the new key is spelled with sharps or flats), so the other rows need redrawing too
			uiNeedsRendering(this, 0xFFFFFFFF, 0);

doRenderRow:
			uiNeedsRendering(this, 1 << selected_row_y(), 0);
		}

		// Otherwise, can't do anything - give error
		else {
			indicator_leds::indicateAlertOnLed(IndicatorLED::SCALE_MODE);
		}
	}

	// Switch Drums, if we're in Kit mode
	else {
		Drum* oldDrum = noteRow->drum;
		Drum* newDrum = flipThroughAvailableDrums(newOffset, oldDrum);

		if (oldDrum) {
			oldDrum->drumWontBeRenderedForAWhile();
		}

		if (newDrum != oldDrum && noteRow->row_id()) {
			KitRowGesture gesture{getCurrentInstrumentClip()};
			if (gesture.apply(edits::SetNoteRowKitRow{clip_id(*getCurrentInstrumentClip()), *noteRow->row_id(),
			                                          kit_row_of(newDrum)})
			    != Error::NONE) {
				display->displayError(Error::BUG);
				goto doRenderRow;
			}
		}
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
		setSelectedDrum(noteRow->drum, true);
		goto doRenderRow;
	}

	// Restart the auditioning
	hold_display_row(selected_row_y(), RowHold::RESUME);
	reassessAuditionStatus(selected_row_y());

	// Redraw the NoteCode
	drawNoteCode(selected_row_y());

	uiNeedsRendering(this, 0, 1 << selected_row_y());
}

Drum* InstrumentClipView::flipThroughAvailableDrums(int32_t newOffset, Drum* drum, bool mayBeNone) {

	Drum* startedAtDrum = drum;
	Drum* newDrum = startedAtDrum;

	if (newOffset >= 0) {
		while (true) {
			newDrum = getNextDrum(newDrum, mayBeNone);
			// Keep going until we get back to where we started, or we're on "none" or "new", or we find an unused
			// Drum.
			if (newDrum == startedAtDrum || newDrum == nullptr || newDrum == (Drum*)0xFFFFFFFF
			    || !getCurrentInstrumentClip()->getNoteRowForDrum(newDrum)) {
				break;
			}
		}
	}
	else {
		Drum* lookAheadDrum = startedAtDrum;

		while (true) {
			lookAheadDrum = getNextDrum(lookAheadDrum, mayBeNone);
			// Keep going until we get back to where we started
			if (lookAheadDrum == startedAtDrum) {
				break;
			}

			if (lookAheadDrum == nullptr || lookAheadDrum == (Drum*)0xFFFFFFFF
			    || !getCurrentInstrumentClip()->getNoteRowForDrum(lookAheadDrum)) {
				newDrum = lookAheadDrum;
			}
		}
	}
	return newDrum;
}

Drum* InstrumentClipView::getNextDrum(Drum* oldDrum, bool mayBeNone) {
	// The drum after @p oldDrum in the kit's rows, the first after none, none after the last
	Kit* kit = getCurrentKit();
	if (oldDrum == nullptr) {
		return kit->drum_at(0);
	}
	const std::optional<int32_t> at = kit->index_of(oldDrum);
	return at ? kit->drum_at(*at + 1) : nullptr;
}

int32_t InstrumentClipView::getYVisualFromYDisplay(int32_t yDisplay) {
	return yDisplay + getCurrentInstrumentClip()->yScroll;
}

int32_t InstrumentClipView::getYVisualWithinOctaveFromYDisplay(int32_t yDisplay) {
	int32_t yVisual = getYVisualFromYDisplay(yDisplay);
	int32_t yVisualRelativeToRoot = yVisual - currentSong->project.scale.key.rootNote;
	int32_t yVisualWithinOctave = yVisualRelativeToRoot % currentSong->project.scale.key.modeNotes.count();
	if (yVisualWithinOctave < 0) {
		yVisualWithinOctave += currentSong->project.scale.key.modeNotes.count();
	}
	return yVisualWithinOctave;
}

// Beware - supplying shouldRedrawStuff as false will cause the activeModControllable to *not* update! Probably
// never should do this anymore...
void InstrumentClipView::setSelectedDrum(Drum* drum, bool shouldRedrawStuff, Kit* selectedKit,
                                         bool shouldSendMidiFeedback) {
	Clip* clip = getCurrentClip();
	// check if you've already selected this drum
	Kit* kit;
	if (selectedKit) {
		kit = selectedKit;
	}
	else {
		kit = (Kit*)clip->output;
	}
	UI* currentUI = getCurrentUI();

	bool drumSelectionChanged = false;

	bool inNoteOrNoteRowEditor = deluge::gui::ui::noteEditorOpen() || deluge::gui::ui::noteRowEditorOpen();

	// is the drum the same as the currently selected drum in the kit?
	// if so, no need to reselect it or redraw the clip or resend midi feedback
	// if no, update selected drum
	if (kit->selected_drum() != drum) {
		if ((!deluge::gui::ui::menuCurrent() || inNoteOrNoteRowEditor) && !deluge::gui::ui::drumSelectionFrozen()) {

			kit->select_drum(drum);
			drumSelectionChanged = true;
		}
	}

	if (shouldRedrawStuff) {
		// make sure the clip we're displaying actually belongs to this kit
		// if you selected a clip and then sent a midi note to a kit that is part of a different clip, well
		// we don't need to do anything here because we're in a different clip.
		// Note: don't gate on the kit's *active* clip - when editing a clip that isn't the one currently
		// playing, the displayed clip still needs its sidebar redrawn so stale audition squares clear (#2897).
		if (clip->output == kit) {
			// let's make sure that that the output type for that clip is a kit
			//(if for some strange reason you changed the drum selection for a hibernated instrument...)
			if (clip->output->type == OutputType::KIT) {
				// are we currently in the instrument clip UI?
				// if yes, we may need to refresh it (main pads and / or sidebar)
				if (currentUI == &instrumentClipView || automation_current() || currentUI == &keyboardScreen
				    || inNoteOrNoteRowEditor) {
					bool affectEntire = ((InstrumentClip*)clip)->affectEntire;

					// don't reset mod controllable when affect entire is enabled because mod controllable is
					// unchanged
					//(you can't control the newly selected row's model stack with gold encoders when affect entire
					// is
					// enabled) no need to potentially send midi follow feedback either because context hasn't
					// changed
					if (!affectEntire && drumSelectionChanged) {
						// reset mod controllable stack / send midi feedback
						// redraw mod (gold) encoder led indicators
						view.setActiveModControllableTimelineCounter(clip, shouldSendMidiFeedback);
					}

					// if in automation clip view with affect entire disabled
					// redraw main pads (go back to overview) + sidebar
					if (automation_current() && !affectEntire && drumSelectionChanged) {
						if (!automation_notes_root()) {
							deluge::gui::shell_host::automation_params_drum_changed();
						}
						uiNeedsRendering(getRootUI());
					}
					// if in instrument clip view
					// or automation clip view (with affect entire enabled)
					// or just auditioning the same drum selection
					// redraw sidebar
					else if (currentUI != &keyboardScreen) {
						renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
					}
				}
				else if (getRootUI() != &keyboardScreen) {
					// Some other top-level view currently, don't overwrite the knobs' owner but do
					// request rendering
					renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
				}
			}
		}
	}
}

ActionResult InstrumentClipView::auditionPadAction(int32_t velocity, int32_t yDisplay, bool shiftButtonDown) {
	exitUIMode(UI_MODE_DRAGGING_KIT_NOTEROW);
	if (note_edit::row_edited() && !velocity) {
		actionLogger.closeAction(ActionType::NOTE_NUDGE);
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	bool clipIsActiveOnInstrument = makeCurrentClipActiveOnInstrumentIfPossible(modelStack);

	Instrument* instrument = getCurrentInstrument();

	bool isKit = (instrument->type == OutputType::KIT);

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(getCurrentClip());
	ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip =
	    getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, modelStackWithTimelineCounter);

	Drum* drum = nullptr;

	// If Kit...
	if (isKit) {
		drum = getAuditionedDrum(velocity, yDisplay, shiftButtonDown, instrument, modelStackWithTimelineCounter,
		                         modelStackWithNoteRowOnCurrentClip);
		if (drum == nullptr) {
			return ActionResult::DEALT_WITH;
			; // don't continue auditioning if drum is null
		}
	}

	// Or if synth
	else if (instrument->type == OutputType::SYNTH) {
		potentiallyUpdateMultiRangeMenu(velocity, yDisplay, instrument);
	}

	potentiallyRecordAuditionPadAction(clipIsActiveOnInstrument, velocity, yDisplay, instrument, isKit,
	                                   modelStackWithTimelineCounter, modelStackWithNoteRowOnCurrentClip, drum);

	NoteRow* noteRowOnActiveClip = getNoteRowOnActiveClip(yDisplay, instrument, clipIsActiveOnInstrument,
	                                                      modelStackWithNoteRowOnCurrentClip, drum);

	bool doRender = true;

	// If note on...
	if (velocity != 0) {
		doRender = startAuditioningRow(velocity, yDisplay, shiftButtonDown, isKit, noteRowOnActiveClip, drum);
	}

	// Or if auditioning this NoteRow just finished...
	else {
		finishAuditioningRow(yDisplay, modelStackWithNoteRowOnCurrentClip, noteRowOnActiveClip);
	}

	if (doRender) {
		renderingNeededRegardlessOfUI(0, 1 << yDisplay);
	}

	// This has to happen after setSelectedDrum is called, cos that resets LEDs
	if (!clipIsActiveOnInstrument && velocity) {
		indicator_leds::indicateAlertOnLed(IndicatorLED::SESSION_VIEW);
	}

	return ActionResult::DEALT_WITH;
}

void InstrumentClipView::potentiallyRecordAuditionPadAction(
    bool clipIsActiveOnInstrument, int32_t velocity, int32_t yDisplay, Instrument* instrument, bool isKit,
    ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
    ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip, Drum* drum) {
	// Recording - only allowed if currentClip is activeClip
	if (clipIsActiveOnInstrument && playbackHandler.shouldRecordNotesNow()
	    && currentSong->isClipActive(getCurrentClip()) && getCurrentClip()->armedForRecording) {

		// Note-on
		if (velocity != 0) {

			// If count-in is on, we only got here if it's very nearly finished, so pre-empt that note.
			// This is basic. For MIDI input, we do this in a couple more cases - see noteMessageReceived()
			// in MelodicInstrument and Kit
			if (isUIModeActive(UI_MODE_RECORD_COUNT_IN)) {
				recordNoteOnEarly(velocity, yDisplay, instrument, isKit, modelStackWithNoteRowOnCurrentClip, drum);
			}
			else {
				recordNoteOn(velocity, yDisplay, instrument, modelStackWithTimelineCounter,
				             modelStackWithNoteRowOnCurrentClip);
			}
		}

		// Note-off
		else {
			recordNoteOff(yDisplay, modelStackWithNoteRowOnCurrentClip);
		}
	}
}

// sub-function of AuditionPadAction
// if we're in a kit clip, get the drum that were trying to audition
Drum* InstrumentClipView::getAuditionedDrum(int32_t velocity, int32_t yDisplay, bool shiftButtonDown,
                                            Instrument* instrument,
                                            ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                            ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip) {
	bool doRender = false;

	Drum* drum = nullptr;

	// if NoteRow exists, get drum assigned to it
	if (modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {
		drum = modelStackWithNoteRowOnCurrentClip->getNoteRow()->drum;
	}

	// If drum or noterow doesn't exist here, we'll see about creating one
	if (drum == nullptr) {
		// But not if we're actually not on this screen
		if (getCurrentUI() != this) {
			return drum;
		}

		// Press-down
		if (velocity != 0) {

			setSelectedDrum(nullptr);

			if (currentUIMode == UI_MODE_NONE) {
				currentUIMode = UI_MODE_ADDING_DRUM_NOTEROW;
				fileBrowserShouldNotPreview = shiftButtonDown;

				drumForNewNoteRow = nullptr; //(Drum*)0xFFFFFFFF;
				// newDrumOptionSelected = true;
				drawDrumName(drumForNewNoteRow);

				// Remember what NoteRow was pressed - and limit to being no further than 1 above or 1 below the
				// existing NoteRows
				yDisplayOfNewNoteRow = yDisplay;
				yDisplayOfNewNoteRow =
				    std::max((int32_t)yDisplayOfNewNoteRow, (int32_t)-1 - getCurrentInstrumentClip()->yScroll);
				int32_t maximum = getCurrentInstrumentClip()->getNumNoteRows() - getCurrentInstrumentClip()->yScroll;
				yDisplayOfNewNoteRow = std::min((int32_t)yDisplayOfNewNoteRow, maximum);

				doRender = true;
			}
		}

		// Press-up
		else {
			if (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW) {
				currentUIMode = UI_MODE_NONE;

				// If the user didn't select "none"...
				if (drumForNewNoteRow) {

					// Make a new NoteRow
					int32_t noteRowIndex;
					NoteRow* newNoteRow = getOrCreateEmptyNoteRowForKit(modelStackWithTimelineCounter,
					                                                    yDisplayOfNewNoteRow, &noteRowIndex);
					if (newNoteRow) {
						// uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);

						ModelStackWithNoteRow* modelStackWithNoteRow =
						    modelStackWithTimelineCounter->addNoteRow(noteRowIndex, newNoteRow);
						newNoteRow->setDrum(drumForNewNoteRow, (Kit*)instrument, modelStackWithNoteRow);
						AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
					}
				}
				deluge::hid::display::OLED::removePopup();
				doRender = true;
			}
		}
	}

	if (doRender) {
		uiNeedsRendering(this, 0, 1 << yDisplayOfNewNoteRow);
	}

	return drum;
}

// sub-function of AuditionPadAction
// record note on early if count in is on
void InstrumentClipView::recordNoteOnEarly(int32_t velocity, int32_t yDisplay, Instrument* instrument, bool isKit,
                                           ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip, Drum* drum) {
	if (isKit) {
		if (drum) {
			drum->recordNoteOnEarly((velocity == USE_DEFAULT_VELOCITY) ? instrument->defaultVelocity : velocity,
			                        getCurrentInstrumentClip()->allowNoteTails(modelStackWithNoteRowOnCurrentClip));
		}
	}
	else {
		// NoteRow is allowed to be NULL in this case.
		int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
		static_cast<MelodicInstrument*>(instrument)->earlyNotes[yNote] = {
		    .velocity =
		        (velocity == USE_DEFAULT_VELOCITY) ? instrument->defaultVelocity : static_cast<uint8_t>(velocity),
		    .still_active = getCurrentInstrumentClip()->allowNoteTails(modelStackWithNoteRowOnCurrentClip),
		};
	}
}

// sub-function of AuditionPadAction
// if count in is not on, record note on as per usual
void InstrumentClipView::recordNoteOn(int32_t velocity, int32_t yDisplay, Instrument* instrument,
                                      ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
                                      ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip) {

	// May need to create NoteRow if there wasn't one previously
	if (!modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {

		modelStackWithNoteRowOnCurrentClip = createNoteRowForYDisplay(modelStackWithTimelineCounter, yDisplay);
	}

	if (modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {
		getCurrentInstrumentClip()->recordNoteOn(modelStackWithNoteRowOnCurrentClip, (velocity == USE_DEFAULT_VELOCITY)
		                                                                                 ? instrument->defaultVelocity
		                                                                                 : velocity);
		if (!(currentUIMode & UI_MODE_HORIZONTAL_SCROLL)) { // What about zoom too?
			uiNeedsRendering(getRootUI(), 1 << yDisplay, 0);
		}
	}
}

// sub-function of AuditionPadAction
// if recording is on, make sure to record note off so that you can end tails
void InstrumentClipView::recordNoteOff(int32_t yDisplay, ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip) {
	if (modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull()) {
		getCurrentInstrumentClip()->recordNoteOff(modelStackWithNoteRowOnCurrentClip);
		if (!(currentUIMode & UI_MODE_HORIZONTAL_SCROLL)) { // What about zoom too?
			uiNeedsRendering(getRootUI(), 1 << yDisplay, 0);
		}
	}
}

// sub-function of AuditionPadAction
// if you're in a multi range menu, you can use audition pads to set the note range
void InstrumentClipView::potentiallyUpdateMultiRangeMenu(int32_t velocity, int32_t yDisplay, Instrument* instrument) {
	if (velocity != 0) {
		if (deluge::gui::ui::rangePickerOpen()) {
			deluge::gui::ui::changeRangeForNote(getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong)
			                                    + ((SoundInstrument*)instrument)->getTranspose());
		}
	}
}

// sub-function of AuditionPadAction
// get the note row that we're auditioning
NoteRow* InstrumentClipView::getNoteRowOnActiveClip(int32_t yDisplay, Instrument* instrument,
                                                    bool clipIsActiveOnInstrument,
                                                    ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip,
                                                    Drum* drum) {
	NoteRow* noteRowOnActiveClip = nullptr;

	if (clipIsActiveOnInstrument) {
		noteRowOnActiveClip = modelStackWithNoteRowOnCurrentClip->getNoteRowAllowNull();
	}

	else {
		// Kit
		if (instrument->type == OutputType::KIT) {
			noteRowOnActiveClip = ((InstrumentClip*)instrument->getActiveClip())->getNoteRowForDrum(drum);
		}

		// Non-kit
		else {
			int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
			noteRowOnActiveClip = ((InstrumentClip*)instrument->getActiveClip())->getNoteRowForYNote(yNote);
		}
	}
	return noteRowOnActiveClip;
}

// sub-function of AuditionPadAction
// get the velocity that should be used to sound the audition pad of the note row selected
int32_t InstrumentClipView::getVelocityToSound(int32_t velocity) {
	int32_t velocityToSound = velocity;
	if (velocityToSound == USE_DEFAULT_VELOCITY) {
		velocityToSound = getCurrentInstrument()->defaultVelocity;
	}
	return velocityToSound;
}

// sub-function of AuditionPadAction
// audition pad is pressed, we'll either do a silent audition or non-silent audition
bool InstrumentClipView::startAuditioningRow(int32_t velocity, int32_t yDisplay, bool shiftButtonDown, bool isKit,
                                             NoteRow* noteRowOnActiveClip, Drum* drum, bool displayNoteCode) {
	bool doSilentAudition = false;

	int32_t velocityToSound = getVelocityToSound(velocity);

	// Held even for a "silent" audition, so the pad lights up etc. The row is selected now; the caller's change test
	// reads the row selected before.
	const bool selected_row_changed = selected_row_y() != yDisplay;
	hold_display_row(yDisplay, RowHold::AUDITION);

	if (noteRowOnActiveClip != nullptr) {
		// Ensure our auditioning doesn't override a note playing in the sequence
		if (playbackHandler.isEitherClockActive() && noteRowOnActiveClip->sequenced) {
			doSilentAudition = true;
		}
	}

	// if we aren't auditioning silently due to sequenced notes, check if we should be auditioning silently
	// because of shortcut presses (shift or euclidean)
	if (!doSilentAudition) {
		// If won't be actually sounding Instrument...
		if (shiftButtonDown || Buttons::isButtonPressed(deluge::hid::button::Y_ENC)) {
			fileBrowserShouldNotPreview = true;

			doSilentAudition = true;
		}
		else {
			if (!note_edit::silent()) {
				fileBrowserShouldNotPreview = false;

				sendAuditionNote(true, yDisplay, velocityToSound, 0);

				note_edit::set_row_velocity(yDisplay, static_cast<uint8_t>(velocityToSound));
			}
		}
	}

	// if we are auditioning silently
	if (doSilentAudition) {
		note_edit::set_silent(true);
		reassessAllAuditionStatus();
	}

	// If wasn't already auditioning... (the session cleared `row_edited` as the first audition of the hold began)
	if (!isUIModeActive(UI_MODE_AUDITIONING)) {
		note_edit::unblock_turns(note_edit::Axis::VERTICAL);
		note_edit::unblock_turns(note_edit::Axis::HORIZONTAL);
		enterUIMode(UI_MODE_AUDITIONING);
	}

	if (displayNoteCode) {
		drawNoteCode(yDisplay);
	}

	// are we in a synth / midi / cv clip
	// and have we changed our note row selection
	if (!isKit && selected_row_changed) {
		potentiallyRefreshNoteRowMenu();
	}

	// Begin resampling / output-recording
	if (Buttons::isButtonPressed(deluge::hid::button::RECORD)
	    && AudioEngine::foregroundRecordingSource() == AudioInputChannel::NONE) {
		deluge::recording::beginOutputRecording();
		Buttons::recordButtonPressUsedUp = true;
	}

	if (isKit) {
		setSelectedDrum(drum);
	}

	if (displayNoteCode) {
		drawNoteCode(yDisplay);
	}

	return !isKit; // No need to redraw any squares in kit, because setSelectedDrum() has done it
}

// sub-function of AuditionPadAction
// if you're in the sequence direction menu,
// pressing audition pad will change the note row selected in the menu
void InstrumentClipView::potentiallyRefreshNoteRowMenu() {
	if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
		// See `gui/ui/shell_note_mode.h`. `soundEditor.selectedNoteRow` needs no port here: its
		// one caller passes only a non-kit clip, and under the note-row editor on a non-kit clip the latch
		// is always true (`ui/scenes/menu/bindings.cpp`'s note on `note_row_bridge_direction`); the note
		// editor's tree has no Play Direction item, so the test below is false there.
		if (deluge::gui::ui::noteModeCurrentMenuItemIs(deluge::gui::ui::NoteModeMenuItem::SequenceDirection)) {
			deluge::gui::ui::noteModeReadValueAgain();
		}
	}
	else if (deluge::gui::ui::portedMenuOnAuditionedRowDirection()) {
		deluge::gui::ui::noteModeReadValueAgain();
	}
}

// sub-function of AuditionPadAction
// pad is released, end previous audition pad press
void InstrumentClipView::finishAuditioningRow(int32_t yDisplay, ModelStackWithNoteRow* modelStack,
                                              NoteRow* noteRowOnActiveClip, bool changeRowSelection) {
	if (note_edit::row_auditioned(yDisplay)) {
		bool auditionNoteWasSounding = note_edit::row_velocity(yDisplay).has_value();
		note_edit::audition_release(yDisplay);
		note_edit::set_row_velocity(yDisplay, std::nullopt);

		// Stop the note sounding - but only if we previously auditioned the note
		// and only if a sequenced note isn't in fact being played here.
		// Or if it's drone note, end auditioning to transfer the note's sustain to the sequencer
		if (auditionNoteWasSounding
		    && (!noteRowOnActiveClip || !noteRowOnActiveClip->sequenced
		        || noteRowOnActiveClip->isDroning(modelStack->getLoopLength()))) {
			sendAuditionNote(false, yDisplay, 64, 0);
		}
	}
	display->cancelPopup(); // In case euclidean stuff was being edited etc
	someAuditioningHasEnded(changeRowSelection);
	actionLogger.closeAction(ActionType::EUCLIDEAN_NUM_EVENTS_EDIT);
	actionLogger.closeAction(ActionType::NOTEROW_ROTATE);
}

void InstrumentClipView::cancelAllAuditioning() {
	if (isUIModeActive(UI_MODE_AUDITIONING)) {
		note_edit::end_auditions();
		reassessAllAuditionStatus();
		exitUIMode(UI_MODE_AUDITIONING);
		uiNeedsRendering(this, 0, 0xFFFFFFFF);
	}
}

SoundDrum* InstrumentClipView::createDrumForRow(ModelStackWithNoteRow* modelStack, bool doRecording) {
	char const* prefix;
	std::string soundName;

	if (doRecording) {
		prefix = "TEM"; // Means "temp". Actual "REC" name is set in audioRecorder
	}
	else {
		prefix = "U";
	}

	soundName = prefix;

	// safe since we can't get here without being in a kit
	Kit* kit = getCurrentKit();

	Error error = kit->makeDrumNameUnique(&soundName, 1);
	if (error != Error::NONE) {
doDisplayError:
		display->displayError(error);
		return nullptr;
	}

	void* memory = deluge::memory::alloc_fast(sizeof(SoundDrum));
	if (!memory) {
		error = Error::INSUFFICIENT_RAM;
		goto doDisplayError;
	}

	ParamManagerForTimeline paramManager;
	error = paramManager.setupWithPatching();
	if (error != Error::NONE) {
		delugeDealloc(memory);
		goto doDisplayError;
	}

	Sound::initParams(&paramManager);
	SoundDrum* newDrum = new (memory) SoundDrum();
	newDrum->setupAsSample(&paramManager);

	modelStack->song->live.param_backup.backUp(newDrum, modelStack->song->getCurrentClip(), &paramManager, true);

	newDrum->nameIsDiscardable = true;

	kit->addDrum(newDrum);
	// Name after addDrum binds the DocDrum (setName writes the model, which requires binding).
	deluge::edits::laneSettingFor(*newDrum, "name",
	                              deluge::serialization::Value::makeScalar(std::string{soundName.c_str()}));
	modelStack->getNoteRow()->setDrum(newDrum, kit,
	                                  modelStack); // Sets noteRow->paramManager to newDrum->backedUpParamManager

	kit->beenEdited();

	return newDrum;
}

void InstrumentClipView::enterDrumCreator(ModelStackWithNoteRow* modelStack, bool doRecording) {

	D_PRINTLN("enterDrumCreator");

	SoundDrum* newDrum = createDrumForRow(modelStack, doRecording);
	if (newDrum == nullptr) {
		return;
	}

	setSelectedDrum(newDrum); // Does this really need to render?

	// This operation targets the new drum, even if a previous grid-pad action left
	// the editor configured for kit-global FX while Affect Entire was enabled.
	deluge::gui::ui::clearMenuKitGlobalFx();

	// Site 14 of `gui/ui/menu_entry.cpp`'s table. The ported browser, or for a take the ported recorder, opens on
	// the new drum (`gui/ui/shell_drum_creator.h`). A guest that refuses to open says `setup()`'s refusal, and the new
	// drum stays in the kit as an ordinary empty drum.
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (!(doRecording ? deluge::gui::ui::openShellDrumRecorder(clip)
	                  : deluge::gui::ui::openShellDrumCreator(clip, newDrum))) {
		display->displayError(Error::UNSPECIFIED);
	}
}

void InstrumentClipView::deleteDrum(SoundDrum* drum) {

	// The row that played the drum plays the kit's first drum no row plays (and goes when that leaves it empty and
	// silent, the clip keeping a row), then the kit row goes and its drum is let go of. Not undoable (the caller's
	// deleteAllLogs clears the undo history): each applied with no step, which lets go of the drum at once.
	Kit* kit = getCurrentKit();
	InstrumentClip* clip = getCurrentInstrumentClip();
	if (kit == nullptr || clip == nullptr || !kit->id() || !drum->id()) {
		return;
	}
	deluge::edits::Context kitCtx{*currentSong, currentSong->project};
	const deluge::project::ClipId clipId{clip->id()};
	int32_t noteRowIndex = 0;
	if (NoteRow* noteRow = clip->getNoteRowForDrum(drum, &noteRowIndex); noteRow != nullptr && noteRow->row_id()) {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		noteRow->stopCurrentlyPlayingNote(modelStack->addNoteRow(noteRowIndex, noteRow));
		const deluge::project::NoteRowId rowId = *noteRow->row_id();
		Drum* next = kit->getFirstUnassignedDrum(clip);
		const std::optional<deluge::project::KitRowId> nextRow =
		    next != nullptr && next->id() ? std::optional{deluge::project::KitRowId{*next->id()}} : std::nullopt;
		deluge::edits::SetNoteRowKitRow relink{clipId, rowId, nextRow};
		(void)deluge::edits::apply(kitCtx, relink, nullptr);
		if (noteRow->drum == nullptr && noteRow->hasNoNotes() && clip->getNumNoteRows() > 1) {
			if (noteRowIndex == 0) {
				clip->yScroll--;
			}
			deluge::edits::RemoveNoteRow removeRow{clipId, rowId};
			(void)deluge::edits::apply(kitCtx, removeRow, nullptr);
		}
	}
	deluge::edits::RemoveKitRow removeEdit{deluge::project::TrackId{*kit->id()},
	                                       deluge::project::KitRowId{*drum->id()}};
	(void)deluge::edits::apply(kitCtx, removeEdit, nullptr);

	// We should repopulateNoteRowsOnscreen() and everything, but this will only be called just before the UI
	// sessions starts again anyway
}

void InstrumentClipView::someAuditioningHasEnded(bool recalculateLastAuditionedNoteOnScreen) {
	// Try to find another auditioned NoteRow so we can show its name etc
	int32_t i;
	for (i = 0; i < kDisplayHeight; i++) {
		if (note_edit::row_auditioned(i)) {
			// Show this note's noteCode, if the noteCode we were showing before is the note we just stopped
			// auditioning
			if (recalculateLastAuditionedNoteOnScreen) {
				drawNoteCode(i);
				select_display_row(i);
			}
			break;
		}
	}

	// Or, if all auditioning now finished...
	if (i == kDisplayHeight) {
		exitUIMode(UI_MODE_AUDITIONING);
		note_edit::set_silent(false);

		// check that you're not in automation instrument clip view and holding an automation pad down
		// if not, clear popup's / re-draw screen
		if (!(automation_current() && isUIModeActive(UI_MODE_NOTES_PRESSED))) {
			deluge::hid::display::OLED::removePopup();
		}
	}
}

void InstrumentClipView::drawNoteCode(uint8_t yDisplay) {
	// Might not want to actually do this...
	if (!getCurrentUI()->toClipMinder()) {
		return;
	}

	if (getCurrentOutputType() != OutputType::KIT) {
		drawActualNoteCode(getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong));
	}
	else {
		InstrumentClip* clip = getCurrentInstrumentClip();
		Kit* thisKit = (Kit*)clip->output;
		if (thisKit->selected_drum() != nullptr) {
			drawDrumName(thisKit->selected_drum());
		}
	}
}

void InstrumentClipView::drawDrumName(Drum* drum, bool justPopUp) {
	std::string drumName;
	if (drum != nullptr) {
		drumName = drum->getDrumName();
	}
	else {
		drumName = "NONE";
	}

	display->popupText(drumName.c_str());

	if (drum && drum->type != DrumType::SOUND) {
		if (drum->type == DrumType::MIDI) {
			indicator_leds::blinkLed(IndicatorLED::MIDI, 1, 1);
		}
		else if (drum->type == DrumType::GATE) {
			indicator_leds::blinkLed(IndicatorLED::CV, 1, 1);
		}
	}
}

int32_t InstrumentClipView::setupForEnteringScaleMode(int32_t newRootNote, int32_t yDisplay) {
	// Having got to this function, we have recently calculated the default root note

	uiTimerManager.unsetTimer(TimerName::DEFAULT_ROOT_NOTE);
	int32_t scrollAdjust = 0;
	uint8_t pinAnimationToYDisplay;
	uint8_t pinAnimationToYNote;

	// If user manually selected what root note they want, then we've got it easy!
	if (newRootNote != 2147483647) {
		pinAnimationToYDisplay = yDisplay;
		// This is needed in case we're coming from Keyboard Screen
		pinAnimationToYNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
	}

	// Otherwise, go with the previously calculated default root note
	else {
		newRootNote = defaultRootNote;

		// If there's a root-note (or its octave) currently onscreen, pin animation to that
		for (int32_t i = 0; i < kDisplayHeight; i++) {
			int32_t thisNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(i, currentSong);
			if (isSameNote(newRootNote, thisNote)) {
				pinAnimationToYDisplay = i;
				pinAnimationToYNote = thisNote;
				goto doneLookingForRootNoteOnScreen;
			}
		}

		// Or if there wasn't an instance of the root note onscreen..
		pinAnimationToYDisplay = 2;
		pinAnimationToYNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(pinAnimationToYDisplay, currentSong);
	}

doneLookingForRootNoteOnScreen:

	// Into scale mode, keeping the song's scale whenever the clip's notes fit it: one undo step
	(void)deluge::edits::change_scale(
	    *currentSong, deluge::edits::scale::EnterScaleMode{.clip = {.clip_id = getCurrentInstrumentClip()->id()},
	                                                       .root = static_cast<int16_t>(newRootNote)});

	int32_t yVisual = getCurrentInstrumentClip()->getYVisualFromYNote(pinAnimationToYNote, currentSong);

	int32_t newScroll = yVisual - pinAnimationToYDisplay;

	getCurrentInstrumentClip()->deleteOldDrumNames();

	return newScroll;
}

void InstrumentClipView::enterScaleMode(uint8_t yDisplay) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	if (clip->output->type == OutputType::MIDI_OUT
	    && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
	    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
		display->displayPopup(deluge::l10n::get(deluge::l10n::String::STRING_FOR_CANT_ENTER_SCALE));
		return;
	}

	int32_t newRootNote;
	if (yDisplay == 255) {
		newRootNote = 2147483647;
	}
	else {
		newRootNote = clip->getYNoteFromYDisplay(yDisplay, currentSong);
	}

	int32_t newScroll = setupForEnteringScaleMode(newRootNote, yDisplay);

	UI* currentUI = getCurrentUI();

	// don't do animation if called from another view (e.g. automation view)
	if (currentUI == this) {
		// See which NoteRows need to animate
		PadLEDs::numAnimatedRows = 0;
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			NoteRow* thisNoteRow = &clip->noteRows[i];
			int32_t yVisualTo = clip->getYVisualFromYNote(thisNoteRow->y(), currentSong);
			int32_t yDisplayTo = yVisualTo - newScroll;
			int32_t yDisplayFrom = thisNoteRow->y() - clip->yScroll;

			// If this NoteRow is going to end up on-screen or come from on-screen...
			if ((yDisplayTo >= 0 && yDisplayTo < kDisplayHeight)
			    || (yDisplayFrom >= 0 && yDisplayFrom < kDisplayHeight)) {

				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(thisNoteRow->y(), thisNoteRow);

				PadLEDs::animatedRowGoingTo[PadLEDs::numAnimatedRows] = yDisplayTo;
				PadLEDs::animatedRowGoingFrom[PadLEDs::numAnimatedRows] = yDisplayFrom;
				RGB mainColour = clip->getMainColourFromY(thisNoteRow->y(), thisNoteRow->getColourOffset(clip));
				RGB tailColour = mainColour.forTail();
				RGB blurColour = mainColour.forBlur();

				thisNoteRow->renderRow(
				    this, mainColour, tailColour, blurColour, PadLEDs::imageStore[PadLEDs::numAnimatedRows],
				    PadLEDs::occupancyMaskStore[PadLEDs::numAnimatedRows], true, modelStackWithNoteRow->getLoopLength(),
				    clip->allowNoteTails(modelStackWithNoteRow), kDisplayWidth,
				    currentSong->persistentView.xScroll[NAVIGATION_CLIP],
				    currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
				drawMuteSquare(thisNoteRow, PadLEDs::imageStore[PadLEDs::numAnimatedRows],
				               PadLEDs::occupancyMaskStore[PadLEDs::numAnimatedRows]);
				PadLEDs::numAnimatedRows++;
				if (PadLEDs::numAnimatedRows >= kMaxNumAnimatedRows) {
					break;
				}
			}
		}

		PadLEDs::setupInstrumentClipCollapseAnimation(false);
	}

	clip->yScroll = newScroll;

	currentSong->displayCurrentRootNoteAndScaleName();

	// And tidy up
	recalculateColours();
	setLedStates();

	// don't do animation if called from another view (e.g. automation view)
	if (currentUI == this) {
		currentUIMode = UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING;
		PadLEDs::recordTransitionBegin(kNoteRowCollapseSpeed);
		PadLEDs::renderNoteRowExpandOrCollapse();
	}

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_ENTER_SCALE_MODE);
}

int32_t InstrumentClipView::setupForExitingScaleMode() {

	int32_t scrollAdjust;
	// See if there's a root note onscreen
	bool foundRootNoteOnScreen = false;
	for (int32_t i = 0; i < kDisplayHeight; i++) {
		int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(i, currentSong);
		if (isSameNote(currentSong->project.scale.key.rootNote, yNote)) {
			scrollAdjust = yNote - i - getCurrentInstrumentClip()->yScroll;
			foundRootNoteOnScreen = true;
			break;
		}
	}

	// Or if there wasn't an instance of the root note onscreen..
	if (!foundRootNoteOnScreen) {
		scrollAdjust =
		    getCurrentInstrumentClip()->getYNoteFromYVisual(getCurrentInstrumentClip()->yScroll + 1, currentSong) - 1
		    - getCurrentInstrumentClip()->yScroll;
	}

	getCurrentInstrumentClip()->inScaleMode = false;

	getCurrentInstrumentClip()->deleteOldDrumNames();

	return scrollAdjust;
}

void InstrumentClipView::exitScaleMode() {

	int32_t scrollAdjust = setupForExitingScaleMode();

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	UI* currentUI = getCurrentUI();
	// don't do animation if called from another view (e.g. automation view)
	if (currentUI == this) {
		// See which NoteRows need to animate
		PadLEDs::numAnimatedRows = 0;
		for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
			NoteRow* thisNoteRow = &clip->noteRows[i];
			int32_t yDisplayTo = thisNoteRow->y() - (clip->yScroll + scrollAdjust);
			clip->inScaleMode = true;
			int32_t yDisplayFrom = clip->getYVisualFromYNote(thisNoteRow->y(), currentSong) - clip->yScroll;
			clip->inScaleMode = false;

			// If this NoteRow is going to end up on-screen or come from on-screen...
			if ((yDisplayTo >= 0 && yDisplayTo < kDisplayHeight)
			    || (yDisplayFrom >= 0 && yDisplayFrom < kDisplayHeight)) {
				PadLEDs::animatedRowGoingTo[PadLEDs::numAnimatedRows] = yDisplayTo;
				PadLEDs::animatedRowGoingFrom[PadLEDs::numAnimatedRows] = yDisplayFrom;
				RGB mainColour = clip->getMainColourFromY(thisNoteRow->y(), thisNoteRow->getColourOffset(clip));
				RGB tailColour = mainColour.forTail();
				RGB blurColour = mainColour.forBlur();

				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(thisNoteRow->y(), thisNoteRow);

				thisNoteRow->renderRow(
				    this, mainColour, tailColour, blurColour, PadLEDs::imageStore[PadLEDs::numAnimatedRows],
				    PadLEDs::occupancyMaskStore[PadLEDs::numAnimatedRows], true, modelStackWithNoteRow->getLoopLength(),
				    clip->allowNoteTails(modelStackWithNoteRow), kDisplayWidth,
				    currentSong->persistentView.xScroll[NAVIGATION_CLIP],
				    currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
				drawMuteSquare(thisNoteRow, PadLEDs::imageStore[PadLEDs::numAnimatedRows],
				               PadLEDs::occupancyMaskStore[PadLEDs::numAnimatedRows]);
				PadLEDs::numAnimatedRows++;
				if (PadLEDs::numAnimatedRows >= kMaxNumAnimatedRows) {
					break;
				}
			}
		}
	}

	clip->yScroll += scrollAdjust;

	recalculateColours();
	setLedStates();

	// don't do animation if called from another view (e.g. automation view)
	if (currentUI == this) {
		PadLEDs::setupInstrumentClipCollapseAnimation(false);
		currentUIMode = UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING;
		PadLEDs::recordTransitionBegin(kNoteRowCollapseSpeed);
		PadLEDs::renderNoteRowExpandOrCollapse();
	}

	// Hook point for specificMidiDevice
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_EXIT_SCALE_MODE);
}

// If called from KeyboardScreen, the newRootNote won't correspond to the yDisplay, and that's ok
void InstrumentClipView::setupChangingOfRootNote(int32_t newRootNote, int32_t yDisplay) {
	int32_t oldYVisual = getYVisualFromYDisplay(yDisplay);
	int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYVisual(oldYVisual, currentSong);
	(void)deluge::edits::change_scale(
	    *currentSong, deluge::edits::scale::ChangeRoot{.root = static_cast<int16_t>(newRootNote),
	                                                   .clip_keeping_scroll = deluge::project::ClipAddress{
	                                                       .clip_id = getCurrentInstrumentClip()->id()}});

	int32_t newYVisual = getCurrentInstrumentClip()->getYVisualFromYNote(yNote, currentSong);
	int32_t scrollChange = newYVisual - oldYVisual;
	getCurrentInstrumentClip()->yScroll += scrollChange;
}

bool InstrumentClipView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                       uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	int32_t macroColumn = kDisplayWidth;
	bool armed = false;
	for (int32_t i = 0; i < kDisplayHeight; i++) {
		if (whichRows & (1 << i)) {
			if (sessionMacroSidebarActive) {
				// Only long-press Session mode draws macro colours into the mute column.
				armed |= view.renderMacros(macroColumn, i, -1, image, occupancyMask);
			}
			else {
				drawMuteSquare(getCurrentInstrumentClip()->getNoteRowOnScreen(i, currentSong), image[i],
				               occupancyMask[i]);
			}
			drawAuditionSquare(i, image[i]);

			PadLEDs::refreshSidebarOccupancy(image[i], occupancyMask[i]);
		}
	}
	if (armed) {
		view.flashPlayEnable();
	}

	return true;
}

void InstrumentClipView::drawMuteSquare(NoteRow* thisNoteRow, RGB thisImage[], uint8_t thisOccupancyMask[]) {
	RGB& thisColour = thisImage[kDisplayWidth];
	uint8_t* thisOccupancy = &(thisOccupancyMask[kDisplayWidth]);

	// If user assigning MIDI controls and this NoteRow has a command assigned, flash pink
	if (view.midiLearnFlashOn && thisNoteRow && thisNoteRow->drum
	    && thisNoteRow->drum->muteMIDICommand.containsSomething()) {
		thisColour = colours::midi_command;
	}

	else if (thisNoteRow == nullptr || !thisNoteRow->muted()) {
		if (thisNoteRow == nullptr && getCurrentOutputType() == OutputType::KIT) {
			thisColour = colours::black;
		}
		else {
			thisColour = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_ACTIVE);
		}
	}
	else {
		thisColour = deluge::gui::padColourRGB(FlashStorage::PAD_COLOUR_MUTED);
	}

	// If user assigning MIDI controls and has this Clip selected, flash to half brightness
	if (view.midiLearnFlashOn && thisNoteRow != nullptr && view.thingPressedForMidiLearn == MidiLearn::NOTEROW_MUTE
	    && thisNoteRow->drum && &thisNoteRow->drum->muteMIDICommand == view.learnedThing) {
		thisColour = thisColour.dim();
	}

	// Keep the occupancy mask in sync with the final colour, including kit rows with no note row.
	*thisOccupancy = (thisColour == colours::black) ? 0 : 64;
}

bool InstrumentClipView::isRowAuditionedByInstrument(int32_t yDisplay) {
	if (getCurrentOutputType() == OutputType::KIT) {
		NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);
		if (!noteRow || !noteRow->drum) {
			return false;
		}
		return noteRow->drum->auditioned;
	}
	else {
		int32_t note = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
		return (((MelodicInstrument*)getCurrentOutput())->isNoteAuditioning(note));
	}
}

void InstrumentClipView::drawAuditionSquare(uint8_t yDisplay, RGB thisImage[]) {
	RGB& thisColour = thisImage[kDisplayWidth + 1];

	if (view.midiLearnFlashOn) {
		NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);

		bool midiCommandAssigned;
		if (getCurrentOutputType() == OutputType::KIT) {
			midiCommandAssigned = (noteRow && noteRow->drum && noteRow->drum->midiInput.containsSomething());
		}
		else {
			midiCommandAssigned = (((MelodicInstrument*)getCurrentOutput())->midiInput.containsSomething());
		}

		// If MIDI command already assigned...
		if (midiCommandAssigned) {
			thisColour = colours::midi_command;
		}

		// Or if not assigned but we're holding it down...
		else {
			bool holdingDown = false;
			if (view.thingPressedForMidiLearn == MidiLearn::INSTRUMENT_INPUT) {
				holdingDown = true;
			}
			else if (view.thingPressedForMidiLearn == MidiLearn::DRUM_INPUT) {
				holdingDown = (&noteRow->drum->midiInput == view.learnedThing);
			}

			if (holdingDown) {
				thisColour = rowColour[yDisplay].dim();
			}
			else {
				goto drawNormally;
			}
		}
	}

	else if (automation_notes_root() || deluge::gui::ui::noteRowEditorOpen()) {
		if (note_edit::flash_on() && yDisplay == selected_row_y()) {
			thisColour = rowColour[yDisplay].forBlur();
		}
		else {
			goto drawNormally;
		}
	}

	// If audition pad pressed...
	else if (note_edit::row_auditioned(yDisplay)
	         || (currentUIMode == UI_MODE_ADDING_DRUM_NOTEROW && yDisplay == yDisplayOfNewNoteRow)) {
		thisColour = rowColour[yDisplay];
		goto checkIfSelectingRanges;
	}

	else {
drawNormally:

		// Kit - draw "selected Drum"
		if (getCurrentOutputType() == OutputType::KIT) {
			// only turn selected drum off if we're not currently in that UI and affect entire is on
			// we turn it off when affect entire is on because the selected drum is not relevant in that context
			// e.g. if you're in the affect entire menu, you're not editing params for the selected drum
			UI* currentUI = getCurrentUI();
			bool isInstrumentClipView = (currentUI->getUIContextType() == UIType::INSTRUMENT_CLIP);
			if (!isInstrumentClipView && getAffectEntire()) {
				thisColour = colours::black;
				return;
			}

			NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);
			if (noteRow != nullptr && noteRow->drum != nullptr && noteRow->drum == getCurrentKit()->selected_drum()) {

				int32_t totalColour =
				    (uint16_t)rowColour[yDisplay][0] + rowColour[yDisplay][1] + rowColour[yDisplay][2]; // max 765

				for (int32_t colour = 0; colour < 3; colour++) {
					thisColour[colour] = ((int32_t)rowColour[yDisplay][colour] * (8421504 - 6500000)
					                      + ((int32_t)totalColour * (6500000 >> 5)))
					                     >> 23;
				}
				return;
			}
		}

		// Not kit
		else {

			if (currentUIMode == UI_MODE_SCALE_MODE_BUTTON_PRESSED) {
				if (flashDefaultRootNoteOn) {
					int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
					if (isSameNote(yNote, defaultRootNote)) {
						thisColour = rowColour[yDisplay];
						return;
					}
				}
			}
			else {

				{
					// If this is the root note, indicate
					int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
					if (isSameNote(yNote, currentSong->project.scale.key.rootNote)) {
						thisColour = rowColour[yDisplay];
					}
					else {
						thisColour = colours::black;
					}
				}

checkIfSelectingRanges:
				// If we're selecting ranges...
				if (deluge::gui::ui::rangeDependentMenuOpen()) {
					int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
					if (deluge::gui::ui::noteWithinCurrentRange(yNote)) {
						thisColour = thisColour.transform([](RGB::channel_type channel) {
							return std::clamp<uint32_t>((uint32_t)channel + 30, 0, RGB::channel_max);
						});
					}
				}

				return;
			}
		}
		thisColour = colours::black;
	}
}

void InstrumentClipView::cutAuditionedNotesToOne() {
	uint32_t whichRowsNeedReRendering = 0;

	const uint8_t selected_y = selected_row_y();
	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (yDisplay != selected_y && note_edit::row_auditioned(yDisplay)) {
			note_edit::audition_release(yDisplay);

			getCurrentInstrumentClip()->yDisplayNoLongerAuditioning(yDisplay, currentSong);

			whichRowsNeedReRendering |= (1 << yDisplay);
		}
	}
	reassessAllAuditionStatus();
	if (whichRowsNeedReRendering) {
		uiNeedsRendering(this, 0, whichRowsNeedReRendering);
	}
}

static const uint32_t verticalScrollUIModes[] = {
    UI_MODE_NOTES_PRESSED, UI_MODE_AUDITIONING, UI_MODE_RECORD_COUNT_IN, UI_MODE_DRAGGING_KIT_NOTEROW, 0,
};

ActionResult InstrumentClipView::verticalEncoderAction(int32_t offset) {

	exitedShortcutOverview = true;

	bool inNoteRowEditor = deluge::gui::ui::noteRowEditorOpen();

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// If horizontal encoder button pressed, rotate notes within octave
	if (Buttons::isButtonPressed(deluge::hid::button::X_ENC)) {
		if (getCurrentOutputType() != OutputType::KIT) {
			commandTransposeScreen(offset, Buttons::isButtonPressed(hid::button::Y_ENC));
			return ActionResult::DEALT_WITH;
		}
	}

	// If encoder button pressed
	else if (Buttons::isButtonPressed(deluge::hid::button::Y_ENC)) {
		// User may be trying to move a noteCode...
		if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
			if (const std::optional<project::RowTarget> row = note_edit::selected_row()) {
				commandEuclidean(*row, offset);
			}
		}

		// Or note repeat...
		else if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)
		         || (inNoteRowEditor && isUIModeActive(UI_MODE_NOTES_PRESSED))) {
			editNoteRepeat(offset);
		}

		// If user not wanting to move a noteCode, they want to transpose the key
		else if (!currentUIMode && getCurrentOutputType() != OutputType::KIT) {
			return commandTransposeKey(offset);
		}
	}

	// Or, if shift key is pressed
	// no colour shifting in note row editor
	else if (Buttons::isShiftButtonPressed() && !inNoteRowEditor) {
		// Holding notes in a scale-mode clip: move them by a semitone, which may take them out of the scale
		if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED) && getCurrentOutputType() != OutputType::KIT
		    && getCurrentInstrumentClip()->isScaleModeClip()) {
			nudgeHeldNotesBySemitone(offset);
		}
		else {
			commandShiftColour(offset);
		}
	}

	// If neither button is pressed, we'll do vertical scrolling
	else {
		if (isUIModeWithinRange(verticalScrollUIModes)) {
			if (!note_edit::turns_blocked(note_edit::Axis::VERTICAL)
			    || (!isUIModeActive(UI_MODE_NOTES_PRESSED) && !isUIModeActive(UI_MODE_AUDITIONING))) {
				bool draggingNoteRow = (isUIModeActive(UI_MODE_DRAGGING_KIT_NOTEROW));
				return scrollVertical(offset, draggingNoteRow, modelStack);
			}
		}
	}

	return ActionResult::DEALT_WITH;
}

void InstrumentClipView::nudgeHeldNotesBySemitone(int32_t offset) {
	offset = std::clamp<int32_t>(offset, -1, 1);
	if (offset == 0) {
		return;
	}
	InstrumentClip* clip = getCurrentInstrumentClip();
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// Every note must be able to move before anything does. A press on a square of several notes cannot move.
	std::array<deluge::music::HeldNote, kEditPadPressBufferSize> held{};
	size_t numHeld = 0;
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		const std::optional<note_edit::Press> press = note_edit::at(slot);
		if (!press) {
			continue;
		}
		if (press->blurred || !press->delete_on_scroll) {
			return;
		}
		NoteRow* sourceRow = AccidentalRows::noteRowForPress(*press);
		if (sourceRow == nullptr) {
			return;
		}
		held[numHeld++] = {.pitch = sourceRow->y(),
		                   .pos = static_cast<int32_t>(press->pos),
		                   .length = static_cast<int32_t>(press->length)};
	}
	// A note on the destination row that would overlap the moved note's start
	const auto occupied = [&](int32_t pitch, int32_t pos, int32_t /*length*/) {
		NoteRow* row = clip->getNoteRowForYNote(pitch);
		if (row == nullptr || row->notes.empty()) {
			return false;
		}
		const int32_t loopLength =
		    row->loopLengthIfIndependent() != 0 ? row->loopLengthIfIndependent() : clip->loopLength();
		int32_t iLeft = row->notes.firstAtOrAfter(pos + 1) - 1;
		const bool wrapping = iLeft == -1;
		if (wrapping) {
			iLeft = std::ssize(row->notes) - 1;
		}
		const Note& left = row->notes[iLeft];
		int32_t leftEnd = left.pos + left.length;
		if (wrapping) {
			leftEnd -= loopLength;
		}
		return leftEnd > pos;
	};
	if (!deluge::music::can_move_semitone(std::span{held.data(), numHeld}, static_cast<int8_t>(offset), occupied)) {
		return;
	}

	// Stop auditioning the old pitches
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(slot);
		    press && note_edit::row_velocity(press->y).has_value()) {
			sendAuditionNote(false, press->y, 127, 0);
			note_edit::set_row_velocity(press->y, std::nullopt);
		}
	}

	scrollVertical_grabNotesPressed(modelStack, clip);

	int32_t lastDestY = -1;
	size_t n = 0;
	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		std::optional<note_edit::Press> press = note_edit::at(slot);
		if (!press) {
			continue;
		}
		const int32_t destY = held[n++].pitch + offset;
		const bool underPad = destY == clip->getYNoteFromYDisplay(press->y, currentSong);
		press->accidental_pitch = underPad ? std::nullopt : std::optional{static_cast<int16_t>(destY)};
		note_edit::update(slot, *press);
		lastDestY = destY;
	}

	scrollVertical_placeNotesPressed(modelStack, clip, false, true);

	for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
		if (const std::optional<note_edit::Press> press = note_edit::at(slot)) {
			reassessAuditionStatus(press->y);
		}
	}
	uiNeedsRendering(this, 0xFFFFFFFF, 0);
	if (lastDestY >= 0) {
		drawActualNoteCode(lastDestY);
	}
}

ActionResult InstrumentClipView::commandTransposeKey(int32_t offset) {
	(void)transpose_key(offset);
	return ActionResult::DEALT_WITH;
}

bool InstrumentClipView::transpose_key(int32_t offset) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const bool byOctave = !Buttons::isShiftButtonPressed();
	if (deluge::edits::change_scale(*currentSong, deluge::edits::scale::NudgeRows{.clip = {.clip_id = clip->id()},
	                                                                              .direction = offset,
	                                                                              .by_octave = byOctave})
	    != Error::NONE) {
		// Out of range, so nothing changed and no undo step was made
		return false;
	}

	recalculateColours();
	uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0xFFFFFFFF);

	return true;
}

void InstrumentClipView::commandTransposeScreen(int32_t offset, bool inOctave) {
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	InstrumentClip* clip = getCurrentInstrumentClip();

	// Calculate horizontal bounds of current screen
	int32_t xScroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	uint32_t xZoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	int32_t screenStartPos = xScroll;
	int32_t screenEndPos = xScroll + (xZoom * kDisplayWidth);

	auto num_note_rows = clip->getNumNoteRows();

	// A row only moves if it has at least one note on the current screen.
	auto rowHasNoteOnScreen = [&](NoteRow* noteRow) {
		for (int32_t i = 0; i < std::ssize(noteRow->notes); i++) {
			Note* note = &noteRow->notes[i];
			if (note->pos >= screenStartPos && note->pos < screenEndPos) {
				return true;
			}
		}
		return false;
	};

	// Where a row goes. An accidental keeps its place beside the in-scale row it is displayed on, instead of snapping
	// into the scale.
	auto destYNoteFor = [&](int32_t yNote) {
		const int32_t anchor = clip->getDisplayAnchorYNote(yNote, currentSong);
		return currentSong->project.scale.key.incrementYNoteInKey(anchor, offset, inOctave, clip->inScaleMode)
		       + (yNote - anchor);
	};

	// Reject the whole transpose if it would push any note out of the playable range, matching the
	// limit that vertical scrolling and key transposition enforce. It's all-or-nothing so that the
	// intervals between the moved notes are preserved. Do this before touching anything, since the
	// collection pass below already steals MPE data.
	for (int32_t index = 0; index < num_note_rows; index++) {
		NoteRow* noteRow = &clip->noteRows[index];
		if (!noteRow || noteRow->hasNoNotes()) {
			continue;
		}
		int32_t currentYNote = noteRow->y();
		int32_t destYNote = destYNoteFor(currentYNote);
		if (destYNote == currentYNote) {
			continue;
		}
		// Rows can move in either direction regardless of `offset` - keeping within the octave wraps
		// some of them the other way - so ask about the direction this row is actually travelling.
		if (rowHasNoteOnScreen(noteRow) && !clip->isScrollWithinRange(destYNote - currentYNote, destYNote)) {
			return;
		}
	}

	// Collect all notes from visible rows that need to be moved
	struct NoteToMove {
		int32_t sourceYNote;
		int32_t destYNote;
		int32_t pos;
		int32_t length;
		uint8_t velocity;
		uint8_t lift;
		uint8_t probability;
		Iterance iterance;
		uint8_t fill;
		StolenParamNodes stolenMPE[kNumExpressionDimensions]{0};
	};

	std::vector<NoteToMove> notesToMove;
	// allocate enough to probably not need to expand if there's lots of notes
	notesToMove.reserve(100);
	// First pass: collect all notes from visible rows within screen bounds
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);

	for (int32_t index = 0; index < num_note_rows; index++) {
		NoteRow* noteRow = clip->noteRows.tryGet(index);
		ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRow->y(), noteRow);

		if (noteRow && !noteRow->hasNoNotes()) {
			int32_t currentYNote = noteRow->y();
			auto destYNote = destYNoteFor(currentYNote);
			D_PRINTLN("Moving note from row %i to %i", currentYNote, destYNote);

			// Skip if note would stay in same row
			if (destYNote == currentYNote) {
				continue;
			}

			// Collect only notes that are within the current horizontal screen position
			for (int32_t i = 0; i < std::ssize(noteRow->notes); i++) {
				Note* note = &noteRow->notes[i];

				// Check if note is within screen bounds
				if (note->pos >= screenStartPos && note->pos < screenEndPos) {
					NoteToMove ntm;
					ntm.sourceYNote = currentYNote;
					ntm.destYNote = destYNote;
					ntm.pos = note->pos;
					ntm.length = note->length;
					ntm.velocity = note->velocity;
					ntm.lift = note->lift;
					ntm.probability = note->probability;
					ntm.iterance = note->iterance;
					ntm.fill = note->fill;

					// Steal expression/MPE parameter data
					ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
					if (mpeParams) {
						int32_t distanceToNextNote = noteRow->getDistanceToNextNote(note->pos, modelStackWithNoteRow);
						int32_t loopLength = modelStackWithNoteRow->getLoopLength();
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    modelStackWithNoteRow->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);

						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							AutoParam* param = &mpeParams->params[m];
							ModelStackWithAutoParam* modelStackWithAutoParam =
							    modelStackWithParamCollection->addAutoParam(m, param);

							param->stealNodes(modelStackWithAutoParam, note->pos, distanceToNextNote, loopLength,
							                  action, &ntm.stolenMPE[m]);
						}
					}

					notesToMove.push_back(ntm);
				}
			}
		}
	}

	// Second pass: delete all source notes (from screen positions). Can't do it safely while iterating
	for (const auto& ntm : notesToMove) {
		ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowForYNote(ntm.sourceYNote, modelStack);
		NoteRow* sourceRow = modelStackWithNoteRow->getNoteRowAllowNull();
		if (sourceRow) {
			sourceRow->deleteNoteByPos(modelStackWithNoteRow, ntm.pos, action);
		}
	}

	// Third pass: add notes to destination rows
	for (auto& ntm : notesToMove) {
		// Get or create destination row
		ModelStackWithNoteRow* destModelStack = clip->getOrCreateNoteRowForYNote(ntm.destYNote, modelStack);
		if (destModelStack) {
			NoteRow* destRow = destModelStack->getNoteRowAllowNull();
			if (destRow) {
				// Use attemptNoteAdd like scrollVertical_placeNotesPressed does
				bool success = destRow->attemptNoteAdd(ntm.pos, ntm.length, ntm.velocity, ntm.probability, ntm.iterance,
				                                       ntm.fill, destModelStack, action);

				if (success) {
					// Check if there are any MPE nodes to restore
					int32_t anyActualNodes = 0;
					for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
						anyActualNodes += ntm.stolenMPE[m].num;
					}

					if (anyActualNodes) {
						// Ensure expression param set exists
						destRow->paramManager.ensureExpressionParamSetExists(false);
					}

					ParamCollectionSummary* mpeParamsSummary = destRow->paramManager.getExpressionParamSetSummary();
					ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;

					if (mpeParams) {
						ModelStackWithParamCollection* modelStackWithParamCollection =
						    destModelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(
						        mpeParams, mpeParamsSummary);

						int32_t distanceToNextNote = destRow->getDistanceToNextNote(ntm.pos, destModelStack);
						int32_t loopLength = destModelStack->getLoopLength();

						for (int32_t m = 0; m < kNumExpressionDimensions; m++) {
							AutoParam* param = &mpeParams->params[m];
							ModelStackWithAutoParam* modelStackWithAutoParam =
							    modelStackWithParamCollection->addAutoParam(m, param);

							param->insertStolenNodes(modelStackWithAutoParam, ntm.pos, distanceToNextNote, loopLength,
							                         action, &ntm.stolenMPE[m]);
						}
					}
				}
			}
		}
	}

	// insertStolenNodes() copies the nodes, so the stolen arrays are ours to free - including for any note that
	// couldn't be placed
	for (NoteToMove& ntm : notesToMove) {
		for (StolenParamNodes& stolen : ntm.stolenMPE) {
			if (stolen.num) {
				delugeDealloc(stolen.nodes);
			}
		}
	}

	recalculateColours();
	uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0xFFFFFFFF);
}

void InstrumentClipView::commandShiftColour(int32_t offset) {
	uint32_t whichRowsToRender = 0;

	// If NoteRow(s) auditioned, shift its colour (Kits only)
	if (isUIModeActive(UI_MODE_AUDITIONING)) {
		note_edit::mark_row_edited();
		if (!note_edit::turns_blocked(note_edit::Axis::VERTICAL)) {
			if (getCurrentOutputType() != OutputType::KIT) {
				goto shiftAllColour;
			}
			whichRowsToRender = shift_auditioned_row_colours(offset);
		}
	}

	// Otherwise, adjust whole colour spectrum
	else if (currentUIMode == UI_MODE_NONE) {
shiftAllColour:
		deluge::gui::shell_host::clip_edits().shift_colour({.clip_id = getCurrentInstrumentClip()->id()}, offset);
		recalculateColours();
		whichRowsToRender = 0xFFFFFFFF;
	}

	if (whichRowsToRender) {
		uiNeedsRendering(getRootUI(), whichRowsToRender, whichRowsToRender);
	}
}

uint32_t InstrumentClipView::shift_auditioned_row_colours(int32_t offset) {
	uint32_t rows = 0;
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (note_edit::row_auditioned(yDisplay)) {
			ModelStackWithNoteRow* modelStackWithNoteRow =
			    getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, modelStack);
			NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();
			if (noteRow) { // This is fine. If we were in Kit mode, we could only be auditioning if
				           // there was a NoteRow already
				noteRow->setColourOffset(noteRow->colourOffset() + offset);
				if (noteRow->colourOffset() >= 72) {
					noteRow->setColourOffset(noteRow->colourOffset() - 72);
				}
				if (noteRow->colourOffset() < 0) {
					noteRow->setColourOffset(noteRow->colourOffset() + 72);
				}
				recalculateColour(yDisplay);
				rows |= (1 << yDisplay);
			}
		}
	}
	return rows;
}

static const uint32_t noteNudgeUIModes[] = {UI_MODE_NOTES_PRESSED, UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON, 0};

ActionResult InstrumentClipView::horizontalEncoderAction(int32_t offset) {
	exitedShortcutOverview = true;
	uiNeedsRendering(this);

	// If holding down notes
	if (isUIModeActive(UI_MODE_NOTES_PRESSED)) {

		if (!Buttons::isShiftButtonPressed()) {

			// If nothing else held down, adjust velocity
			if (isUIModeActiveExclusively(UI_MODE_NOTES_PRESSED)) {
				if (!note_edit::turns_blocked(note_edit::Axis::HORIZONTAL)) {
					change_notes(note_edit::note_targets(), {.param = project::NoteParam::VELOCITY, .offset = offset});
				}
			}

			// Or, if horizontal encoder held down, nudge note
			else if (isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)
			         && isUIModeWithinRange(noteNudgeUIModes)) {
				nudgeNotes(offset);
			}
		}
		return ActionResult::DEALT_WITH;
	}

	// Auditioning but not holding down <> encoder - edit length of just one row
	else if (isUIModeActiveExclusively(UI_MODE_AUDITIONING)) {
		if (const std::optional<project::RowTarget> row = note_edit::selected_row()) {
			editNoteRowLength(*row, offset);
		}
		return ActionResult::DEALT_WITH;
	}

	// Auditioning *and* holding down <> encoder - rotate/shift just one row
	else if (isUIModeActiveExclusively(UI_MODE_AUDITIONING | UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)) {
		if (const std::optional<project::RowTarget> row = note_edit::selected_row()) {
			rotateNoteRowHorizontally(*row, offset);
		}
		return ActionResult::DEALT_WITH;
	}

	// Or, let parent deal with it
	else {
		return ClipView::horizontalEncoderAction(offset);
	}
}

void InstrumentClipView::editNoteRowLength(project::RowTarget row, int32_t offset) {
	if (!note_edit::turns_blocked(note_edit::Axis::HORIZONTAL)) {
wantToEditNoteRowLength:
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		if (ModelStackWithNoteRow* modelStackWithNoteRow = note_edit_row(modelStackMemory, row, /*create=*/true)) {
			editNoteRowLength(modelStackWithNoteRow, offset, row_display_y(row).value_or(-1));
		}
		note_edit::mark_row_edited();
	}

	// Unlike for all other cases where we protect against the user accidentally turning the encoder more after
	// releasing their press on it, for this edit-NoteRow-length action, because it's a related action, it's
	// quite likely that the user actually will want to do it after the yes-pressed-encoder-down action, which
	// is "rotate/shift notes in row". So, we have a 250ms timeout for this one.
	else if (note_edit::horizontal_quiet_for(kRowLengthAfterRotateMs)) {
		note_edit::unblock_turns(note_edit::Axis::HORIZONTAL);
		goto wantToEditNoteRowLength;
	}
}

void InstrumentClipView::rotateNoteRowHorizontally(project::RowTarget row, int32_t offset) {
	const std::optional<int32_t> y = row_display_y(row);
	if (!y.has_value()) {
		return; // a row the current clip does not hold
	}
	// A pitch with no row has nothing to rotate: no stack, and the direction shows
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* modelStackWithNoteRow = note_edit_row(modelStackMemory, row, /*create=*/false);

	rotateNoteRowHorizontally(modelStackWithNoteRow, offset, *y, true);
	// So don't accidentally shorten row after
	note_edit::block_turns(note_edit::Axis::HORIZONTAL);
	note_edit::mark_row_edited();
}

void InstrumentClipView::tempoEncoderAction(int8_t offset, bool encoderButtonPressed, bool shiftButtonPressed) {
	exitedShortcutOverview = true;
	auto quantizeType = encoderButtonPressed ? NudgeMode::QUANTIZE_ALL : NudgeMode::QUANTIZE;
	if (isUIModeActive(UI_MODE_QUANTIZE)) {
		commandQuantizeNotes(offset, quantizeType);
	}
	else if (isUIModeActive(UI_MODE_AUDITIONING)
	         && runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize)
	                == RuntimeFeatureStateToggle::On) { // quantize
		commandStartQuantize(offset, quantizeType);
	}
	else {
		playbackHandler.tempoEncoderAction(offset, encoderButtonPressed, shiftButtonPressed);
	}
}

void appendQuantizeMode(etl::istring& text, int8_t direction, NudgeMode mode) {
	switch (mode) {
	case NudgeMode::QUANTIZE:
		if (direction >= 0) {
			text.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_QUANTIZE));
		}
		else {
			text.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_HUMANIZE));
		}
		break;
	case NudgeMode::QUANTIZE_ALL:
		if (direction >= 0) {
			text.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_QUANTIZE_ALL));
		}
		else {
			text.append(deluge::l10n::get(deluge::l10n::String::STRING_FOR_HUMANIZE_ALL));
		}
		break;
	}
}

void InstrumentClipView::commandStartQuantize(int8_t offset, NudgeMode mode) {
	note_edit::set_silent(true);
	reassessAllAuditionStatus();
	enterUIMode(UI_MODE_QUANTIZE);
	quantizeAmount = 0;
	etl::string<30> text;
	appendQuantizeMode(text, offset, mode);
	display->popupText(text.c_str(), PopupType::QUANTIZE);
}

ActionResult InstrumentClipView::commandStopQuantize(int32_t y) {
	// The release goes to the view that took the press, whichever is the root now.
	const ActionResult res = deluge::gui::ui::audition_release_on(
	    note_edit::audition_owner(static_cast<uint8_t>(y)).value_or(note_edit::Surface::CLIP_GRID),
	    static_cast<uint8_t>(y));
	if (res != ActionResult::DEALT_WITH) {
		return res;
	}
	end_quantize();
	return ActionResult::DEALT_WITH;
}

void InstrumentClipView::end_quantize() {
	if (!note_edit::auditioned_count()) {
		// No pads pressed, can actually stop quantizing
		if (display->hasPopupOfType(PopupType::QUANTIZE)) {
			display->cancelPopup();
		}
		exitUIMode(UI_MODE_QUANTIZE);
	}
}

void InstrumentClipView::commandQuantizeNotes(int8_t offset, NudgeMode nudgeMode) {
	note_edit::block_turns(note_edit::Axis::HORIZONTAL);

	int32_t squareSize = getPosFromSquare(1) - getPosFromSquare(0);

	if (quantizeAmount >= kQuantizationPrecision && offset > 0) {
		return;
	}
	if (quantizeAmount <= -kQuantizationPrecision && offset < 0) {
		return;
	}
	quantizeAmount += offset;
	if (quantizeAmount >= kQuantizationPrecision) {
		quantizeAmount = kQuantizationPrecision;
	}
	if (quantizeAmount <= -kQuantizationPrecision) {
		quantizeAmount = -kQuantizationPrecision;
	}

	etl::string<24> text;
	appendQuantizeMode(text, quantizeAmount, nudgeMode);
	text.append(" ");
	deluge::string::appendInt(text, abs(quantizeAmount * 10));
	text.append("%");
	display->popupText(text.c_str(), PopupType::QUANTIZE);

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	InstrumentClip* currentClip = getCurrentInstrumentClip();

	// If the previous action was a note nudge, it was probably a previous quantization iteration. Replace it with
	// this quantization operation by first reverting it and then re-quantizing.
	Action* lastAction = actionLogger.firstAction[BEFORE];
	if (lastAction && lastAction->type == ActionType::NOTE_NUDGE && lastAction->openForAdditions) {
		actionLogger.undoJustOneConsequencePerNoteRow(modelStack->toWithSong());
	}

	// Get the action in to which we should back up the current state
	Action* action = actionLogger.getNewAction(ActionType::NOTE_NUDGE, ActionAddition::ALLOWED);
	if (action) {
		// XXX(sapphire): the old QUANTIZE_ALL code used quantizeAmount here instead, but I don't think anything
		// reads this so it's probably fine?
		action->offset = offset;
	}

	bool quantizeAll{false};
	uint32_t nRows{0};

	switch (nudgeMode) {
	case NudgeMode::QUANTIZE:
		nRows = kDisplayHeight;
		quantizeAll = false;
		break;
	case NudgeMode::QUANTIZE_ALL:
		nRows = std::ssize(currentClip->noteRows);
		quantizeAll = true;
		break;
	default:
		break;
	}

	uint32_t rowUpdateMask = 0;

	for (int32_t i = 0; i < nRows; ++i) {
		ModelStackWithNoteRow* modelStackWithNoteRow;
		NoteRow* thisNoteRow{nullptr};
		if (quantizeAll) {
			thisNoteRow = currentClip->noteRows.tryGet(i);
			if (thisNoteRow == nullptr) {
				// Note row missing
				continue;
			}
			uint32_t noteRowId = currentClip->getNoteRowId(thisNoteRow, i);
			modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, thisNoteRow);

			// If the note row being quantized is on screen, mark the row as dirty
			if (currentClip->yScroll <= thisNoteRow->y() && thisNoteRow->y() <= currentClip->yScroll + kDisplayHeight) {
				rowUpdateMask |= 1 << (thisNoteRow->y() - currentClip->yScroll);
			}
		}
		else {
			if (!note_edit::row_auditioned(i)) {
				// Do not quantize rows the user hasn't asked for
				continue;
			}
			modelStackWithNoteRow = currentClip->getNoteRowOnScreen(i, modelStack);
			if (modelStackWithNoteRow == nullptr) {
				// No note row here, no need to quantize
				continue;
			}
			thisNoteRow = modelStackWithNoteRow->getNoteRowAllowNull();
			if (thisNoteRow == nullptr) {
				continue;
			}

			// We're going to quanitize this row, so mark it dirty
			rowUpdateMask |= 1 << i;
		}

		if (thisNoteRow->hasNoNotes()) {
			// Nothing to do, no notes in this row
			continue;
		}

		if (action != nullptr) {
			action->recordNoteArrayChangeDefinitely(currentClip, modelStackWithNoteRow->noteRowId, &thisNoteRow->notes,
			                                        false);
		}

		thisNoteRow->quantize(modelStackWithNoteRow, squareSize, quantizeAmount);
	}

	// root UI in case called from automation note editor
	uiNeedsRendering(getCurrentUI(), rowUpdateMask, 0);

	if (playbackHandler.isEitherClockActive() && currentClip->isActiveOnOutput()) {
		deluge::playback::MoveSection section{"InstrumentClipView::commandQuantizeNotes"};
		currentClip->expectEvent();
		currentClip->reGetParameterAutomation(modelStack);
	}

	note_edit::mark_row_edited();
}

// Supply offset as 0 to just popup number, not change anything
void InstrumentClipView::editNoteRepeat(int32_t offset) {

	note_edit::block_turns(note_edit::Axis::VERTICAL);

	if (note_edit::count() != 1) {
		return; // Yup, you're only allowed to do this with one press at a time.
	}

	uint8_t i;
	std::optional<note_edit::Press> press;
	for (i = 0; i < note_edit::kSlots; i++) {
		press = note_edit::at(i);
		if (press) {
			break;
		}
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	InstrumentClip* currentClip = (InstrumentClip*)modelStack->getTimelineCounter();

	ModelStackWithNoteRow* modelStackWithNoteRow = AccidentalRows::noteRowForPress(*press, modelStack);

	int32_t squareStart = getPosFromSquare(press->x);
	int32_t squareWidth = getSquareWidth(press->x, modelStackWithNoteRow->getLoopLength());

	int32_t searchTerms[2];
	searchTerms[0] = squareStart;
	searchTerms[1] = squareStart + squareWidth;
	int32_t resultingIndexes[2];
	modelStackWithNoteRow->getNoteRow()->notes.searchDual(searchTerms, resultingIndexes);

	int32_t oldNumNotes = resultingIndexes[1] - resultingIndexes[0];
	int32_t newNumNotes = oldNumNotes + offset;

	// If "just displaying not editing" or unable to move any further, just display and get out
	if (!offset || newNumNotes < 1 || newNumNotes > squareWidth) {
		newNumNotes = oldNumNotes; // And just output that below without editing
	}

	else {
		press->blurred = true; // It's (probably) blurred now - better remember that.
		note_edit::update(i, *press);

		// RepeatNoteEdit covers both the secret-undo and new-action paths (offset is non-zero here).
		deluge::edits::Context noteCtx{*currentSong, currentSong->project};
		deluge::edits::RepeatNoteEdit repeatEdit{deluge::edits::noteRowAddressFor(*modelStackWithNoteRow),
		                                         offset,
		                                         squareStart,
		                                         squareWidth,
		                                         newNumNotes,
		                                         currentClip->getWrapEditLevel(),
		                                         modelStackWithNoteRow};
		deluge::edits::apply(noteCtx, repeatEdit);

		// use current UI because this might be called from automation view note editor
		uiNeedsRendering(getCurrentUI(), 0xFFFFFFFF, 0);
		currentClip->expectEvent();
	}

	char buffer[20];
	strcpy(buffer, "Note repeats: ");
	intToString(newNumNotes, buffer + strlen(buffer));
	display->popupTextTemporary(buffer);
}

// GCC doesn't like the MODEL_STACK_MAX_SIZE on the stack
#pragma GCC push
#pragma GCC diagnostic ignored "-Wstack-usage="

InstrumentClipView::NoteNudge InstrumentClipView::nudge_note(ModelStackWithNoteRow* model_stack, int32_t pos,
                                                             int32_t offset) {
	NoteRow* note_row = model_stack->getNoteRow();
	const int32_t row_length = model_stack->getLoopLength();

	int32_t new_pos = pos + offset;
	if (new_pos < 0) {
		new_pos += row_length;
	}
	else if (new_pos >= row_length) {
		new_pos -= row_length;
	}
	if (offset == 0) {
		return {.pos = new_pos};
	}

	// Before nudging across all screens, check whether a note already sits where this one would land. Nudging left
	// from the row's start compares past the last note, so it never finds one.
	int32_t n = 0;
	if (offset > 0) {
		n = new_pos == 0 ? 0 : note_row->notes.firstAtOrAfter(new_pos);
	}
	else {
		n = pos == 0 ? static_cast<int32_t>(std::ssize(note_row->notes)) : note_row->notes.firstAtOrAfter(pos) - 1;
	}
	if (const Note* note = note_row->notes.tryGet(n); note != nullptr && note->pos == new_pos) {
		return {.pos = pos}; // nothing moves
	}

	// NudgeNote nudges the notes across all screens then drags automation + MPE with them (note-row + clip level) under
	// the shared NOTE_NUDGE Action; held pads coalesce into one Action via getNewAction(NOTE_NUDGE, ALLOWED).
	// nudgeAutomation follows the flash setting, MPE always nudges. The Edit builds its own clip stack, so the caller's
	// stack stays valid after apply().
	auto* clip = static_cast<InstrumentClip*>(model_stack->getTimelineCounter());
	deluge::edits::Context note_ctx{*currentSong, currentSong->project};
	deluge::edits::NudgeNote nudge_edit{deluge::edits::noteRowAddressFor(*model_stack),
	                                    pos,
	                                    offset,
	                                    clip->getWrapEditLevel(),
	                                    /*nudgeAutomation=*/!FlashStorage::automationNudgeNote,
	                                    /*nudgeMPE=*/true,
	                                    model_stack};
	const Error error = deluge::edits::apply(note_ctx, nudge_edit);
	if (error != Error::NONE) {
		return {.pos = pos, .error = error};
	}
	return {.pos = new_pos, .moved = true};
}

// Supply offset as 0 to just popup number, not change anything
void InstrumentClipView::nudgeNotes(int32_t offset) {
	// moveRegionHorizontally (called via nudgeAutomationHorizontallyAtPos) assumes |offset| == 1 in its
	// wrap-region path, so clamp here to keep notes and automation in sync.
	offset = std::clamp(offset, (int32_t)-1, (int32_t)1);

	// if we're in note row editor and we nudge a note we're holding
	bool inNoteRowEditor = deluge::gui::ui::noteRowEditorOpen();

	note_edit::block_turns(note_edit::Axis::HORIZONTAL);

	// If just popping up number, but multiple presses, we're quite limited with what intelligible stuff we can
	// display
	if (!offset && note_edit::count() > 1) {
		return;
	}

	int32_t resultingTotalOffset = 0;

	bool foundOne = false;
	int32_t xDisplay;

	// Declare these out here so we can keep the value - we'll use this for the mod region if there was only 1 press
	int32_t newPos;
	NoteRow* noteRow;
	int32_t noteRowId;

	bool didAnySuccessfulNudging = false;

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	// safe since we can't be in instrument clip view if it's not an instrument clip
	auto currentClip = (InstrumentClip*)modelStack->song->getCurrentClip();

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter;

	// The shared NOTE_NUDGE Action is owned by the NudgeNote Edit below: the first successfully-nudged pad opens
	// it (getNewAction(NOTE_NUDGE, ALLOWED)) and the rest coalesce into it. An all-collision gesture leaves no
	// empty Action behind.

	modelStackWithTimelineCounter = modelStack->addTimelineCounter(currentClip);

	// For each note / pad held down...
	for (uint8_t i = 0; i < note_edit::kSlots; i++) {
		if (std::optional<note_edit::Press> press = note_edit::at(i)) {
			press->delete_on_release = false;

			if (offset) {
				press->blurred = true; // So it doesn't get dragged along with a vertical scroll
			}
			note_edit::update(i, *press);

			int32_t noteRowIndex;
			noteRow = AccidentalRows::noteRowForPress(*press, &noteRowIndex);
			noteRowId = currentClip->getNoteRowId(noteRow, noteRowIndex);

			ModelStackWithNoteRow* modelStackWithNoteRow =
			    modelStackWithTimelineCounter->addNoteRow(noteRowId, noteRow);

			const NoteNudge nudged = nudge_note(modelStackWithNoteRow, static_cast<int32_t>(press->pos), offset);
			if (nudged.error != Error::NONE) {
				display->displayError(nudged.error);
				return;
			}
			newPos = nudged.pos;

			if (!foundOne) {
				foundOne = true;
				xDisplay = press->x;
				int32_t squareStart = getPosFromSquare(xDisplay);
				resultingTotalOffset = newPos - squareStart;
				if (!offset) {
					break;
				}
			}

			if (nudged.moved) {
				// if you do any nudging, the square info we saved previously will be out of date
				if (inNoteRowEditor) {
					read_press_squares(*noteRow, modelStackWithNoteRow->getLoopLength(), press->y);
					if (deluge::gui::ui::activeNoteMode() != deluge::gui::ui::NoteModeKind::None) {
						// See `gui/ui/shell_note_mode.h`
						if (!deluge::gui::ui::noteModeCurrentMenuItemIs(
						        deluge::gui::ui::NoteModeMenuItem::NoteRowEditorRoot)) {
							// if the note is no longer in the square we're pressing,
							// go back up a level to row editor
							if (!press_squares_[i].firstNote) {
								deluge::gui::ui::noteModeGoUpOneLevel();
							}
						}
					}
				}

				press->pos = newPos;
				press->first_note.reset(); // the press is on the moved note now
				note_edit::update(i, *press);
				didAnySuccessfulNudging = true;
			}
			else {
				newPos = press->pos;
			}
		}
	}

	// Now, decide what message to display ---------------------------------------------------
	char buffer[24];
	char const* message;
	bool alignRight = false;

	modelStackWithTimelineCounter =
	    modelStack->addTimelineCounter(currentClip); // Can finally do this since we're not going to use the bare
	                                                 // ModelStack for anything else

	if (note_edit::count() > 1) {
		if (!didAnySuccessfulNudging) {
			return; // Don't want to see these "multiple pads moved" messages if in fact none were moved
		}
		message = (offset >= 0) ? "Nudged notes right" : "Nudged notes left";
	}

	else {
		if (resultingTotalOffset >= (currentClip->loopLength() >> 1)) {
			resultingTotalOffset -= currentClip->loopLength();
		}
		else if (resultingTotalOffset <= -(currentClip->loopLength() >> 1)) {
			resultingTotalOffset += currentClip->loopLength();
		}

		if (resultingTotalOffset > 0) {

			ModelStackWithNoteRow* modelStackWithNoteRow =
			    modelStackWithTimelineCounter->addNoteRow(noteRowId, noteRow);

			int32_t squareWidth = getSquareWidth(xDisplay, modelStackWithNoteRow->getLoopLength());
			if (resultingTotalOffset > (squareWidth >> 1)) {
				if (!doneAnyNudgingSinceFirstEditPadPress) {
					offsettingNudgeNumberDisplay = true;
				}
			}
			else {
				offsettingNudgeNumberDisplay = false;
			}

			if (offsettingNudgeNumberDisplay) {
				resultingTotalOffset -= squareWidth;
			}
		}

		strcpy(buffer, "Note nudge: ");
		intToString(resultingTotalOffset, buffer + strlen(buffer));
		message = buffer;
	}

	display->popupTextTemporary(message);

	doneAnyNudgingSinceFirstEditPadPress = true; // Even if we didn't actually nudge, we want to record this for the
	                                             // purpose of the offsetting of the number display - see above

	if (!offset) {
		return;
	}

	// If multiple presses, just abandon the mod region
	if (note_edit::count() > 1) {
abandonModRegion:
		view.setModRegion();
	}

	// Otherwise, update it for what they actually intend
	else {

		int32_t i = noteRow->notes.firstAtOrAfter(newPos);
		Note* note = noteRow->notes.tryGet(i);
		if (!note || note->pos != newPos) {
			goto abandonModRegion;
		}

		// Edit mod knob values for this Note's region
		ModelStackWithNoteRow* modelStackWithNoteRow = modelStackWithTimelineCounter->addNoteRow(noteRowId, noteRow);
		int32_t distanceToNextNote = currentClip->getDistanceToNextNote(note, modelStackWithNoteRow);
		// view.setModRegion(newPos, max((uint32_t)distanceToNextNote + lastNote->pos - firstNote->pos,
		// squareWidth));
		// // This is what happens with initial press, kinda different...
		view.setModRegion(newPos, distanceToNextNote, deluge::bridge::address_of(*currentClip, *noteRow));
	}

	uiNeedsRendering(this, 0xFFFFFFFF, 0);

	if (playbackHandler.isEitherClockActive() && modelStackWithTimelineCounter->song->isClipActive(currentClip)) {
		deluge::playback::MoveSection section{"InstrumentClipView::nudgeNotes"};
		currentClip->expectEvent();
		currentClip->reGetParameterAutomation(modelStackWithTimelineCounter);
	}
}
#pragma GCC pop
void InstrumentClipView::graphicsRoutine() {
	if (!currentSong) {
		return; // Briefly, if loading a song fails, during the creation of a new blank one, this could happen.
	}

	// Before any of the early returns below: a randomize walks on this routine, whatever the view is drawing.
	deluge::gui::randomizeDrums.routine();

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return;
	}

	if (PadLEDs::flashCursor == FLASH_CURSOR_OFF) {
		return;
	}

	int32_t newTickSquare;

	bool reallyNoTickSquare = (!playbackHandler.isEitherClockActive() || !currentSong->isClipActive(clip)
	                           || currentUIMode == UI_MODE_EXPLODE_ANIMATION
	                           || currentUIMode == UI_MODE_IMPLODE_ANIMATION || playbackHandler.ticksLeftInCountIn);

	if (reallyNoTickSquare) {
		newTickSquare = 255;
	}
	else {
		newTickSquare = getTickSquare();
		if (newTickSquare < 0 || newTickSquare >= kDisplayWidth) {
			newTickSquare = 255;
		}
	}

	uint8_t tickSquares[kDisplayHeight];
	memset(tickSquares, newTickSquare, kDisplayHeight);

	uint8_t colours[kDisplayHeight];
	uint8_t nonMutedColour = clip->getCurrentlyRecordingLinearly() ? 2 : 0;

	int32_t noteRowIndex;
	NoteRow* noteRow = nullptr;
	bool inNoteEditor = automation_notes_root();
	// if we're in the automation view note editor, then we're only looking at one note row at a time
	// so we want to render a single note row's playhead across all note rows
	if (inNoteEditor) {
		noteRow = clip->getNoteRowOnScreen(selected_row_y(), currentSong, &noteRowIndex);
	}

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		// if you're not in the note editor, iterate through all note row's displayed so we can render independent
		// note row playheads (if required)
		if (!inNoteEditor) {
			noteRow = clip->getNoteRowOnScreen(yDisplay, currentSong, &noteRowIndex);
		}
		colours[yDisplay] = (noteRow && noteRow->muted()) ? 1 : nonMutedColour;

		if (!reallyNoTickSquare) {
			if (noteRow && noteRow->hasIndependentPlayPos()) {

				int32_t noteRowId = clip->getNoteRowId(noteRow, noteRowIndex);
				ModelStackWithNoteRow* modelStackWithNoteRow = modelStack->addNoteRow(noteRowId, noteRow);

				int32_t rowTickSquare = getSquareFromPos(noteRow->getLivePos(modelStackWithNoteRow));
				if (rowTickSquare < 0 || rowTickSquare >= kDisplayWidth) {
					rowTickSquare = 255;
				}
				tickSquares[yDisplay] = rowTickSquare;
			}
		}
	}
	PadLEDs::setTickSquares(tickSquares, colours);
}

void InstrumentClipView::fillOffScreenImageStores() {

	uint32_t xZoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	uint32_t xScroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP];

	// Fill the rows just above and below the visible clip so collapse / expand animations have real source data.

	int32_t noteRowIndexBottom, noteRowIndexTop;
	if (getCurrentOutputType() == OutputType::KIT) {
		noteRowIndexBottom = getCurrentInstrumentClip()->yScroll;
		noteRowIndexTop = getCurrentInstrumentClip()->yScroll + kDisplayHeight;
	}
	else {
		noteRowIndexBottom = getCurrentInstrumentClip()->noteRows.firstAtOrAfter(
		    getCurrentInstrumentClip()->getYNoteFromYDisplay(0, currentSong));
		noteRowIndexTop = getCurrentInstrumentClip()->noteRows.firstAtOrAfter(
		    getCurrentInstrumentClip()->getYNoteFromYDisplay(kDisplayHeight, currentSong));
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// Render as the clip editor, not as whatever root UI is currently up: this is also called from Session and
	// Arranger while they are still the root UI, and ArrangerView::supportsTriplets() is false, which would place
	// the offscreen notes on different squares than the visible rows.
	getCurrentClip()->renderAsSingleRow(modelStack, this, xScroll, xZoom, PadLEDs::imageStore[0],
	                                    PadLEDs::occupancyMaskStore[0], false, 0, noteRowIndexBottom, 0, kDisplayWidth,
	                                    true, false);
	// Visible rows live in store rows 1..kDisplayHeight during clip transitions, so the top offscreen row is +1.
	getCurrentClip()->renderAsSingleRow(modelStack, this, xScroll, xZoom, PadLEDs::imageStore[kDisplayHeight + 1],
	                                    PadLEDs::occupancyMaskStore[kDisplayHeight + 1], false, noteRowIndexTop,
	                                    2147483647, 0, kDisplayWidth, true, false);

	// Fill in each offscreen row's sidebar the same way an onscreen row's would be, so the sidebar columns have real
	// content to animate from top to bottom.
	auto fillOffScreenSidebar = [this](int32_t yDisplay, int32_t storeRow) {
		RGB* rowImage = PadLEDs::imageStore[storeRow];
		uint8_t* rowOccupancy = PadLEDs::occupancyMaskStore[storeRow];

		rowImage[kDisplayWidth + 1] = colours::black;

		drawMuteSquare(getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong), rowImage, rowOccupancy);
		// The root-note audition pad can sit just offscreen. drawAuditionSquare() can't be reused here: it depends on
		// state that only exists for onscreen rows.
		if (getCurrentOutputType() != OutputType::KIT) {
			int32_t yNote = getCurrentInstrumentClip()->getYNoteFromYDisplay(yDisplay, currentSong);
			if (isSameNote(yNote, currentSong->project.scale.key.rootNote)) {
				int32_t colourOffset = 0;
				if (NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong)) {
					colourOffset = noteRow->getColourOffset(getCurrentInstrumentClip());
				}
				rowImage[kDisplayWidth + 1] = getCurrentInstrumentClip()->getMainColourFromY(yNote, colourOffset);
			}
		}

		PadLEDs::refreshSidebarOccupancy(rowImage, rowOccupancy);
	};

	fillOffScreenSidebar(-1, 0);
	fillOffScreenSidebar(kDisplayHeight, kDisplayHeight + 1);
}

uint32_t InstrumentClipView::getSquareWidth(int32_t square, int32_t effectiveLength) {
	int32_t squareRightEdge = getPosFromSquare(square + 1);
	return std::min(effectiveLength, squareRightEdge) - getPosFromSquare(square);
}

void InstrumentClipView::flashDefaultRootNote() {
	flashDefaultRootNoteOn = !flashDefaultRootNoteOn;
	// Automation view can be the root UI while this timer owns the flash state.
	uiNeedsRendering(getRootUI(), 0, 0xFFFFFFFF);
	uiTimerManager.setTimer(TimerName::DEFAULT_ROOT_NOTE, kFlashTime);
}

void InstrumentClipView::noteRowChanged(InstrumentClip* clip, NoteRow* noteRow) {

	if (currentUIMode & UI_MODE_HORIZONTAL_SCROLL) {
		return;
	}

	if (clip == getCurrentInstrumentClip()) {
		// In a scale-mode clip that is not a kit, the changed row may be an accidental, drawn on a neighbouring row
		// that need not have a NoteRow of its own: so every row is redrawn
		const bool mayHaveHiddenRows = AccidentalRows::Layout().mayHaveHiddenRows();
		for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
			if (mayHaveHiddenRows || getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong)) {
				// use getRootUI() in case it is called from automation view
				uiNeedsRendering(getRootUI(), 1 << yDisplay, 0);
			}
		}
	}
}

bool InstrumentClipView::isDrumAuditioned(Drum* drum) {

	if (getCurrentOutputType() != OutputType::KIT) {
		return false;
	}

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (note_edit::row_auditioned(yDisplay)) {
			NoteRow* noteRow = getCurrentInstrumentClip()->getNoteRowOnScreen(yDisplay, currentSong);
			if (noteRow && noteRow->drum == drum) {
				return true;
			}
		}
	}

	return false;
}

bool InstrumentClipView::getAffectEntire() {
	return getCurrentInstrumentClip()->affectEntire;
}

void InstrumentClipView::notifyPlaybackBegun() {
	reassessAllAuditionStatus();
}

bool InstrumentClipView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                        uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth],
                                        bool drawUndefinedArea) {
	if (!image) {
		return true;
	}

	if (isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
		return true;
	}

	if (maybeRenderShortcutsOverview(whichRows, image, occupancyMask, drawUndefinedArea)) {
		return true;
	}

	PadLEDs::renderingLock = true;
	performActualRender(whichRows, image[0], occupancyMask, currentSong->persistentView.xScroll[NAVIGATION_CLIP],
	                    currentSong->persistentView.xZoom[NAVIGATION_CLIP], kDisplayWidth,
	                    kDisplayWidth + kSideBarWidth, drawUndefinedArea);
	render_selected_note_pulse(whichRows, image);
	PadLEDs::renderingLock = false;

	return true;
}

// occupancyMask now optional
void InstrumentClipView::performActualRender(uint32_t whichRows, RGB* image,
                                             uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t xScroll,
                                             uint32_t xZoom, int32_t renderWidth, int32_t imageWidth,
                                             bool drawUndefinedArea) {
	InstrumentClip* clip = getCurrentInstrumentClip();

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);

	// Worked out once for all the rows
	const AccidentalRows::Layout accidentalLayout;

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {

		if (whichRows & (1 << yDisplay)) {

			ModelStackWithNoteRow* modelStackWithNoteRow = clip->getNoteRowOnScreen(yDisplay, modelStack);

			NoteRow* noteRow = modelStackWithNoteRow->getNoteRowAllowNull();

			uint8_t* occupancyMaskOfRow = nullptr;
			if (occupancyMask) {
				occupancyMaskOfRow = occupancyMask[yDisplay];
			}

			// Accidentals are drawn on a neighbouring in-scale row, under that row's own notes: they need its occupancy
			const std::optional<deluge::music::PitchRange> hiddenYNotes = accidentalLayout.hiddenYNotes(yDisplay);
			uint8_t localMask[kDisplayWidth + kSideBarWidth];
			if (hiddenYNotes && occupancyMaskOfRow == nullptr) {
				occupancyMaskOfRow = localMask;
			}

			// If row doesn't have a NoteRow, wipe it empty
			if (!noteRow) {
				std::fill(image, &image[renderWidth], colours::black);
				if (occupancyMaskOfRow) {
					memset(occupancyMaskOfRow, 0, renderWidth);
				}
			}

			// Otherwise render the row
			else {
				noteRow->renderRow(this, rowColour[yDisplay], rowTailColour[yDisplay], rowBlurColour[yDisplay], image,
				                   occupancyMaskOfRow, true, modelStackWithNoteRow->getLoopLength(),
				                   clip->allowNoteTails(modelStackWithNoteRow), renderWidth, xScroll, xZoom, 0,
				                   renderWidth, false);
			}

			if (hiddenYNotes) {
				AccidentalRows::render(*hiddenYNotes, rowColour[yDisplay], clip->allowNoteTails(modelStackWithNoteRow),
				                       this, image, occupancyMaskOfRow, renderWidth, xScroll, xZoom);
			}

			if (drawUndefinedArea) {
				int32_t effectiveLength = modelStackWithNoteRow->getLoopLength();

				clip->drawUndefinedArea(
				    xScroll, xZoom, effectiveLength, image, occupancyMaskOfRow, renderWidth, this,
				    currentSong->persistentView.tripletsOn); // Sends image pointer for just the one row
			}
		}

		image += imageWidth;
	}
}

void InstrumentClipView::playbackEnded() {

	// Easter egg - if user's holding down a note, we want it to be edit-auditioned again now
	reassessAllAuditionStatus();
}

void InstrumentClipView::scrollFinished() {
	if (currentUIMode == UI_MODE_AUDITIONING) {
		// Needed because sometimes we initiate a scroll before reverting an Action, so we need to
		// properly render again afterwards
		uiNeedsRendering(this, 0xFFFFFFFF, 0);
	}
	else {
		ClipView::scrollFinished();
	}
}

void InstrumentClipView::clipNeedsReRendering(Clip* clip) {
	if (clip == getCurrentInstrumentClip()) {
		uiNeedsRendering(this); // Re-renders sidebar too. Probably a good idea? Can't hurt?
	}
}

void InstrumentClipView::dontDeleteNotesOnDepress() {
	note_edit::mark_turned();
}

void InstrumentClipView::modEncoderAction(int32_t whichModEncoder, int32_t offset) {
	dontDeleteNotesOnDepress();

	InstrumentClip* clip = getCurrentInstrumentClip();

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	Output* output = clip->output;

	if (output->type == OutputType::KIT && isUIModeActive(UI_MODE_AUDITIONING)) {

		Kit* kit = (Kit*)output;

		if (kit->selected_drum() && kit->selected_drum()->type != DrumType::SOUND) {

			// The active Clip gets dereferenced below
			if (!kit->getActiveClip()) {
				FREEZE_WITH_ERROR("E381");
				return;
			}

			auto* drum = static_cast<NonAudioDrum*>(kit->selected_drum());
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    drum->lane()
			        ? deluge::bridge::drum_stack_on(*modelStack->addTimelineCounter(kit->getActiveClip()), *kit,
			                                        static_cast<InstrumentClip*>(kit->getActiveClip()), *drum->lane())
			        : nullptr;
			if (modelStackWithThreeMainThings != nullptr) {
				drum->modEncoderAction(modelStackWithThreeMainThings, offset, whichModEncoder);
			}
		}
	}

	ClipNavigationTimelineView::modEncoderAction(whichModEncoder, offset);
}

void InstrumentClipView::commandEuclidean(project::RowTarget row, int32_t offset) {
	/*
	if (!Buttons::isShiftButtonPressed()) { // Why'd I mandate that shift not be pressed?
	    // If in kit mode, then we can do it
	    if (getCurrentOutputType() == OutputType::KIT) {

	        cutAuditionedNotesToOne();
	        return scrollVertical(offset, true); // Will delete action log in this case
	    }

	    // Otherwise, remind the user why they can't
	    else {
	        if (getCurrentOutputType() == OutputType::SYNTH) {
	            indicator_leds::indicateAlertOnLed(IndicatorLED::SYNTH);
	            else indicator_leds::indicateAlertOnLed(IndicatorLED::MIDI); // MIDI
	        }
	    }
	}*/

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	if (ModelStackWithNoteRow* modelStackWithNoteRow = note_edit_row(modelStackMemory, row, /*create=*/true)) {
		editNumEuclideanEvents(modelStackWithNoteRow, offset, row_display_y(row).value_or(-1));
	}
	note_edit::block_turns(note_edit::Axis::VERTICAL);
	note_edit::mark_row_edited();
}

void InstrumentClipView::show_euclidean_events(project::RowTarget row) {
	const std::optional<int32_t> y = row_display_y(row);
	if (!y.has_value()) {
		return; // a row the current clip does not hold
	}
	// A pitch with no row has no events: no stack, and the count shows 0
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	editNumEuclideanEvents(note_edit_row(modelStackMemory, row, /*create=*/false), 0, *y);
}

// Check UI mode is appropriate before calling this
void InstrumentClipView::editNumEuclideanEvents(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay) {

	int32_t newNumNotes = 0;

	// No stack is a pitch with no row, whose length would be the clip's
	int32_t effectiveLength =
	    modelStack != nullptr ? modelStack->getLoopLength() : getCurrentInstrumentClip()->loopLength();

	uint32_t squareWidth = getSquareWidth(0, kMaxSequenceLength);
	int32_t numStepsAvailable = (uint32_t)(effectiveLength - 1) / squareWidth + 1; // Round up

	NoteRow* noteRow = modelStack != nullptr ? modelStack->getNoteRowAllowNull() : nullptr;
	if (!noteRow) {
		if (!offset) {
			goto displayNewNumNotes;
		}
		return;
	}

	{
		InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

		int32_t oldNumNotes = std::ssize(noteRow->notes);
		newNumNotes = oldNumNotes;

		if (offset) { // Or if offset is 0, we'll just display the current number, below, without changing anything
			newNumNotes += offset;
			if (newNumNotes < 0) { // If can't go lower, just display old number
justDisplayOldNumNotes:
				newNumNotes = oldNumNotes;
				goto displayNewNumNotes;
			}

			// If there aren't enough steps...
			if (newNumNotes > numStepsAvailable) {
				// If user was trying to increase num events, well they just can't
				if (offset >= 0) {
					goto justDisplayOldNumNotes;

					// Or if they're decreasing, well decrease further
				}
				else {
					newNumNotes = numStepsAvailable;
				}
			}

			// SetEuclideanEvents covers both the partial-undo and rebuild paths (the view keeps the
			// clamp/display logic above; newNumNotes arrives already clamped).
			deluge::edits::Context noteCtx{*currentSong, currentSong->project};
			deluge::edits::SetEuclideanEvents euclideanEdit{deluge::edits::noteRowAddressFor(*modelStack),
			                                                offset,
			                                                newNumNotes,
			                                                numStepsAvailable,
			                                                effectiveLength,
			                                                squareWidth,
			                                                modelStack};
			Error error = deluge::edits::apply(noteCtx, euclideanEdit);
			if (error != Error::NONE) {
				display->displayError(error);
				return;
			}
		}
	}
displayNewNumNotes:
	// Tell the user about it in text
	char buffer[34];
	strcpy(buffer, "Events: ");
	char* pos = strchr(buffer, 0);
	intToString(newNumNotes, pos);
	pos = strchr(buffer, 0);
	strcpy(pos, " of ");
	pos = strchr(buffer, 0);
	intToString(numStepsAvailable, pos);
	display->popupTextTemporary(buffer);

	// Render it
	if (yDisplay >= 0 && yDisplay < kDisplayHeight) {
		// this could be called from automation view velocity editor
		// or the note row editor
		uiNeedsRendering(getRootUI(), 1 << yDisplay, 0);
	}
}

// Check UI mode is appropriate before calling this
void InstrumentClipView::rotateNoteRowHorizontally(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay,
                                                   bool shouldDisplayDirectionEvenIfNoNoteRow) {

	NoteRow* noteRow = modelStack != nullptr ? modelStack->getNoteRowAllowNull() : nullptr;
	if (!noteRow) {
		if (shouldDisplayDirectionEvenIfNoNoteRow) {
			goto displayMessage;
		}
		return;
	}

	{
		InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

		uint32_t squareWidth = getSquareWidth(0, kMaxSequenceLength);
		int32_t shiftAmount = offset * squareWidth;

		UI* currentUI = getCurrentUI();
		const bool inAutomationView = automation_current();
		const bool inAutomationNoteEditor = inAutomationView && automation_notes_root();

		// If you're in Automation View, only shift automation if you're not in the Note Editor
		// or also shift Automation when default setting to only shift automation in Automation View is false
		bool shiftAutomation =
		    ((inAutomationView && !inAutomationNoteEditor) || (!inAutomationView && !FlashStorage::automationShift));

		// If you're in Automation View, only shift Notes and MPE if you're in the Note Editor
		// Always shift Notes and MPE when you're not in Automation View
		bool shiftSequenceAndMPE = !inAutomationView || inAutomationNoteEditor;

		deluge::edits::Context noteCtx{*currentSong, currentSong->project};
		deluge::edits::ShiftNoteRow shiftEdit{deluge::edits::noteRowAddressFor(*modelStack), shiftAmount,
		                                      shiftAutomation, shiftSequenceAndMPE, modelStack};
		deluge::edits::apply(noteCtx, shiftEdit);

		// Render change
		if (yDisplay >= 0 && yDisplay < kDisplayHeight) {
			// this could be called from automation view velocity editor
			uiNeedsRendering(currentUI, 1 << yDisplay, 0);
		}
	}

displayMessage:
	char const* message = (offset > 0) ? "Rotated right" : "Rotated left";
	display->popupTextTemporary(message);
}

extern bool shouldResumePlaybackOnNoteRowLengthSet;

// Check UI mode is appropriate before calling this.
// Can handle being given a NULL NoteRow, in which case it'll do nothing.
void InstrumentClipView::editNoteRowLength(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay) {

	NoteRow* noteRow = modelStack->getNoteRowAllowNull();
	if (!noteRow) {
		return;
	}
	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();

	int32_t oldLength = modelStack->getLoopLength();

	// If we're not scrolled all the way to the right, go there now. If we were already further right than the end
	// of this NoteRow, it's ok, we'll stay there.
	if (scrollRightToEndOfLengthIfNecessary(oldLength)) {
		return; // ActionResult::DEALT_WITH;
	}

	uint32_t squareWidth = getSquareWidth(0, kMaxSequenceLength);

	int32_t oldNumSteps = (uint32_t)(oldLength - 1) / squareWidth + 1; // Round up
	int32_t newNumSteps = oldNumSteps + offset;
	if (newNumSteps <= 0) {
		return;
	}
	int32_t newLength = newNumSteps * squareWidth;
	if (newLength > kMaxSequenceLength) {
		return;
	}

	int32_t oldPos = modelStack->getLastProcessedPos(); // We have to grab and remember this before an initial revert()
	                                                    // ("secret UNDO") potentially stuffs it up
	bool hadIndependentPlayPosBefore = noteRow->hasIndependentPlayPos();
	bool didSecretUndo = false;

	// See if we can do a secret undo
	Action* prevAction = actionLogger.firstAction[BEFORE];
	// Only a step whose newest record is the length's own continues: a shortening that trimmed the row recorded its
	// notes or automation after it, and the next turn opens a step of its own.
	if (prevAction && prevAction->openForAdditions && prevAction->type == ActionType::NOTEROW_LENGTH_EDIT
	    && prevAction->currentClip == clip && prevAction->firstConsequence != nullptr
	    && prevAction->firstConsequence->type == Consequence::NOTE_ROW_LENGTH) {

		auto* prevCons = static_cast<ConsequenceNoteRowLength*>(prevAction->firstConsequence);
		if (!prevCons->rowId || prevCons->rowId != noteRow->row_id()) {
			goto editLengthWithNewAction;
		}

		// If we're recovering a bit that previously got chopped off, do secret undo to recover any chopped-off
		// notes and automation
		if (offset > 0 && prevCons->backedUpLength > oldLength) {
			shouldResumePlaybackOnNoteRowLengthSet = false; // Ugly hack, kinda
			actionLogger.revert(BEFORE, false, false);
			shouldResumePlaybackOnNoteRowLengthSet = true;
			didSecretUndo = true;

			// If that got us to the intended length, all is good...
			if (noteRow->loopLengthIfIndependent() == newLength
			    || (!noteRow->loopLengthIfIndependent() && clip->loopLength() == newLength)) {
possiblyDoResumePlaybackOnNoteRow:
				// Need to do the resumePlayback that we blocked happening during the revert()
				if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(clip)) {
					noteRow->resumePlayback(modelStack, true);
				}
			}

			// Otherwise, go make a new Action and get to correct length
			else {
				goto editLengthWithNewAction;
			}
		}

		// Otherwise, the Action / Consequence is still fine for doing a future UNDO, so just edit length as needed.
		// But we'll still pass the prevAction in, so that anything which wasn't snapshotted yet (because no Notes
		// happened to get trimmed last time) can get snapshotted now.
		else {
			noteRow->setLength(modelStack, newLength, prevAction, oldPos,
			                   hadIndependentPlayPosBefore); // Might call resumePlayback() too.
		}
	}

	else {
editLengthWithNewAction:
		deluge::edits::Context noteCtx{*currentSong, currentSong->project};
		deluge::edits::SetNoteRowLength lengthEdit{deluge::edits::noteRowAddressFor(*modelStack), newLength, oldPos,
		                                           hadIndependentPlayPosBefore, modelStack};
		if (deluge::edits::apply(noteCtx, lengthEdit) != Error::NONE) {
ramError:
			display->displayError(Error::INSUFFICIENT_RAM);
			if (didSecretUndo) {
				// Need to do the resumePlayback that we blocked happening during the revert()
				if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(clip)) {
					noteRow->resumePlayback(modelStack, true);
				}
			}
			return;
		}
	}

	bool didScroll;

	// Lengthening
	if (offset > 0) {
		didScroll = scrollRightToEndOfLengthIfNecessary(newLength);
		if (!didScroll) {
			goto tryScrollingLeft;
		}
	}

	// Shortening
	else {
tryScrollingLeft:
		didScroll = scrollLeftIfTooFarRight(newLength);
	}

	char buffer[19];
	strcpy(buffer, "Steps: ");
	intToString(newNumSteps, buffer + strlen(buffer));
	display->popupTextTemporary(buffer);

	// Play it
	clip->expectEvent();

	// Render it
	if (!didScroll && yDisplay >= 0 && yDisplay < kDisplayHeight) {
		// use current UI as this function is shared between Automation and Instrument Clip View
		uiNeedsRendering(getCurrentUI(), 1 << yDisplay, 0);
	}
}

void InstrumentClipView::reportMPEInitialValuesForNoteEditing(ModelStackWithNoteRow* modelStack,
                                                              int16_t const* mpeValues) {

	NoteRow* noteRow = modelStack->getNoteRowAllowNull();

	// MPE stuff - if editing note, we need to take note of the initial values which might have been sent before
	// this note-on.
	if (noteRow && view.stepEditRegionHolds(*modelStack->getTimelineCounter(), *noteRow)) {

		noteRow->paramManager.ensureExpressionParamSetExists(); // If this fails, we'll detect that below.

		ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
		ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;

		if (mpeParams) {

			ModelStackWithParamCollection* modelStackWithParamCollection =
			    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(mpeParams,
			                                                                                 mpeParamsSummary);

			for (int32_t expressionDimension = 0; expressionDimension < kNumExpressionDimensions;
			     expressionDimension++) {
				mpeValuesAtHighestPressure[0][expressionDimension] = mpeValues[expressionDimension];
			}
		}
	}
}

void InstrumentClipView::reportMPEValueForNoteEditing(int32_t expressionDimension, int32_t value) {

	// If time to move record along...
	uint32_t timeSince = AudioEngine::audioSampleTimer - mpeRecordLastUpdateTime;
	if (timeSince >= MPE_RECORD_INTERVAL_TIME) {
		mpeRecordLastUpdateTime += MPE_RECORD_INTERVAL_TIME;
		memmove(mpeValuesAtHighestPressure[1], mpeValuesAtHighestPressure[0],
		        sizeof(uint16_t) * kNumExpressionDimensions * (MPE_RECORD_LENGTH_FOR_NOTE_EDITING - 1));
		mpeValuesAtHighestPressure[0][2] = 0; // Yes only reset the "pressure" of the new/first record
		mpeMostRecentPressure = 0;
	}

	// Always keep track of the "current" pressure value, so we can decide whether to be recording the other values.
	if (expressionDimension == 2) {
		mpeMostRecentPressure = value >> 16;
	}

	// And if we're still at max pressure, then yeah, record those other values.
	if (mpeMostRecentPressure >= mpeValuesAtHighestPressure[0][2]) {
		mpeValuesAtHighestPressure[0][expressionDimension] = value >> 16;
	}

	dontDeleteNotesOnDepress(); // We know the caller is also manually editing the AutoParam now too - this counts
	                            // as an edit, so we don't want the note deleted on press-release.
}

void InstrumentClipView::reportNoteOffForMPEEditing(ModelStackWithNoteRow* modelStack) {

	NoteRow* noteRow = modelStack->getNoteRow();

	// MPE stuff for note off - if they're still "editing" a note, they'll want the values from half a second ago,
	// or the values from when they pressed hardest.
	if (view.stepEditRegionHolds(*modelStack->getTimelineCounter(), *noteRow)) {

		ParamCollectionSummary* mpeParamsSummary = noteRow->paramManager.getExpressionParamSetSummary();
		ExpressionParamSet* mpeParams = (ExpressionParamSet*)mpeParamsSummary->paramCollection;
		if (!mpeParams) {
			return;
		}

		int32_t t = MPE_RECORD_LENGTH_FOR_NOTE_EDITING - 1;
		while (mpeValuesAtHighestPressure[t][2] == -1) {
			if (!t) {
				return; // No data has been recorded
			}
			t--;
		}

		ModelStackWithParamCollection* modelStackWithParamCollection =
		    modelStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(mpeParams, mpeParamsSummary);

		for (int32_t expressionDimension = 0; expressionDimension < kNumExpressionDimensions; expressionDimension++) {
			AutoParam* param = &mpeParams->params[expressionDimension];

			ModelStackWithAutoParam* modelStackWithAutoParam =
			    modelStackWithParamCollection->addAutoParam(expressionDimension, param);

			int32_t newValue = (int32_t)mpeValuesAtHighestPressure[t][expressionDimension] << 16;

			deluge::edits::Context editCtx{*currentSong, currentSong->project};
			if (const std::optional<deluge::project::ParamAddress> editAddress =
			        deluge::edits::addressFor(*modelStackWithAutoParam)) {
				deluge::edits::SetParamValue edit{*editAddress, newValue, static_cast<int32_t>(view.modPos()),
				                                  static_cast<int32_t>(view.modLength()),
				                                  deluge::edits::SetParamValue::Resolve::EXACT};
				deluge::edits::apply(editCtx, edit);
			}
		}

		dontDeleteNotesOnDepress();
	}
}

// used to blink selected noted row when using the note row view or the note row menu
void InstrumentClipView::resetSelectedNoteRowBlinking() {
	uiTimerManager.unsetTimer(TimerName::NOTE_ROW_BLINK);
	note_edit::stop_blink();
}

void InstrumentClipView::pulseSelectedNote() {
	auto setup_timer = util::finally([] { uiTimerManager.setTimer(TimerName::SELECTED_NOTE_PULSE, 50); });

	// check if we should stop pulsing
	if (!deluge::gui::ui::noteEditorOpen() || note_edit::count() != 0 || !get_remembered_note()) {
		stopSelectedNotePulsing();
		setup_timer.disable();
		return;
	}

	// don't pulse when UI is already rendering or you're in an incompatible UI mode
	if (PadLEDs::renderingLock || isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)
	    || isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING) || isUIModeActive(UI_MODE_IMPLODE_ANIMATION)
	    || isUIModeActive(UI_MODE_EXPLODE_ANIMATION)) {
		return;
	}

	// calculate pulse progression, direction and colour for rendering
	constexpr int32_t max_progress = (65535 / 100) * 60;
	note_pulse_progress =
	    std::clamp<int32_t>(note_pulse_progress + (note_pulse_increasing ? 3000 : -3000), 1, max_progress);
	if (note_pulse_progress == 1 || note_pulse_progress == max_progress) {
		note_pulse_increasing = !note_pulse_increasing;
	}
	updating_note_pulse_directly = true;
	render_selected_note_pulse(0xFFFFFFFF, PadLEDs::image);
	updating_note_pulse_directly = false;

	PadLEDs::sendOutMainPadColours();
}

void InstrumentClipView::render_selected_note_pulse(uint32_t which_rows, RGB image[][kDisplayWidth + kSideBarWidth]) {
	// this function also gets called from renderMainPads
	// so make sure we're actually in the note editor
	if (!deluge::gui::ui::noteEditorOpen()) {
		return;
	}

	// if we're not updating the note pulse directly, store the current image as the base colours
	if (!updating_note_pulse_directly) {
		for (int32_t row = 0; row < kDisplayHeight; ++row) {
			if (which_rows & (1u << row)) {
				std::copy_n(image[row], kDisplayWidth, note_pulse_base_colours[row]);
			}
		}
	}

	uint32_t pulsed_columns[kDisplayHeight]{};

	// are we pressing any note pads?
	if (note_edit::count() != 0) {
		// iterate through all pressed pads
		for (uint8_t slot = 0; slot < note_edit::kSlots; slot++) {
			const std::optional<note_edit::Press> press = note_edit::at(slot);
			// find the active pressed pads
			if (!press || press->y >= kDisplayHeight || press->x >= kDisplayWidth || !(which_rows & (1u << press->y))) {
				continue;
			}
			// if we're pressing notes, render them as blurred squares to indicate selection on press
			image[press->y][press->x] = rowColour[press->y].forBlur();
		}
		// when we're pressing notes, we don't pulse, so just return
		return;
	}

	// we're not pressing any notes, so now we'll pulse the previously pressed and remembered
	// selected note squares
	for (uint8_t index = 0; index < note_edit::remembered_count(); ++index) {
		render_selected_square_pulse(index, which_rows, image, pulsed_columns);
	}
}

void InstrumentClipView::render_selected_square_pulse(int32_t selection_index, uint32_t which_rows,
                                                      RGB image[][kDisplayWidth + kSideBarWidth],
                                                      uint32_t* pulsed_columns) {
	// if we don't have any remembered notes, then we don't pulse
	if (!get_remembered_note(selection_index)) {
		return;
	}

	// get remembered note and its row
	const note_edit::Press remembered_note = *note_edit::remembered(static_cast<uint8_t>(selection_index));
	int32_t place = 0;
	NoteRow* remembered = remembered_row(selection_index, &place);
	if (remembered == nullptr) {
		return;
	}

	// is the remembered note on screen?
	auto* clip = getCurrentInstrumentClip();

	// calculate y display corresponding with current screen
	int32_t y_display =
	    (clip->output->type == OutputType::KIT
	         ? place
	         : clip->getYVisualFromYNote(clip->getDisplayAnchorYNote(remembered->y(), currentSong), currentSong))
	    - clip->yScroll;

	// if remembered note is off screen, then we don't pulse
	if (y_display < 0 || y_display >= kDisplayHeight || !(which_rows & (1u << y_display))) {
		return;
	}

	// remembered note is on screen, find it
	NoteRow* row = remembered;
	int32_t index = row->notes.firstAtOrAfter(remembered_note.pos);
	Note* note = row->notes.tryGet(index);
	int32_t previous_column = -1;

	// while we have a valid note on screen, pulse it
	while (note) {
		// if it's a blurred square, check if the note we found is within it
		if (remembered_note.blurred) {
			// is the note within our remembered note square?
			if (note->pos - remembered_note.pos >= remembered_note.length) {
				// note is not in our remembered square, don't pulse, exit
				break;
			}
		}
		// if we're looking for a single note, does it align with our remembered note square?
		else if (note->pos != remembered_note.pos) {
			// note doesn't align, don't pulse, exit
			break;
		}

		// note falls within our remembered square
		// get the square on screen from the note position
		int32_t column = getSquareFromPos(note->pos);

		// is the square on screen and is it a square we haven't already blended for pulsing?
		if (column >= 0 && column < kDisplayWidth && column != previous_column
		    && !(pulsed_columns[y_display] & (1u << column))) {
			pulsed_columns[y_display] |= 1u << column;
			RGB base_colour = note_pulse_base_colours[y_display][column];
			int32_t brightness_adjustment = rowColour[y_display] == colours::red ? 4 : 3;
			image[y_display][column] = RGB::blend(base_colour.adjust(255, brightness_adjustment),
			                                      rowColour[y_display].forBlur(), 65536 - note_pulse_progress);
			previous_column = column;
		}
		// get next note
		note = row->notes.tryGet(++index);
	}
}

// used to blink selected note when using the note menu
void InstrumentClipView::stopSelectedNotePulsing() {
	uiTimerManager.unsetTimer(TimerName::SELECTED_NOTE_PULSE);
}

void InstrumentClipView::blinkSelectedNoteRow(int32_t whichMainRows) {
	note_edit::start_blink();
	note_edit::toggle_flash();
	uiNeedsRendering(getRootUI(), whichMainRows, 0xFFFFFFFF);
	uiTimerManager.setTimer(TimerName::NOTE_ROW_BLINK, 180);
}

namespace deluge::gui::views {

void clip_recalculate_colours() {
	instrumentClipView.recalculateColours();
}

void clip_set_led_states() {
	instrumentClipView.setLedStates();
}

void clip_graphics_routine() {
	instrumentClipView.graphicsRoutine();
}

void clip_draw_note_code(uint8_t y_display) {
	instrumentClipView.drawNoteCode(y_display);
}

void clip_mod_encoder_button(uint8_t which_mod_encoder, bool on) {
	instrumentClipView.modEncoderButtonAction(which_mod_encoder, on);
}

ActionResult clip_scale_button(bool on) {
	return instrumentClipView.handleScaleButtonAction(on);
}

bool clip_instrument_change(OutputType output_type, deluge::storage::PresetConsumer new_instrument_consumer,
                            deluge::storage::PresetConsumer change_type_consumer) {
	return instrumentClipView.handleInstrumentChange(output_type, new_instrument_consumer, change_type_consumer);
}

bool clip_change_output_type(OutputType new_output_type, deluge::storage::PresetConsumer consumer) {
	return instrumentClipView.changeOutputType(new_output_type, consumer);
}

void clip_update_multi_range_menu(int32_t velocity, int32_t y_display, Instrument* instrument) {
	instrumentClipView.potentiallyUpdateMultiRangeMenu(velocity, y_display, instrument);
}

bool clip_start_auditioning_row(int32_t velocity, int32_t y_display, bool shift_button_down, bool is_kit,
                                NoteRow* note_row_on_active_clip, Drum* drum, bool display_note_code) {
	return instrumentClipView.startAuditioningRow(velocity, y_display, shift_button_down, is_kit,
	                                              note_row_on_active_clip, drum, display_note_code);
}

void clip_finish_auditioning_row(int32_t y_display, ModelStackWithNoteRow* model_stack,
                                 NoteRow* note_row_on_active_clip, bool change_row_selection) {
	instrumentClipView.finishAuditioningRow(y_display, model_stack, note_row_on_active_clip, change_row_selection);
}

void clip_reassess_all_audition_status() {
	instrumentClipView.reassessAllAuditionStatus();
}

void clip_record_audition_pad(bool clip_is_active_on_instrument, int32_t velocity, int32_t y_display,
                              Instrument* instrument, bool is_kit,
                              ModelStackWithTimelineCounter* model_stack_with_timeline_counter,
                              ModelStackWithNoteRow* model_stack_with_note_row_on_current_clip, Drum* drum) {
	instrumentClipView.potentiallyRecordAuditionPadAction(clip_is_active_on_instrument, velocity, y_display, instrument,
	                                                      is_kit, model_stack_with_timeline_counter,
	                                                      model_stack_with_note_row_on_current_clip, drum);
}

NoteRow* clip_note_row_on_active_clip(int32_t y_display, Instrument* instrument, bool clip_is_active_on_instrument,
                                      ModelStackWithNoteRow* model_stack_with_note_row_on_current_clip, Drum* drum) {
	return instrumentClipView.getNoteRowOnActiveClip(y_display, instrument, clip_is_active_on_instrument,
	                                                 model_stack_with_note_row_on_current_clip, drum);
}

void clip_note_row_changed(InstrumentClip* clip, NoteRow* note_row) {
	instrumentClipView.noteRowChanged(clip, note_row);
}

void clip_set_selected_drum(Drum* drum, bool should_redraw_stuff, Kit* selected_kit, bool should_send_midi_feedback) {
	instrumentClipView.setSelectedDrum(drum, should_redraw_stuff, selected_kit, should_send_midi_feedback);
}

uint8_t clip_selected_row_y() {
	return InstrumentClipView::selected_row_y();
}

void clip_blink_selected_row(int32_t which_main_rows) {
	instrumentClipView.blinkSelectedNoteRow(which_main_rows);
}

void clip_reset_selected_row_blinking() {
	instrumentClipView.resetSelectedNoteRowBlinking();
}

project::RowTarget clip_row_target_at(uint8_t y) {
	return instrumentClipView.row_target_at(y);
}

uint32_t clip_shift_auditioned_row_colours(int32_t offset) {
	return instrumentClipView.shift_auditioned_row_colours(offset);
}

void clip_edit_pad_action(bool state, uint8_t y_display, uint8_t x_display, uint32_t x_zoom) {
	instrumentClipView.editPadAction(state, y_display, x_display, x_zoom);
}

std::optional<uint8_t> clip_begin_edit_pad_press(const note_edit::Press& press) {
	return instrumentClipView.begin_edit_pad_press(press);
}

std::optional<note_edit::Press> clip_end_edit_pad_press(uint8_t slot) {
	return instrumentClipView.end_edit_pad_press(slot);
}

void clip_check_all_edit_pad_presses_ended(bool may_render_sidebar) {
	instrumentClipView.checkIfAllEditPadPressesEnded(may_render_sidebar);
}

void clip_end_all_edit_pad_presses() {
	instrumentClipView.endAllEditPadPresses();
}

void clip_update_velocity_value(int32_t& velocity_value, int32_t new_velocity) {
	instrumentClipView.updateVelocityValue(velocity_value, new_velocity);
}

void clip_display_velocity(int32_t velocity_value, int32_t velocity_change) {
	instrumentClipView.displayVelocity(velocity_value, velocity_change);
}

} // namespace deluge::gui::views
