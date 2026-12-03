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

#pragma once

#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_clock.h"
#include "gui/views/accidental_rows.h"
#include "gui/views/clip_view.h"
#include "hid/button.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/note/note_row.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/params/param_node.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "util/c_string.h"
#include <array>
#include <optional>
#include <span>

class InstrumentClip;
class NoteRow;
class Note;
class Editor;
class Instrument;
class Sound;
class Kit;
class Drum;
class SoundDrum;
class ParamManagerForTimeline;
class Action;
class ParamCollection;
class CopiedNoteRow;
namespace deluge::project {
struct ParamNode;
}
using deluge::project::ParamNode;
namespace deluge::gui {
struct RandomizeRequest;
namespace shell_host {
class HostNoteWrites;
}
} // namespace deluge::gui
class ModelStackWithTimelineCounter;
class ModelStackWithNoteRow;

/// @brief How long after the last press a release still counts as a tap: `kShortPressTime` on the shell's clock.
inline constexpr uint32_t kEditPadTapMs = kShortPressTime / deluge::gui::ui::SampleClockMs::kSamplesPerMs;

#define MPE_RECORD_LENGTH_FOR_NOTE_EDITING 3
#define MPE_RECORD_INTERVAL_TIME (kSampleRate >> 2) // 250ms
static constexpr const char* PATTERN_FILE_VERSION = "0.0.1";

enum class NudgeMode { QUANTIZE, QUANTIZE_ALL };

class InstrumentClipView final : public ClipView, public InstrumentClipMinder {
public:
	InstrumentClipView();
	bool opened() override;
	void focusRegained() override;
	void displayOrLanguageChanged() override;

	// BUTTON ACTION button press / release handling

	ActionResult buttonAction(deluge::hid::Button b, bool on) override;
	// Used to reveal Session macros only after the Session button has passed the long-press threshold.
	ActionResult timerCallback() override;
	ActionResult handleScaleButtonAction(bool on);
	/// @brief Handle a shift/FM or plain instrument-change gesture for @p outputType.
	///
	/// This routes to one of TWO different acquisitions depending on whether shift/FM is held, and
	/// they need separate consumers: each caller's tail runs from its own completion, and the two
	/// branches have different ones. KeyboardScreen is the caller that has a tail for both (its layout
	/// refresh), so it overrides both; every other caller keeps the defaults.
	/// @param outputType The type to switch to.
	/// @param newInstrumentConsumer Which completion the shift/FM createNewInstrument() branch runs.
	/// @param changeTypeConsumer Which completion the plain changeOutputType() branch runs.
	/// @return Whichever branch ran returns: always false for the shift/FM branch, or whether the
	///         gesture was accepted for the plain branch.
	bool handleInstrumentChange(
	    OutputType outputType,
	    deluge::storage::PresetConsumer newInstrumentConsumer = deluge::storage::PresetConsumer::ViewNewInstrument,
	    deluge::storage::PresetConsumer changeTypeConsumer = deluge::storage::PresetConsumer::ViewChangeType);

	// PAD ACTION pad press / release handling

	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	/// @brief The Drum Randomizer's gesture: snapshot which rows to randomize, close the gate, and ask
	///        deluge::gui::randomizeDrums for the walk.
	///
	/// Decides without touching the card whether any candidate row could be randomized at all.
	/// @return `DEALT_WITH` once the walk is asked for, or `NOT_DEALT_WITH` if no candidate row is eligible, which
	///         falls through to a regular edit pad press, as when this gesture does not apply.
	ActionResult potentiallyRandomizeDrumSamples();
	/// @brief The Drum Randomizer's rows as the gesture snapshots them now on the current kit clip: AFFECT_ENTIRE, the
	///        held auditions (from the note-edit session) and the selected drum.
	[[nodiscard]] deluge::gui::RandomizeRequest randomize_request();
	/// @brief Whether @p drum can be randomized at all: a SoundDrum whose first range has a holder naming a file.
	///
	/// Card-free, so the gesture can decide before any scan whether it will do anything; the walk asks it again of
	/// each row it reaches.
	/// @param drum Drum to test.
	/// @return True if `drum` is a SoundDrum with a `MultiRange` and an `AudioFileHolder` with a non-empty `filePath`.
	static bool drumIsRandomizable(Drum* drum);
	ActionResult commandEnterNoteVelocityEditor(int32_t x, int32_t y);
	ActionResult commandLearnMutePad(int32_t y, int32_t velocity);
	ActionResult commandLearnAuditionPad(InstrumentClip* clip, Output* output, OutputType outputType, int32_t yDisplay,
	                                     int32_t velocity);
	ActionResult commandSaveKitRow(InstrumentClip* clip, Output* output, OutputType outputType, int32_t yDisplay);
	/// @brief The kit row on pad row @p y saved as a preset: SAVE let go and the kit-row save browser opened.
	/// @return Whether the browser opened; false off a kit or for a row with no sound drum.
	bool save_kit_row(int32_t y);
	ActionResult commandActivateSongMacro(int32_t y, int32_t velocity);

	// SCALE MODE related commands.

	/// Learn notes from current clip + scale mode clips as USER scale.
	/// Enters scale mode if wasn't in it already. LEARN + SCALE.
	ActionResult commandLearnUserScale();
	/// Picks a scale from a popup list: SHIFT + SCALE in scale mode.
	ActionResult commandSelectScale();
	/// The song's scale was changed: redraw with the new colours.
	void onScaleChanged();
	/// Flash the current root note. Part of SCALE down.
	ActionResult commandFlashRootNote();
	/// Enter scale mode with selected root. AUDITION + SCALE or SCALE + AUDITION in schromatic mode.
	ActionResult commandEnterScaleModeWithRoot(uint8_t root);
	/// Enter scale mode. SCALE when in chromatic mode.
	ActionResult commandEnterScaleMode();
	/// Exit scale mdoe. SCALE when in scale mode.
	ActionResult commandExitScaleMode();
	/// Change current root note. AUDITION + SCALE or SCALE + AUDITION in scale mod.
	ActionResult commandChangeRootNote(uint8_t yDisplay);

	/// VERTICAL ENCODER ACTION related
	ActionResult verticalEncoderAction(int32_t offset) override;
	ActionResult commandTransposeKey(int32_t offset);
	/// @brief The song's key moved by @p offset (by octaves unless SHIFT is held), the current clip's scroll kept.
	/// @return Whether it moved; false out of range, with no undo step.
	bool transpose_key(int32_t offset);
	void commandTransposeScreen(int32_t offset, bool inOctave);
	void commandShiftColour(int32_t offset);
	/// @brief Each auditioned row's colour offset moved by @p offset, wrapping at 72, and its colour recalculated.
	/// @return The pad rows to redraw, a bit each.
	uint32_t shift_auditioned_row_colours(int32_t offset);
	ActionResult scrollVertical(int32_t scrollAmount, bool draggingNoteRow = false,
	                            ModelStackWithTimelineCounter* modelStack = nullptr);
	ActionResult scrollVertical_limit(int32_t scrollAmount, bool draggingNoteRow,
	                                  ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, bool isKit,
	                                  bool preventOverScrolling, int32_t& noteRowToShiftI, int32_t& noteRowToSwapWithI);
	void scrollVertical_potentiallySwitchOffAuditionedNotes(bool draggingNoteRow,
	                                                        ModelStackWithTimelineCounter* modelStack,
	                                                        InstrumentClip* clip, bool currentClipIsActive);
	void scrollVertical_grabNotesPressed(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip);
	/// @brief Moves the dragged row to its neighbour's place; in a kit, as an undo step of its own.
	/// @return The step (its scroll to be recorded once the view has scrolled), or null.
	Action* scrollVertical_dragSelectedNoteRow(InstrumentClip* clip, Output* output, bool isKit,
	                                           int32_t noteRowToShiftI, int32_t noteRowToSwapWithI);
	void scrollVertical_potentiallySwitchOnAuditionedNotes(bool draggingNoteRow,
	                                                       ModelStackWithTimelineCounter* modelStack,
	                                                       InstrumentClip* clip, Output* output, OutputType outputType,
	                                                       bool isKit, bool currentClipIsActive, bool renderDisplay,
	                                                       bool updateDrumSelection);
	void scrollVertical_placeNotesPressed(ModelStackWithTimelineCounter* modelStack, InstrumentClip* clip, bool isKit,
	                                      bool keepYNoteOverride = false);
	/// Hold note pads + SHIFT + vertical encoder in a scale-mode clip: moves the held notes a semitone, out of the
	/// scale (an accidental) if need be. Nothing moves if any note could not.
	void nudgeHeldNotesBySemitone(int32_t offset);
	/// Accidentals of a scale-mode clip, shown on a neighbouring row.
	AccidentalRows accidentalRows{};

	/// OTHER uncategorized (yet)
	/// @return The column of a press held on pad row @p yDisplay; 0 when none is.
	uint8_t getEditPadPressXDisplayOnScreen(uint8_t yDisplay);
	void editPadAction(bool state, uint8_t yDisplay, uint8_t xDisplay, uint32_t xZoom);
	void mutePadPress(uint8_t yDisplay);
	bool ensureNoteRowExistsForYDisplay(uint8_t yDisplay);
	void recalculateColours();
	void recalculateColour(uint8_t yDisplay);
	void reassessAllAuditionStatus();
	void reassessAuditionStatus(uint8_t yDisplay);
	/// @return The velocity row @p yDisplay's audition should sound at; none for silence.
	std::optional<uint8_t> getVelocityForAudition(uint8_t yDisplay, uint32_t* sampleSyncLength);
	uint8_t oneNoteAuditioning();
	void offsetNoteCodeAction(int32_t newOffset);
	int32_t getYVisualFromYDisplay(int32_t yDisplay);
	int32_t getYVisualWithinOctaveFromYDisplay(int32_t yDisplay);
	ActionResult auditionPadAction(int32_t velocity, int32_t yDisplay, bool shiftButtonDown);
	void potentiallyUpdateMultiRangeMenu(int32_t velocity, int32_t yDisplay, Instrument* instrument);
	void potentiallyRecordAuditionPadAction(bool clipIsActiveOnInstrument, int32_t velocity, int32_t yDisplay,
	                                        Instrument* instrument, bool isKit,
	                                        ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                        ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip, Drum* drum);
	void recordNoteOnEarly(int32_t velocity, int32_t yDisplay, Instrument* instrument, bool isKit,
	                       ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip, Drum* drum);
	void recordNoteOn(int32_t velocity, int32_t yDisplay, Instrument* instrument,
	                  ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                  ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip);
	NoteRow* getNoteRowOnActiveClip(int32_t yDisplay, Instrument* instrument, bool clipIsActiveOnInstrument,
	                                ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip, Drum* drum);
	void potentiallyRefreshNoteRowMenu();
	bool startAuditioningRow(int32_t velocity, int32_t yDisplay, bool shiftButtonDown, bool isKit,
	                         NoteRow* noteRowOnActiveClip, Drum* drum, bool displayNoteCode = true);
	void finishAuditioningRow(int32_t yDisplay, ModelStackWithNoteRow* modelStack, NoteRow* noteRowOnActiveClip,
	                          bool changeRowSelection = true);
	void enterScaleMode(uint8_t yDisplay = 255);
	void exitScaleMode();
	void drawMuteSquare(NoteRow* thisNoteRow, RGB thisImage[], uint8_t thisOccupancyMask[]);
	void cutAuditionedNotesToOne();
	ActionResult horizontalEncoderAction(int32_t offset) override;
	void fillOffScreenImageStores();
	void graphicsRoutine() override;

	void drawAuditionSquare(uint8_t yDisplay, RGB thisImage[]);
	void flashDefaultRootNote();
	void selectEncoderAction(int8_t offset) override;
	void doubleClipLengthAction();
	void setSelectedDrum(Drum* drum, bool shouldRedrawStuff = true, Kit* selectedKit = nullptr,
	                     bool shouldSendMidiFeedback = true);
	bool isDrumAuditioned(Drum* drum);
	int32_t setupForEnteringScaleMode(int32_t newRootNote = 2147483647, int32_t yDisplay = (kDisplayHeight / 2));
	int32_t setupForExitingScaleMode();
	void setupChangingOfRootNote(int32_t newRootNote, int32_t yDisplay = (kDisplayHeight / 2));
	void deleteDrum(SoundDrum* drum);
	void cancelAllAuditioning();
	void modEncoderButtonAction(uint8_t whichModEncoder, bool on) override;

	void drawDrumName(Drum* drum, bool justPopUp = false);
	void notifyPlaybackBegun() override;
	void openedInBackground();
	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true) override;
	void performActualRender(uint32_t whichRows, RGB* image, uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth],
	                         int32_t xScroll, uint32_t xZoom, int32_t renderWidth, int32_t imageWidth,
	                         bool drawUndefinedArea = true);
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;

	void playbackEnded() override;
	void scrollFinished() override;
	void clipNeedsReRendering(Clip* clip) override;
	void modEncoderAction(int32_t whichModEncoder, int32_t offset) override;
	ClipMinder* toClipMinder() override { return this; }
	void reportMPEInitialValuesForNoteEditing(ModelStackWithNoteRow* modelStack, int16_t const* mpeValues);
	void reportMPEValueForNoteEditing(int32_t expressionDimension, int32_t value);
	void reportNoteOffForMPEEditing(ModelStackWithNoteRow* modelStack);
	void dontDeleteNotesOnDepress();

	// tempo encoder commands
	void tempoEncoderAction(int8_t offset, bool encoderButtonPressed, bool shiftButtonPressed);
	ActionResult commandStopQuantize(int32_t y);
	/// @brief Quantize mode ended, its popup with it, once no audition is held; nothing while one is.
	void end_quantize();

	void sendAuditionNote(bool on, uint8_t yDisplay, uint8_t velocity, uint32_t sampleSyncLength);

	// made these public so they can be accessed by the automation clip view
	void setLedStates();
	uint32_t getSquareWidth(int32_t square, int32_t effectiveLength);
	void drawNoteCode(uint8_t yDisplay);
	/// @brief Dispatch the shift/FM "create a new instrument" gesture. Always returns false: the
	///        acquisition reads the card, so this always either dispatches or is rejected by the
	///        clip-not-empty guard -- there is no synchronous "yes, created" to report. The tail that
	///        would otherwise gate on that return (KeyboardScreen's SYNTH/KIT handlers) instead runs
	///        from the `consumer`'s completion (see PresetConsumer::KeyboardNewInstrument).
	/// @param instrumentType SYNTH or KIT.
	/// @param is_fm Whether the new Synth should be FM (DX7). Ignored for KIT.
	/// @param consumer Which completion runs the tail once the acquisition actually completes; default
	///        `ViewNewInstrument` is for this class's own and AutomationView's shift/FM buttons.
	/// @return Always false.
	bool
	createNewInstrument(OutputType instrumentType, bool is_fm = false,
	                    deluge::storage::PresetConsumer consumer = deluge::storage::PresetConsumer::ViewNewInstrument);
	/// @brief createNewInstrument()'s follow-up, reached from PresetAcquirer's follow-up's
	///        `ViewNewInstrument`/`KeyboardNewInstrument` arms, once the
	///        acquisition has landed. Runs InstrumentClipMinder::createNewInstrument() (reads no card)
	///        then this class's own recolour/repaint/enterDrumCreator tail.
	/// @param clip The dispatch-time snapshot (PresetRequest::clip); acted on directly, never
	///        re-fetched via getCurrentInstrumentClip() -- see createNewInstrument()'s doc for why.
	/// @param newOutputType SYNTH or KIT.
	/// @param is_dx Whether the new Synth should be FM (DX7). Ignored for KIT.
	/// @param acquired The unused slot name InstrumentLoad's walk found, or why there is none.
	/// @return Whether an instrument was actually created.
	bool completeNewInstrument(InstrumentClip* clip, OutputType newOutputType, bool is_dx,
	                           const deluge::storage::AcquireResult& acquired);
	/// @brief Change the current clip's output type through this class's fuller tail.
	/// @param newOutputType The type to switch to.
	/// @param consumer Which completion runs the tail. Defaults to `ViewChangeType`, this class's own;
	///        KeyboardScreen passes `KeyboardChangeType`, which is that tail plus a layout refresh.
	/// @return Whether the gesture was ACCEPTED -- for Synth/Kit that means dispatched, not swapped.
	bool changeOutputType(OutputType newOutputType,
	                      deluge::storage::PresetConsumer consumer = deluge::storage::PresetConsumer::ViewChangeType);
	/// @brief changeOutputType()'s follow-up, reached via View::completeChangeOutputTypeFor()'s
	///        `ViewChangeType` and `KeyboardChangeType` arms -- from InstrumentLoad once the acquisition
	///        has landed for Synth/Kit, inline for MIDI/CV. Runs InstrumentClipMinder::changeOutputType()'s LED tail
	///        (setLedStates(), inherited) AND this class's own recolour/repaint tail.
	/// @param newOutputType The type that was switched to.
	/// @param clip The clip the gesture was made on (Song-owned; safe while the acquisition is out).
	/// @param doBlink Whether the redrawn output name should blink.
	/// @param acquired Synth/Kit: what InstrumentLoad acquired. nullptr for MIDI/CV.
	/// @return Whether the swap actually succeeded.
	bool completeChangeOutputType(OutputType newOutputType, InstrumentClip* clip, bool doBlink,
	                              const deluge::storage::AcquireResult* acquired = nullptr);
	Sound* getSoundForNoteRow(NoteRow* noteRow, ParamManagerForTimeline** getParamManager);
	void someAuditioningHasEnded(bool recalculateLastAuditionedNoteOnScreen);
	bool getAffectEntire() override;
	void checkIfAllEditPadPressesEnded(bool mayRenderSidebar = true);
	/// @brief Hold @p press, its slot's caches emptied for it.
	/// @return Its slot; none when every slot is held.
	std::optional<uint8_t> begin_edit_pad_press(const deluge::gui::ui::note_edit::Press& press);
	/// @brief Let go of the press in @p slot, freeing what its slot's caches hold.
	/// @return What it held, for the callers that act on the released press; none for an empty slot.
	std::optional<deluge::gui::ui::note_edit::Press> end_edit_pad_press(uint8_t slot);
	void endAllEditPadPresses();
	void copyAutomation(int32_t whichModEncoder, int32_t navSysId = NAVIGATION_CLIP);
	void pasteAutomation(int32_t whichModEncoder, int32_t navSysId = NAVIGATION_CLIP);
	// made these public so they can be accessed by the automation clip view

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override {
		InstrumentClipMinder::renderOLED(canvas);
	}

	CopiedParamAutomation copiedParamAutomation{};
	// Archaic leftover feature that users wouldn't let me get rid of
	bool fileBrowserShouldNotPreview{};

	int16_t mpeValuesAtHighestPressure[MPE_RECORD_LENGTH_FOR_NOTE_EDITING][kNumExpressionDimensions]{};
	int16_t mpeMostRecentPressure{};
	uint32_t mpeRecordLastUpdateTime{};

	/// @brief The selected row's pad row: row 0 before any row is selected.
	[[nodiscard]] static uint8_t selected_row_y();
	/// @brief Select pad row @p y of the current clip without auditioning it.
	void select_display_row(uint8_t y);
	/// @brief Select again the row now shown at the selected pad row, after a scroll, a row move or a new row changed
	///        which row that is; nothing with no row selected.
	void reselect_display_row();
	/// @brief The clip grid takes note edits, while this view is the root.
	void take_note_edits();

	// ui
	UIType getUIType() override { return UIType::INSTRUMENT_CLIP; }
	UIModControllableContext getUIModControllableContext() override { return UIModControllableContext::CLIP; }

	/// @brief What a note edit acts on, one entry per span it was given: a copy of the held press that reaches the
	///        span, or the span's notes as the current clip holds them (an entry whose notes have gone is empty).
	struct NoteEditTargets {
		std::array<std::optional<deluge::gui::ui::note_edit::Press>, deluge::gui::ui::note_edit::kSlots> presses{};
		/// The slot of the held press each entry copies; none for an entry read from the clip.
		std::array<std::optional<uint8_t>, deluge::gui::ui::note_edit::kSlots> slots{};
	};

	// note editor
	bool enterNoteEditor();
	/// @brief The targets for @p notes, at most `note_edit::kSlots` of them.
	NoteEditTargets note_edit_targets(std::span<const deluge::project::NoteSpan> notes);
	/// @brief Put the held presses' copies in @p targets back in their slots; an entry read from the clip is read
	///        again by each edit.
	void store_note_edit_targets(const NoteEditTargets& targets);
	void exitNoteEditor();
	void handleNoteEditorEditPadAction(int32_t x, int32_t y, int32_t on);
	void deselectNoteAndGoUpOneLevel();
	ActionResult handleNoteEditorVerticalEncoderAction(int32_t offset);
	ActionResult handleNoteEditorHorizontalEncoderAction(int32_t offset);
	ActionResult handleNoteEditorButtonAction(deluge::hid::Button b, bool on);

	/// @return The square under the press in @p slot, as read when the press or an edit last read its row; not valid
	///         for an empty slot.
	[[nodiscard]] const SquareInfo& press_square(uint8_t slot) const { return press_squares_[slot]; }

	// adjust note parameters
	/// @brief The note-param engine: change @p change's param on every note @p notes reach, with legacy's popups and
	///        undo filing. Every caller (the held-note encoders, the fill button, the menu's note editor through the
	///        host) comes here.
	void change_notes(std::span<const deluge::project::NoteSpan> notes, deluge::project::NoteParamChange change);
	void adjustVelocity(std::span<const deluge::project::NoteSpan> notes, int32_t velocityChange,
	                    bool display_value = true);
	void updateVelocityValue(int32_t& velocityValue, int32_t newVelocity);
	void displayVelocity(int32_t velocityValue, int32_t velocityChange);
	void popupVelocity(char const* displayString);

	void handleProbabilityOrIteranceEditing(int8_t offset, bool editNoteRow);
	Note* getLeftMostNotePressed();
	void adjustNoteParameterValue(std::span<const deluge::project::NoteSpan> notes, int32_t withOffset,
	                              int32_t withFinalValue, int32_t changeType, int32_t parameterMinValue,
	                              int32_t parameterMaxValue, bool allowTogglingBetweenPresetsAndCustom = true);

	// other note functions
	void editNoteRepeat(int32_t offset);

	// pulse selected note
	void pulseSelectedNote();

	// note row editor
	/// @param onPlayDirection Land the menu on PLAY DIRECTION (the sequence-direction shortcut).
	bool enterNoteRowEditor(bool onPlayDirection = false);
	void exitNoteRowEditor();
	bool handleNoteRowEditorPadAction(int32_t x, int32_t y, int32_t on);
	bool handleNoteRowEditorMainPadAction(int32_t x, int32_t y, int32_t on);
	void handleNoteRowEditorAuditionPadAction(int32_t y);
	void copyNotesToFile(Serializer& writer, bool selectedDrumOnly = false);
	Error pasteNotesFromFile(Deserializer& reader, bool overwriteExisting, bool noScaling, bool previewOnly,
	                         bool selectedDrumOnly);
	void patternPreview();
	ActionResult handleNoteRowEditorVerticalEncoderAction(int32_t offset);
	ActionResult handleNoteRowEditorHorizontalEncoderAction(int32_t offset);
	ActionResult handleNoteRowEditorButtonAction(deluge::hid::Button b, bool on);

	// adjust note row parameters
	/// @brief The row-param engine: change @p change's param on @p row and every note on it, with legacy's popups and
	///        undo filing; a `PitchRow` gets its row first.
	/// @return Whether the row was there, or made, to edit.
	bool change_row(deluge::project::RowTarget row, deluge::project::RowParamChange change);
	/// @brief The row @p row names on the current clip, its stack built in @p memory (`MODEL_STACK_MAX_SIZE` bytes):
	///        with @p create, a `PitchRow`'s row is made. Null for a row the current clip does not hold.
	ModelStackWithNoteRow* note_edit_row(void* memory, deluge::project::RowTarget row, bool create);
	/// @brief The selected row, for a write to it: its stack built in @p memory, its row made first for a melodic pitch
	///        with none yet. Null with no row selected or none the clip can hold.
	ModelStackWithNoteRow* selected_row_for_write(void* memory);
	/// @brief Whether pad row @p y can be edited as a row: it shows one, or a melodic pitch, whose row the first change
	///        makes.
	bool editable_row_at(uint8_t y);
	int32_t setNoteRowParameterValue(deluge::project::RowTarget row, int32_t withOffset, int32_t withFinalValue,
	                                 int32_t changeType, int32_t parameterMinValue, int32_t parameterMaxValue,
	                                 bool allowTogglingBetweenPresetsAndCustom = true);
	// other note row functions
	ModelStackWithNoteRow* createNoteRowForYDisplay(ModelStackWithTimelineCounter* modelStack, int32_t yDisplay);
	ModelStackWithNoteRow* getOrCreateNoteRowForYDisplay(ModelStackWithTimelineCounter* modelStack, int32_t yDisplay);
	/// @brief A held audition's Euclidean turn: @p row's events changed by @p offset (its row made first for a melodic
	///        pitch with none), the vertical turns blocked until the next press.
	void commandEuclidean(deluge::project::RowTarget row, int32_t offset);
	/// @brief The count of @p row's Euclidean events shown, nothing changed.
	void show_euclidean_events(deluge::project::RowTarget row);
	void editNumEuclideanEvents(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay);
	/// @brief A held audition's horizontal turn: @p row's length changed by @p offset squares (its row made first for a
	///        melodic pitch with none), unless a rotate just blocked the turns.
	void editNoteRowLength(deluge::project::RowTarget row, int32_t offset);
	/// @brief A held audition's turn with the horizontal encoder pressed: @p row's notes rotated by @p offset squares;
	///        a pitch with no row shows the direction only.
	void rotateNoteRowHorizontally(deluge::project::RowTarget row, int32_t offset);
	/// @brief The row pad row @p y of the current clip shows: its address; on a melodic clip with no bound row there,
	///        the pitch it shows; on a kit's pad row with no row, an address that names none.
	[[nodiscard]] deluge::project::RowTarget row_target_at(uint8_t y);
	/// @brief The pad row @p row shows on the current clip, which may be off screen: the selected row's own; a kit
	///        row's place less the clip's scroll; a melodic row or pitch through the clip's pitch-to-row mapping. None
	///        for a row the current clip does not hold.
	[[nodiscard]] std::optional<int32_t> row_display_y(const deluge::project::RowTarget& row);
	/// @brief @p row's mute pad pressed, as on the pad, when the row shows on screen; on a kit, an address that names
	///        no row is the press on a pad row with none.
	void mute_row(deluge::project::RowTarget row);
	void editNoteRowLength(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay);
	void noteRowChanged(InstrumentClip* clip, NoteRow* noteRow) override;

	// blink selected note row
	void blinkSelectedNoteRow(int32_t whichMainRows = 0);
	void resetSelectedNoteRowBlinking();

	const char* getFillString(uint8_t fill);

	// public for velocity keyboard view to access
	void enterDrumCreator(ModelStackWithNoteRow* modelStack, bool doRecording = false);
	/// @brief Make a new sample drum on @p modelStack's row, named and added to the kit, its params backed up and taken
	///        by the row: the drum creator's model half, before it opens the file browser or the recorder.
	/// @param modelStack  The row.
	/// @param doRecording Whether the drum is for a recording (its name's prefix).
	/// @return The drum, or nullptr where it could not be made (the error is shown).
	SoundDrum* createDrumForRow(ModelStackWithNoteRow* modelStack, bool doRecording);

private:
	/// @brief A held press's note's MPE, taken up while a vertical scroll carries the note to another row.
	struct MpeCapture {
		std::array<StolenParamNodes, kNumExpressionDimensions> stolen{};
		bool cached = false; ///< the note's MPE has been taken up
	};
	/// Per press slot; emptied when the slot's press begins and freed when it ends.
	std::array<MpeCapture, kEditPadPressBufferSize> mpe_capture_{};
	/// Per press slot, the square under the press; invalid while the slot is empty.
	std::array<SquareInfo, kEditPadPressBufferSize> press_squares_{};
	/// @brief Free what @p slot's MPE capture holds and empty its square.
	void clear_press_caches(uint8_t slot);
	/// @brief Read @p noteRow's squares into the square of every press held on pad row @p yDisplay.
	void read_press_squares(NoteRow& noteRow, int32_t effectiveLength, uint8_t yDisplay);

	bool doneAnyNudgingSinceFirstEditPadPress{};
	bool offsettingNudgeNumberDisplay{};

	uint8_t flashScaleModeLedErrorCount{};

	Drum* drumForNewNoteRow{};
	uint8_t yDisplayOfNewNoteRow{};

	int32_t quantizeAmount{};
	uint32_t timeSongButtonPressed{};
	// Set once a held Session button passes the long-press threshold, so short presses never flash macro colours into
	// the sidebar on their way to Session view.
	bool sessionMacroSidebarActive{};

	std::array<RGB, kDisplayHeight> rowColour{};
	std::array<RGB, kDisplayHeight> rowTailColour{};
	std::array<RGB, kDisplayHeight> rowBlurColour{};

	friend class deluge::gui::shell_host::HostNoteWrites;

	/// @brief Whether a mute pad's press may select its kit row's drum: not while stuttering, nor while the automation
	///        view's note editor or the note-row editor holds the selected row.
	[[nodiscard]] bool may_select_drum_on_mute();
	/// @brief A kit's mute pad pressed on a pad row with no row: the drum deselected, as `may_select_drum_on_mute`
	///        allows.
	void mute_pad_with_no_row();
	/// @brief The mute pad's press on @p model_stack's row: its mute toggled, a kit row's drum selected as
	///        `may_select_drum_on_mute` allows, its pad row @p y_display repainted when on screen.
	void toggle_row_mute(ModelStackWithNoteRow* model_stack, int32_t y_display);

	/// @brief What a press on a square found or made there: the square's type (`SQUARE_NEW_NOTE` for a note made, 0
	///        when memory ran out) and its first and last notes.
	struct SquarePlacement {
		uint8_t type = 0;
		Note* first = nullptr;
		Note* last = nullptr;
	};
	/// @brief The placement of a press: a note @p length long made at @p square_start when the square from there,
	///        @p square_width wide, holds none (the other screens' too when the clip wrap-edits), else the notes it
	///        holds. @p extend_previous lengthens the note before an empty square into it instead.
	SquarePlacement place_square(ModelStackWithNoteRow* model_stack, int32_t square_start, int32_t square_width,
	                             int32_t length, Action* action, bool extend_previous);
	/// @brief The tail: the note at @p note_start_pos, @p old_length long, made @p new_length long, no further than the
	///        next note, on every screen when the clip wrap-edits. @return The length it now has.
	int32_t set_note_length(ModelStackWithNoteRow* model_stack, int32_t note_start_pos, int32_t old_length,
	                        int32_t new_length, Action* action);
	/// @brief The removal of a tapped square: its notes cleared from @p square_start, @p square_width wide, with their
	/// MPE,
	///        on every screen when the clip wrap-edits, as one NOTE_EDIT step.
	void clear_square(ModelStackWithNoteRow* model_stack, int32_t square_start, int32_t square_width);
	/// @brief Where a nudged note went: its new position, or its old one when it did not move.
	struct NoteNudge {
		int32_t pos = 0;
		bool moved = false;
		Error error = Error::NONE; ///< the nudge's own failure, which the caller shows
	};
	/// @brief The held-note horizontal turn on one note: the note at @p pos nudged by @p offset ticks (wrapping in the
	///        row) unless a note sits where it would land; an @p offset of 0 only answers where it is.
	NoteNudge nudge_note(ModelStackWithNoteRow* model_stack, int32_t pos, int32_t offset);

	// note functions
	void nudgeNotes(int32_t offset);
	void displayProbability(uint8_t probability, bool prevBase);
	void displayIterance(deluge::project::Iterance iterance);
	void displayFill(uint8_t mode);

	// note editor functions
	// note editor selected / remembered note targets
	Note* get_remembered_note(int32_t selection_index = -1);
	ModelStackWithNoteRow* get_note_edit_row(ModelStackWithTimelineCounter* model_stack, const NoteEditTargets& targets,
	                                         uint8_t i);
	/// @brief The current clip's row the remembered press @p selection_index is on, and its place there; nullptr when
	///        the clip no longer holds it.
	NoteRow* remembered_row(int32_t selection_index, int32_t* place = nullptr);

	// note editor selected note pulsing
	void render_selected_note_pulse(uint32_t which_rows, RGB image[][kDisplayWidth + kSideBarWidth]);
	void render_selected_square_pulse(int32_t selection_index, uint32_t which_rows,
	                                  RGB image[][kDisplayWidth + kSideBarWidth], uint32_t* pulsed_columns);
	void stopSelectedNotePulsing();
	int32_t note_pulse_progress = 1;
	bool note_pulse_increasing = true;
	RGB note_pulse_base_colours[kDisplayHeight][kDisplayWidth]{};
	bool updating_note_pulse_directly = false;

	// note row functions
	void copyNotes(Serializer* writer, bool selectedDrumOnly = false);
	void pasteNotes(bool overwriteExisting = true, bool pasteFromFile = false, bool noScaling = false,
	                bool previewOnly = false, bool selectedDrumOnly = false);
	void deleteCopiedNoteRows();
	CopiedNoteRow* firstCopiedNoteRow;
	int32_t copiedScreenWidth{};
	ScaleType copiedScaleType{};
	int16_t copiedYNoteOfBottomRow{};

	void rotateNoteRowHorizontally(ModelStackWithNoteRow* modelStack, int32_t offset, int32_t yDisplay,
	                               bool shouldDisplayDirectionEvenIfNoNoteRow = false);

	Drum* getNextDrum(Drum* oldDrum, bool mayBeNone = false);
	Drum* flipThroughAvailableDrums(int32_t newOffset, Drum* drum, bool mayBeNone = false);
	NoteRow* getOrCreateEmptyNoteRowForKit(ModelStackWithTimelineCounter* modelStack, int32_t yDisplay,
	                                       int32_t* getIndex = nullptr);
	void createDrumForAuditionedNoteRow(DrumType drumType);
	bool isRowAuditionedByInstrument(int32_t yDisplay);

	// TEMPO encoder commands
	void commandQuantizeNotes(int8_t offset, NudgeMode nudgeMode);
	void commandStartQuantize(int8_t offset, NudgeMode nudgeMode);
	void silenceAllAuditions();

	// auditionPadAction functions
	Drum* getAuditionedDrum(int32_t velocity, int32_t yDisplay, bool shiftButtonDown, Instrument* instrument,
	                        ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                        ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip);
	void recordNoteOff(int32_t yDisplay, ModelStackWithNoteRow* modelStackWithNoteRowOnCurrentClip);
	int32_t getVelocityToSound(int32_t velocity);
};

extern InstrumentClipView instrumentClipView;

namespace deluge::gui::ui {
/// @brief Let go of row @p y's held audition through @p surface's view, the one that took the press: the automation
///        view's handler for its surfaces, else the instrument clip view's. Defined with the automation view's other
///        glue (`shell_automation_glue.cpp`), so neither view names the other.
/// @return The handler's answer.
ActionResult audition_release_on(note_edit::Surface surface, uint8_t y);
} // namespace deluge::gui::ui
