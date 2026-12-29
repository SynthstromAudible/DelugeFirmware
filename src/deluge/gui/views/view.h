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
#include "gui/colour/colour.h"
#include "hid/button.h"
#include "model/model_stack.h"
#include "modulation/params/param.h"
#include "processing/audio_output.h"
#include <cstdint>

class InstrumentClip;
class NoteRow;
class ModControllable;
class ParamManagerForTimeline;
class ParamManagerForTimeline;
class MelodicInstrument;
class Drum;
class Instrument;
class TimelineCounter;
class Clip;
class Output;
class AudioClip;
class ModelStackWithThreeMainThings;
class ParamManagerForTimeline;
class LearnedMIDI;
class Kit;
namespace deluge::gui {

class UI;
class RootUI;

// A view is where the user can interact with the pads - song view, Clip view, automation view and keyboard view.
// (Is that still a good description? This class is a bit of a mishmash of poorly organised code, sorry.)

/// Assorted utilities for manging the user interface.
/// What navigateThroughPresetsForInstrumentClip() may do with a MIDI clip's routing to transpose (#5356)
enum class TransposeRouting : uint8_t {
	KEEP,  ///< SELECT: never route to transpose, and leave a clip that's routed there alone
	LEAVE, ///< Route the clip back to a MIDI channel, as SELECT turned right would
	ENTER, ///< Route the clip to transpose, if the same rules as for a channel allow it
};

class View {
public:
	View();
	void focusRegained();
	ActionResult buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine);
	void setTimeBaseScaleLedState();
	void setLedStates();

	// The triplets button's latch of the shown synth's sustain, as the Triplets button community setting can have it
	/// Whether the triplets button's press or release goes to sustainLatchButtonAction(), not triplets view: it
	/// latches as it's pressed now, or it's being released from latching.
	bool tripletsButtonLatches(bool on);
	/// The triplets button latching the shown synth's sustain, as its sustain pedal (CC 64) does, as sticky shift
	/// works: a short press latches, or lets go if latched, and a long press latches only while it's held.
	void sustainLatchButtonAction(bool on);
	/// Whether the triplets button's LED shows the latch, not triplets view.
	bool tripletsLEDShowsLatch();
	/// Shows the latch on the triplets button's LED, if it shows the latch.
	void setSustainLatchLEDState();

	void clipStatusMidiLearnPadPressed(bool on, Clip* whichLoopable);
	void noteRowMuteMidiLearnPadPressed(bool on, NoteRow* whichNoteRow);
	void endMidiLearnPressSession(MidiLearn newThingPressed = MidiLearn::NONE);
	void noteOnReceivedForMidiLearn(MIDICable& cable, int32_t channel, int32_t note, int32_t velocity);
	void pcReceivedForMIDILearn(MIDICable& cable, int32_t channel, int32_t pc) {}
	void ccReceivedForMIDILearn(MIDICable& cable, int32_t channel, int32_t cc, int32_t value);
	void drumMidiLearnPadPressed(bool on, Drum* drum, Kit* kit);
	void instrumentMidiLearnPadPressed(bool on, Instrument* instrument);
	void sectionMidiLearnPadPressed(bool on, uint8_t section);
	void midiLearnFlash();
	void setModLedStates();
	int32_t getModKnobMode();
	void modEncoderAction(int32_t whichModEncoder, int32_t offset);
	void modEncoderButtonAction(uint8_t whichModEncoder, bool on);
	void modButtonAction(uint8_t whichButton, bool on);
	void setKnobIndicatorLevels();
	void setKnobIndicatorLevel(uint8_t whichModEncoder);
	static int32_t convertPatchCableKnobPosToIndicatorLevel(int32_t knob_pos);
	void setActiveModControllableTimelineCounter(TimelineCounter* playPositionCounter,
	                                             bool shouldSendMidiFeedback = true);
	void setActiveModControllableWithoutTimelineCounter(ModControllable* modControllable, ParamManager* paramManager);
	void cycleThroughReverbPresets();
	char const* getReverbPresetDisplayName(int32_t preset);
	int32_t getCurrentReverbPreset();
	void setModRegion(uint32_t pos = 0xFFFFFFFF, uint32_t length = 0, int32_t noteRowId = 0, uint32_t rowLength = 0);
	// Called for every automated parameter value change during playback, from the audio routine. It only
	// records a change to a parameter which may be on display; the UI routine then starts the display and
	// MIDI feedback timers (see handleParamAutomationNotice()), so no GUI code runs on the audio path.
	void notifyParamAutomationOccurred(ParamManager* paramManager, bool updateModLevels = true) {
		uint8_t mod_levels = updateModLevels ? kParamNoticeModLevels : 0;
		if (paramManager == activeModControllableModelStack.paramManager) {
			paramAutomationNotice_ |= kParamNoticeActive | mod_levels;
		}
		else if (paramManager == soundEditorParamManager_) {
			paramAutomationNotice_ |= kParamNoticeSoundEditor | mod_levels;
		}
	}
	// Playback started: the gold knobs' indicators show the values playing (setKnobIndicatorLevels()), which nothing
	// playing may change to show them, e.g. automation of one value the whole clip. The UI timer shows them, as an
	// automation change.
	void notifyPlaybackStarted() { notifyParamAutomationOccurred(activeModControllableModelStack.paramManager); }
	// From the UI routine.
	void handleParamAutomationNotice() {
		if (paramAutomationNotice_ != 0) {
			startParamAutomationTimers();
		}
	}
	// The sound editor's parameter manager, which notifyParamAutomationOccurred() compares against.
	void setSoundEditorParamManager(ParamManager* paramManager) { soundEditorParamManager_ = paramManager; }
	void displayAutomation();
	void displayOutputName(Output* output, bool doBlink = true, Clip* clip = nullptr);
	void instrumentChanged(ModelStackWithTimelineCounter* modelStack, Instrument* newInstrument);
	void navigateThroughPresetsForInstrumentClip(int32_t offset, ModelStackWithTimelineCounter* modelStack,
	                                             bool doBlink = false,
	                                             TransposeRouting transposeRouting = TransposeRouting::KEEP);
	/// Routes a MIDI clip to transpose or back to a MIDI channel, for its Actions menu. Returns whether it changed.
	bool setClipRoutedToTranspose(ModelStackWithTimelineCounter* modelStack, bool on);
	void navigateThroughAudioOutputsForAudioClip(int32_t offset, AudioClip* clip, bool doBlink = false);
	bool changeOutputType(OutputType newOutputType, ModelStackWithTimelineCounter* modelStack, bool doBlink = false);
	void drawOutputNameFromDetails(OutputType outputType, int32_t slot, int32_t subSlot, char const* name,
	                               bool isNameEmpty, bool editedByUser, bool doBlink, Clip* clip = nullptr);
	void startMIDILearn();
	void endMIDILearn();
	[[nodiscard]] RGB getClipMuteSquareColour(Clip* clip, RGB thisColour, bool allowMIDIFlash = true);
	ActionResult clipStatusPadAction(Clip* clip, bool on, int32_t yDisplayIfInSessionView = -1);
	void flashPlayEnable();
	void flashPlayDisable();
	void flashPlayRoutine();

	void activateMacro(uint32_t y);
	Clip* findNextClipForOutput(Output* output);
	bool renderMacros(int32_t column, uint32_t y, int32_t selectedMacro, RGB image[][kDisplayWidth + kSideBarWidth],
	                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]);

	// MIDI learn stuff
	MidiLearn thingPressedForMidiLearn = MidiLearn::NONE;
	bool deleteMidiCommandOnRelease;
	bool midiLearnFlashOn;
	bool shouldSaveSettingsAfterMidiLearn;

	LearnedMIDI* learnedThing;
	Instrument* instrumentPressedForMIDILearn;
	Drum* drumPressedForMIDILearn;

	// deceivingly this is used only while learning drums
	Kit* kitPressedForMIDILearn;

	ModelStackWithThreeMainThings activeModControllableModelStack;
	uint8_t dummy[MODEL_STACK_MAX_SIZE - sizeof(ModelStackWithThreeMainThings)];

	bool pendingParamAutomationUpdatesModLevels;

private:
	// The triplets button's press latching sustain, until its release: when it was pressed, and whether it was latched
	// before
	bool sustainLatchPressed_ = false;
	bool sustainLatchedBeforePress_ = false;
	uint32_t timeSustainLatchPressed_ = 0;

	static constexpr uint8_t kParamNoticeActive = 1;
	static constexpr uint8_t kParamNoticeSoundEditor = 2;
	static constexpr uint8_t kParamNoticeModLevels = 4;
	// Set by notifyParamAutomationOccurred() and taken by the UI routine.
	uint8_t paramAutomationNotice_ = 0;
	ParamManager* soundEditorParamManager_ = nullptr;
	void startParamAutomationTimers();

public:
	bool clipArmFlashOn;
	bool blinkOn;

	uint32_t timeSaveButtonPressed;

	int32_t modNoteRowId;
	uint32_t modPos;
	// 0 if not currently editing a region / step / holding a note. If you're gonna refer to this, you absolutely have
	// to first check that the TimelineCounter you're thinking of setting some automation on
	// == activeModControllableTimelineCounter
	uint32_t modLength;
	// The length of the row the held notes are on, round whose end their region wraps to its start
	uint32_t modRowLength;

	int32_t calculateKnobPosForDisplay(deluge::modulation::params::Kind kind, int32_t paramID, int32_t knobPos);
	/// What a knob turn on held note pads is doing to the param, shown in the value popup
	enum class HeldPadEdit : uint8_t {
		NONE,
		NOTE_LOCK,  // Locking it on the held notes
		AUTOMATING, // It can't be locked, so step-automating it over the held notes
	};
	void displayModEncoderValuePopup(deluge::modulation::params::Kind kind, int32_t paramID, int32_t newKnobPos,
	                                 PatchSource source1 = PatchSource::NONE, PatchSource source2 = PatchSource::NONE,
	                                 HeldPadEdit heldPadEdit = HeldPadEdit::NONE);
	void flushPendingModEncoderValuePopup();
	void potentiallyMakeItHarderToTurnKnob(int32_t whichModEncoder, ModelStackWithAutoParam* modelStackWithParam,
	                                       int32_t newKnobPos);
	void sendMidiFollowFeedback(ModelStackWithAutoParam* modelStackWithParam = nullptr, int32_t knobPos = kNoSelection,
	                            bool isAutomation = false);

	// vu meter rendering
	bool displayVUMeter;
	bool potentiallyRenderVUMeter(RGB image[][kDisplayWidth + kSideBarWidth]);
	void potentiallyRenderAndSendVUMeter();

	void getParameterNameFromModEncoder(int32_t whichModEncoder, char* parameterName);

	bool isClipContext();
	// The active controls as an audio output's, or none for a MIDI or CV clip's, which aren't (NonAudioInstrument).
	ModControllableAudio* activeAudioControls();

	int32_t calculateKnobPosForModEncoderTurn(ModelStackWithAutoParam* modelStackWithParam, int32_t knobPos,
	                                          int32_t offset);

private:
	void clearModEncoderCenterHolds();
	void instrumentBeenEdited();

	// vu meter rendering
	int32_t getMaxYDisplayForVUMeter(float level);
	int32_t cachedMaxYDisplayForVUMeterL;
	int32_t cachedMaxYDisplayForVUMeterR;
	void renderVUMeter(int32_t maxYDisplay, int32_t xDisplay, RGB thisImage[][kDisplayWidth + kSideBarWidth]);
	bool renderedVUMeter;
	bool vuMeterImageChanged{false}; // Since potentiallyRenderAndSendVUMeter() last sent it

	// mod encoder action
	void modEncoderAction_nonExistentParam(int32_t whichModEncoder, int32_t offset,
	                                       ModelStackWithAutoParam* modelStackWithParam);
	void modEncoderAction_existentParam(int32_t whichModEncoder, int32_t offset,
	                                    ModelStackWithAutoParam* modelStackWithParam, bool noteTailsAllowedBefore);
	// The parameter a gold knob controls. forEdit creates a route or MIDI CC the clip lacks, unless a linked edit will.
	ModelStackWithAutoParam* getModelStackWithParam(int32_t whichModEncoder, bool& noteTailsAllowedBefore,
	                                                bool forEdit = true);

	// mod encoder button action
	void modEncoderButtonAction_deleteAutomation(uint8_t whichModEncoder);
	void modEncoderButtonAction_changeModControllable(uint8_t whichModEncoder, bool on);

	// Timing constants for display arbitration in displayModEncoderValuePopup (in AudioEngine sample units)
	static constexpr uint32_t MIN_DISPLAY_OWNERSHIP_TIME = kSampleRate; // 1 second (minimum juggling time)
	static constexpr uint32_t DISPLAY_TIMEOUT = kSampleRate / 4;        // 0.25 seconds (ball drop timeout)
	static constexpr uint32_t MIN_UPDATE_INTERVAL = kSampleRate / 22;   // ~45ms (minimum perceptible update frequency)

	bool hasPendingModEncoderValuePopup = false;
	deluge::modulation::params::Kind pendingPopupKind = deluge::modulation::params::Kind::NONE;
	int32_t pendingPopupParamID = -1;
	int32_t pendingPopupKnobPos = 0;
	PatchSource pendingPopupSource1 = PatchSource::NONE;
	PatchSource pendingPopupSource2 = PatchSource::NONE;
	HeldPadEdit pendingPopupHeldPadEdit = HeldPadEdit::NONE;
};

extern View view;

} // namespace deluge::gui

using deluge::gui::RootUI;
using deluge::gui::UI;
using deluge::gui::View;
using deluge::gui::view;
