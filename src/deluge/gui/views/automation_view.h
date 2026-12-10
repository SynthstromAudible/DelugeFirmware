/*
 * Copyright (c) 2023 Sean Ditny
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
#include "gui/views/clip_view.h"
#include "hid/button.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/note/note_row.h"
#include "model/project_bridge/owner_plugin.h"
#include "project/param_address.h"

class Action;
class Drum;
class Editor;
class AudioClip;
class Clip;
class Instrument;
class InstrumentClip;
class MidiInstrument;
class ModelStackWithAutoParam;
class ModelStackWithNoteRow;
class ModelStackWithThreeMainThings;
class ModelStackWithTimelineCounter;
class Note;
class NoteRow;
class ParamCollection;
class ParamManagerForTimeline;
namespace deluge::project {
struct ParamNode;
}
using deluge::project::ParamNode;
class PatchCableSet;
class Sound;
class SoundDrum;

namespace automation_view {
/// @brief Whether @p clip's current sound has the cable @p cableParamId (a cable's runtime param id) in the model's
/// list: the view's cable-presence read, true from the edit on, before the player follows it.
[[nodiscard]] bool cableExists(Clip& clip, int32_t cableParamId);
} // namespace automation_view

class AutomationView final : public ClipView, public InstrumentClipMinder {
public:
	AutomationView();
	bool opened() override;
	void initializeView();
	void openedInBackground();
	void focusRegained() override;

	// called by ui_timer_manager - might need to revise this routine for automation clip view since it references notes
	void graphicsRoutine() override;

	// ui
	UIType getUIType() override { return UIType::AUTOMATION; }
	UIType getUIContextType() override;
	UIModControllableContext getUIModControllableContext() override {
		return getUIContextType() == UIType::ARRANGER ? UIModControllableContext::SONG : UIModControllableContext::CLIP;
	}

	// used to identify the UI as a clip UI or not.
	ClipMinder* toClipMinder() override { return getUIContextType() == UIType::ARRANGER ? nullptr : this; }

	void setAutomationParamType();

	bool onAutomationOverview();
	bool inAutomationEditor();
	bool inNoteEditor();

	// rendering
	bool possiblyRefreshAutomationEditorGrid(Clip* clip, deluge::modulation::params::Kind paramKind, int32_t paramID);
	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true) override;
	void renderUndefinedArea(int32_t xScroll, uint32_t xZoom, int32_t lengthToDisplay,
	                         RGB image[][kDisplayWidth + kSideBarWidth],
	                         uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t imageWidth,
	                         TimelineView* timelineView, bool tripletsOnHere, int32_t xDisplay);
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;
	void clipNeedsReRendering(Clip* clip) override;
	void renderDisplay(int32_t knobPosLeft = kNoSelection, int32_t knobPosRight = kNoSelection,
	                   bool modEncoderAction = false);
	void displayAutomation(bool padSelected = false, bool updateDisplay = true);

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override {
		InstrumentClipMinder::renderOLED(canvas);
	}

	// button action
	ActionResult buttonAction(deluge::hid::Button b, bool on) override;

	// pad action
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	ActionResult auditionPadAction(InstrumentClip* clip, Output* output, OutputType outputType, int32_t yDisplay,
	                               int32_t velocity, bool shiftButtonDown);

	// horizontal encoder action
	ActionResult horizontalEncoderAction(int32_t offset) override;
	/// @brief Make @p clip exactly as long as its sample, dropping the time-stretch, with the length's popup: the X and
	///        Y chord and the menu's action over an audio clip's automation.
	/// @param clip The current clip.
	void setAudioClipLengthToSampleLength(AudioClip& clip);
	/// @brief SHIFT, X and a turn over an audio clip: its length by a square, the sample's end moved with it so the
	///        audio keeps its speed.
	/// @param clip The current clip. @param offset Signed detents.
	/// @return DEALT_WITH.
	ActionResult editAudioClipLengthWithoutTimestretching(AudioClip& clip, int32_t offset);
	/// @brief The play cursor over an audio clip: its column, or none while stopped, counting in or the clip is not
	///        playing, sent to the pad driver when it moves.
	void audioClipGraphicsRoutine();
	/// @brief `audioClipGraphicsRoutine`'s redraw while a take records linearly.
	void audioClipNeedsRendering();
	uint32_t getMaxLength() override;
	uint32_t getMaxZoom() override;
	[[nodiscard]] int32_t getNavSysId() const override;
	int32_t navSysId;

	// vertical encoder action
	ActionResult verticalEncoderAction(int32_t offset) override;
	void potentiallyVerticalScrollToSelectedDrum(InstrumentClip* clip, Output* output);

	// mod encoder action
	void modEncoderAction(int32_t whichModEncoder, int32_t offset) override;
	void modEncoderButtonAction(uint8_t whichModEncoder, bool on) override;

	// Select encoder action
	void selectEncoderAction(int8_t offset) override;
	void getLastSelectedParamShortcut(Clip* clip);      // public so menu can access it
	void getLastSelectedParamArrayPosition(Clip* clip); // public so menu can access it
	bool multiPadPressSelected;                         // public so menu can access it

	// called by melodic_instrument.cpp or kit.cpp
	void noteRowChanged(InstrumentClip* clip, NoteRow* noteRow) override;

	// called by playback_handler.cpp
	void notifyPlaybackBegun() override;

	bool interpolation;

	// public to midi follow and editor layouts can access it. @p forEdit states that the caller writes the param: a
	// cable depth's missing cable is then created; a read gets a null autoParam instead.
	ModelStackWithAutoParam*
	getModelStackWithParamForClip(ModelStackWithTimelineCounter* modelStack, Clip* clip, bool forEdit,
	                              int32_t paramID = deluge::modulation::params::kNoParamID,
	                              deluge::modulation::params::Kind paramKind = deluge::modulation::params::Kind::None);
	/// @brief The lane of @p param on @p clip; the pair overload above crosses to it.
	ModelStackWithAutoParam* getModelStackWithParamForClip(ModelStackWithTimelineCounter* modelStack, Clip* clip,
	                                                       bool forEdit, const deluge::project::PluginParam& param);
	/// @brief The lane (read, not for edit) of @p target for the clip's owner, of @p owner's plugin: the one place the
	/// view turns a target into a model stack.
	ModelStackWithAutoParam* laneFor(ModelStackWithTimelineCounter* modelStack, Clip* clip,
	                                 deluge::bridge::OwnerPlugin owner, deluge::project::ParamTarget target);

	/// @brief Select the param @p modelStack names, as a menu on it does: the clip's (or, off a clip minder, the
	/// song's) last selected param, the knob indicators from its value, and its shortcut and walk position unless it is
	/// a cable.
	/// @param modelStack The param, resolved for the clip (or the song) the menu edits.
	/// @param clipMinder Whether the root UI is a clip minder (otherwise the arranger: the song's params).
	/// @param patchSource For a cable, the source of the cable whose depth it is.
	void selectParam(ModelStackWithAutoParam* modelStack, bool clipMinder, PatchSource patchSource);

	/// @brief Whether @p modelStack names a cable depth whose cable does not exist yet: a read gets no lane, and the
	/// view treats it as an unautomated lane at zero, which an edit makes through the mod matrix.
	static bool laneAwaitsCable(const ModelStackWithAutoParam* modelStack);

	// public so the root views' host and the menu can reset it
	void initParameterSelection(bool updateDisplay = true);

	// public so the automation facts port's spec reads the lane length and the MIDI overview as the view does
	int32_t getEffectiveLength(ModelStackWithTimelineCounter* modelStack);
	uint32_t getMIDICCForAutomation(int32_t x, int32_t y) const;
	bool onArrangerView;
	/// @brief A select turn's probability or iterance popup taken down once half a second has passed since the turn,
	///        as each frame of the graphics routine does.
	/// @return Whether it took the popup down.
	bool cancelProbabilityPopupIfDue();

	// public so uiTimerManager and editor layouts can access it
	void blinkInterpolationShortcut();
	void blinkPadSelectionShortcut();

	// public so menu and editor layouts can access it
	bool onMenuView;
	UI* previousUI{}; // previous UI so you can swap back UI after exiting menu
	int32_t getAutomationParameterKnobPos(ModelStackWithAutoParam* modelStack, uint32_t pos);
	void setAutomationKnobIndicatorLevels(ModelStackWithAutoParam* modelStack, int32_t knobPosLeft,
	                                      int32_t knobPosRight);
	void resetInterpolationShortcutBlinking();
	void initPadSelection();
	void resetPadSelectionShortcutBlinking();

	/// @brief Which editor the view shows: a sound's params, or a note row's (the note editor). Written through
	///        `set_param_type`, which keeps the view's note surface with it.
	AutomationParamType automationParamType;
	/// @brief Show @p type's editor; while the view is the root it takes note edits as that editor.
	void set_param_type(AutomationParamType type);
	/// @brief Take note edits as the editor shown (`AUTOMATION_NOTES` or `AUTOMATION_PARAMS`), while the view is the
	///        root.
	void take_note_edits();
	bool getAffectEntire() override;

	// public so action logger can access it
	void resetShortcutBlinking();

	bool padSelectionOn;
	bool multiPadPressActive;
	bool middlePadPressSelected{};
	int32_t leftPadSelectedX;
	int32_t leftPadSelectedY;
	int32_t rightPadSelectedX;
	int32_t rightPadSelectedY;
	int32_t lastPadSelectedKnobPos;

private:
	void endAutomationEditPadPresses();
	// button action functions
	void handleSessionButtonAction(Clip* clip, bool on);
	void handleKeyboardButtonAction(bool on);
	void handleClipButtonAction(bool on, bool isAudioClip);
	void handleCrossScreenButtonAction(bool on);
	void handleKitButtonAction(OutputType outputType, bool on);
	void handleSynthButtonAction(OutputType outputType, bool on);
	void handleMidiButtonAction(OutputType outputType, bool on);
	void handleCVButtonAction(OutputType outputType, bool on);
	bool handleHorizontalEncoderButtonAction(bool on, bool isAudioClip);
	bool handleBackAndHorizontalEncoderButtonComboAction(Clip* clip, bool on);
	void handleVerticalEncoderButtonAction(bool on);
	void handleSelectEncoderButtonAction(bool on);
	void handleAffectEntireButtonAction(bool on);

	// edit pad action
	ActionResult handleEditPadAction(ModelStackWithAutoParam* modelStackWithParam,
	                                 ModelStackWithNoteRow* modelStackWithNoteRow, NoteRow* noteRow, Clip* clip,
	                                 Output* output, OutputType outputType, int32_t effectiveLength, int32_t x,
	                                 int32_t y, int32_t velocity, SquareInfo& squareInfo);
	bool shortcutPadAction(ModelStackWithAutoParam* modelStackWithParam, Clip* clip, Output* output,
	                       OutputType outputType, int32_t effectiveLength, int32_t x, int32_t y, int32_t velocity,
	                       int32_t xScroll, int32_t xZoom, SquareInfo& squareInfo);
	void handleParameterSelection(Clip* clip, Output* output, OutputType outputType, int32_t xDisplay,
	                              int32_t yDisplay);
	// mute pad action
	ActionResult handleMutePadAction(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                 InstrumentClip* instrumentClip, Output* output, OutputType outputType, int32_t y,
	                                 int32_t velocity);

	// audition pad action
	ActionResult handleAuditionPadAction(InstrumentClip* instrumentClip, Output* output, OutputType outputType,
	                                     int32_t y, int32_t velocity);

	// Automation View Render Functions
	void performActualRender(RGB image[][kDisplayWidth + kSideBarWidth],
	                         uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t xScroll, uint32_t xZoom,
	                         int32_t renderWidth, int32_t imageWidth, bool drawUndefinedArea = true);
	void renderAutomationOverview(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                              ModelStackWithThreeMainThings* modelStackWithThreeMainThings, Clip* clip,
	                              OutputType outputType, RGB image[][kDisplayWidth + kSideBarWidth],
	                              uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], int32_t xDisplay,
	                              bool isMIDICVDrum);
	void renderAutomationOverviewDisplay(deluge::hid::display::oled_canvas::Canvas& canvas, Output* output,
	                                     OutputType outputType);

	// Horizontal Encoder Action
	void shiftAutomationHorizontally(ModelStackWithAutoParam* modelStackWithParam, int32_t offset);

	// Select Encoder Action
	void selectGlobalParam(int32_t offset, Clip* clip);
	void selectNonGlobalParam(int32_t offset, Clip* clip);
	bool selectPatchCable(int32_t offset, Clip* clip);
	bool selectPatchCableAtIndex(Clip* clip, PatchCableSet* set, int32_t patchCableIndex, bool& foundCurrentPatchCable);
	void selectMIDICC(int32_t offset, Clip* clip);
	void selectExpressionParam(int32_t offset, Clip* clip);
	int32_t getNextSelectedParamArrayPosition(int32_t offset, int32_t lastSelectedParamArrayPosition,
	                                          int32_t numParams);
	void getLastSelectedNonGlobalParamArrayPosition(Clip* clip);
	void getLastSelectedGlobalParamArrayPosition(Clip* clip);

	void blinkShortcuts();
	void resetParameterShortcutBlinking();
	bool parameterShortcutBlinking;
	bool interpolationShortcutBlinking;
	bool padSelectionShortcutBlinking;

	// grid sized array to assign midi cc values to each pad on the grid
	void initMIDICCShortcutsForAutomation();
	uint32_t midiCCShortcutsForAutomation[kDisplayWidth][kDisplayHeight]{};
	bool midiCCShortcutsLoaded;

	bool probabilityChanged;
	uint32_t timeSelectKnobLastReleased;
	/// The audio clip cursor's column as last sent, and whether the next frame sends it whatever it is.
	int32_t audioClipLastTickSquare{};
	bool audioClipMustRedrawTickSquares{};
};

extern AutomationView automationView;

class MidiFollow;

/// @brief The MIDI CC a MIDI clip's automation overview shows at pad (@p x, @p y): the CC @p follow maps to the
/// sound shortcut there, or the expression shortcut's pseudo-CC; kNoParamID when there is none.
/// @brief What a sound's automation offers in a shortcut's or a list entry's @p target place: the target while its
///        engine plays; in DX7 mode an oscillator A param's DX7 counterpart (`instruments::classic::playing_target`),
///        as `main` reached a DX7 on oscillator 1 through oscillator A's entries; nothing for another parked param.
/// @param mode   The sound's synth mode; none for an owner that is no sound, whose targets all stand.
/// @param target The shortcut's or entry's param.
/// @return The param offered, or nullopt.
std::optional<deluge::project::ParamTarget> automationTargetFor(std::optional<SynthMode> mode,
                                                                const deluge::project::ParamTarget& target);

uint32_t automationMIDICCShortcut(const MidiFollow& follow, int32_t x, int32_t y);
