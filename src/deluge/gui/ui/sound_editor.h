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
#include "gui/menu_item/menu_item.h"
#include "gui/ui/ui.h"
#include "hid/button.h"
#include "modulation/arpeggiator.h"
#include <string>

#define SHORTCUTS_VERSION_1 0
#define SHORTCUTS_VERSION_3 1
#define NUM_SHORTCUTS_VERSIONS 2

extern void enterEditor();
extern void enterSaveSynthPresetUI();

class Drum;
class Sound;
class Source;
class ParamManagerForTimeline;
class InstrumentClip;
class SideChain;
class Arpeggiator;
class MultisampleRange;
class Clip;
class SampleHolder;
class SampleControls;
class ModControllableAudio;
class ModelStackWithThreeMainThings;
class AudioFileHolder;
class MIDICable;

namespace deluge::gui::menu_item {
class Submenu;
class HorizontalMenu;
enum class RangeEdit : uint8_t;
} // namespace deluge::gui::menu_item

namespace deluge::gui {

class SoundEditor final : public UI {
public:
	SoundEditor();
	bool opened() override;
	void focusRegained() override;
	void displayOrLanguageChanged() final;
	bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) override;
	Sound* currentSound;
	bool allowsNoteTails;
	ModControllableAudio* currentModControllable;
	int8_t currentSourceIndex;
	Source* currentSource;
	ParamManagerForTimeline* currentParamManager;
	SideChain* currentSidechain;
	ArpeggiatorSettings* currentArpSettings;
	::MultiRange* currentMultiRange;
	SampleControls* currentSampleControls;
	VoicePriority* currentPriority;
	int16_t currentMultiRangeIndex;
	MIDICable* currentMIDICable;
	deluge::gui::menu_item::RangeEdit editingRangeEdge;
	bool haveRenderedPads{false};

	ActionResult buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) override;
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	ActionResult verticalEncoderAction(int32_t offset, bool inCardRoutine) override;
	void modEncoderAction(int32_t whichModEncoder, int32_t offset) override;
	void modEncoderButtonAction(uint8_t whichModEncoder, bool on) override;
	ActionResult horizontalEncoderAction(int32_t offset) override;
	void scrollFinished() override;
	static bool editingKit();

	/// whether the sound editor is editing a kit's global stuff. Matches affect entire at time of opening
	bool editingKitAffectEntire() const;

	/// returns whether the sound editor should open to edit a kit's global stuff. Matches affect entire when called
	static bool shouldEditKitAffectEntire();
	bool editingKitRow();
	void setCurrentSource(int32_t sourceIndex);

	bool should_render_shortcut_overlay();
	bool in_sound_editor();
	bool renderMainPads(uint32_t whichRows, RGB image[kDisplayHeight][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[kDisplayHeight][kDisplayWidth + kSideBarWidth],
	                    bool drawUndefinedArea = false) override;
	static void renderMainShortcutsOnly(ModControllableAudio* forThing, RGB image[][kDisplayWidth + kSideBarWidth],
	                                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool doKitAffectEntire);

	ActionResult timerCallback() override;
	void setupShortcutBlink(int32_t x, int32_t y, int32_t frequency, int32_t colour = 0L);
	bool findPatchedParam(int32_t paramLookingFor, int32_t* xout, int32_t* yout, bool* isSecondLayerParamOut);
	void updateSourceBlinks(MenuItem* currentItem);
	void resetSourceBlinks();

	uint8_t navigationDepth;
	uint8_t patchingParamSelected;
	uint8_t currentParamShortcutX;
	uint8_t currentParamShortcutY;
	uint8_t currentParamColour;
	uint8_t paramShortcutBlinkFrequency;
	uint32_t shortcutBlinkCounter;

	/// The held shortcut pad whose name the 7SEG scrolls once the hold time has passed, or kNoSelection
	uint8_t namedShortcutX = kNoSelection;
	uint8_t namedShortcutY = kNoSelection;
	bool shortcutPadNameShowing = false;

	uint32_t timeLastAttemptedAutomatedParamEdit;

	int8_t numberScrollAmount;
	uint32_t numberEditSize;
	int8_t numberEditPos;

	uint8_t shortcutsVersion;

	static constexpr int32_t kNavigationRecordSize = 16;
	MenuItem* menuItemNavigationRecord[kNavigationRecordSize];
	// Puts newItem one level below the menu at depth `parentDepth` and makes it the current level.
	void pushNavigationRecord(int32_t parentDepth, MenuItem* newItem);

	bool shouldGoUpOneLevelOnBegin;
	bool secondLayerShortcutsToggled;

	bool programChangeReceived(MIDICable& cable, uint8_t channel, uint8_t program) { return false; }
	bool midiCCReceived(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value);
	bool pitchBendReceived(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2);
	void selectEncoderAction(int8_t offset) override;
	bool canSeeViewUnderneath() override { return true; }
	/// What a kit's menu edits: the kit's global stuff, or its selected drum
	enum class KitTarget {
		/// AFFECT ENTIRE decides, as it is now - unless the sound editor is open, when it keeps what it edits
		FROM_AFFECT_ENTIRE,
		KIT,
		DRUM,
	};
	bool setup(Clip* clip = nullptr, const MenuItem* item = nullptr, int32_t sourceIndex = 0,
	           KitTarget kitTarget = KitTarget::FROM_AFFECT_ENTIRE);
	void enterOrUpdateSoundEditor(bool on);
	void blinkShortcut();
	ActionResult potentialShortcutPadAction(int32_t x, int32_t y, bool on);
	/// With Shortcut Pad Names on, starts the wait before the name of the menu item this pad opened scrolls (7SEG only)
	void shortcutPadHeld(int32_t x, int32_t y);
	/// Scrolls that name, if the pad is still held once the wait is over
	void showShortcutPadName();
	/// Goes back to showing the value, if the name is showing
	void hideShortcutPadName();
	/// Stops waiting for or showing the name, without redrawing
	void forgetShortcutPadName();
	/// Shows the current item's automated value, unless a held shortcut pad's name is showing
	void displayAutomation();
	bool editingReverbSidechain();
	MenuItem* getCurrentMenuItem();
	bool inSettingsMenu();
	ActionResult exitUI() override { return exitCompletely(); };
	ActionResult exitCompletely();
	void goUpOneLevel();
	void enterSubmenu(MenuItem* newItem, MenuItem* navigatedBackwardFrom = nullptr);
	bool pcReceivedForMidiLearn(MIDICable& cable, int32_t channel, int32_t program) override;
	bool noteOnReceivedForMidiLearn(MIDICable& cable, int32_t channel, int32_t note, int32_t velocity) override;
	void markInstrumentAsEdited();
	/// Checks ONLY the basic top level shortcut. Does not handle layers or whether patch cables are possible
	static std::tuple<MenuItem*, bool> get_basic_shortcut_action(int32_t x, int32_t y, bool doKitAffectEntire);
	static bool editingCVOrMIDIClip();
	static bool editingNonAudioDrumRow();
	static bool editingNothing();
	static bool editingMidiDrumRow();
	static bool editingGateDrumRow();
	bool isUntransposedNoteWithinRange(int32_t noteCode);
	void setCurrentMultiRange(int32_t i);
	void possibleChangeToCurrentRangeDisplay();
	/// The keyboard zone the menus are currently working on for the given source: the zone the editor
	/// holds, or the only zone of a single-zone source. -1 if there isn't one.
	int32_t getCurrentZoneIndex(int32_t sourceId);
	/// Appends the current keyboard zone to `out` as " C3-F#4" (or " -C4" / " C#4-" for the bottom
	/// and top zones), so a menu title can say which zone its edits apply to. Does nothing unless the
	/// given source has more than one zone, so single-zone sources keep their plain titles.
	void appendCurrentZoneDescription(std::string& out, int32_t sourceId);
	/// True while the note-range picker is the screen we're on. A menu item's
	/// checkPermissionToBeginSession() runs before the new screen is pushed, so an item that asks for
	/// the picker can use this to tell "the user just picked a zone for me" from "the user is opening
	/// me afresh and needs the picker".
	bool inNoteRangePicker();
	MenuPermission checkPermissionToBeginSessionForRangeSpecificParam(Sound* sound, int32_t whichThing,
	                                                                  ::MultiRange** previouslySelectedRange);
	void setupExclusiveShortcutBlink(int32_t x, int32_t y);
	void setShortcutsVersion(int32_t newVersion);
	ModelStackWithThreeMainThings* getCurrentModelStack(void* memory);

	void cutSound();
	AudioFileHolder* getCurrentAudioFileHolder();
	void mpeZonesPotentiallyUpdated();

	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;

	// ui
	UIType getUIType() override { return UIType::SOUND_EDITOR; }

	bool selectedNoteRow;

	// Note / Note Row Editor
	bool inNoteEditor();
	bool inNoteRowEditor();
	void toggleNoteEditorParamMenu(int32_t on);
	void updatePadLightsFor(MenuItem* item);

	// Horizontal menus
	deluge::gui::menu_item::HorizontalMenu* maybeGetParentMenu(MenuItem* item);
	std::optional<std::span<deluge::gui::menu_item::HorizontalMenu* const>>
	getCurrentHorizontalMenusChain(bool checkNavigationDepth = true);

private:
	/// Whether the open menu edits a kit's global stuff rather than its selected drum. Only setup() decides it,
	/// so the menu shown and what it edits always agree
	bool setupKitGlobalFXMenu;
	/// Whether a kit's menu would edit the kit's global stuff: what the open menu edits, or, with the sound editor
	/// closed, what AFFECT ENTIRE says
	bool wouldEditKitAffectEntire();

	/// Setup shortcut blinking by finding the given menu item in the provided item map
	void setupShortcutsBlinkFromTable(MenuItem const* currentItem,
	                                  MenuItem const* const items[kDisplayWidth][kDisplayHeight]);
	bool beginScreen(MenuItem* oldMenuItem = nullptr);
	void endScreen();
	uint8_t getActualParamFromScreen(uint8_t screen);
	void setLedStates();
	ActionResult handleAutomationViewPadAction(int32_t x, int32_t y, int32_t velocity);
	bool isEditingAutomationViewParam();
	void handlePotentialParamMenuChange(deluge::hid::Button b, bool inCardRoutine, MenuItem* previousItem,
	                                    MenuItem* currentItem, bool isHorizontalMenu);

	uint8_t sourceShortcutBlinkFrequencies[2][kDisplayHeight];
	uint8_t sourceShortcutBlinkColours[2][kDisplayHeight];
	bool source_shortcut_blink_alternates[2][kDisplayHeight];
};

extern SoundEditor soundEditor;

} // namespace deluge::gui

using deluge::gui::SoundEditor;
using deluge::gui::soundEditor;
