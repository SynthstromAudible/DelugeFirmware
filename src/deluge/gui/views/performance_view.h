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

#include "plugin/types/param.h"

#include "definitions_cxx.hpp"
#include "gui/views/clip_navigation_timeline_view.h"
#include "hid/button.h"
#include "modulation/params/param.h"
#include "storage/byte_channel.h"
#include "storage/storage_manager.h"
#include <optional>
#include <span>

class Editor;
class InstrumentClip;
class Clip;
class ModelStack;
class ModelStackWithThreeMainThings;
class ModelStackWithAutoParam;

struct PadPress {
	bool isActive = false;
	int32_t xDisplay = kNoSelection;
	int32_t yDisplay = kNoSelection;
	std::optional<deluge::plugin::ParamId> param{}; ///< a global effectable's param
};

struct FXColumnPress {
	int32_t previousKnobPosition;
	int32_t currentKnobPosition;
	int32_t yDisplay;
	uint32_t timeLastPadPress;
	bool padPressHeld;
};

struct ParamsForPerformance {
	std::optional<deluge::plugin::ParamId> param{}; ///< a global effectable's param
	int32_t xDisplay = kNoSelection;
	int32_t yDisplay = kNoSelection;
	RGB rowColour = deluge::gui::colours::black;
	RGB rowTailColour = deluge::gui::colours::black;
};

/// @brief The params the performance view can put on an FX column, its default layout, and its param shortcut at pad
/// (@p x, @p y), all a global effectable's.
std::span<const ParamsForPerformance> performanceSongParams();
std::span<const ParamsForPerformance> performanceDefaultLayout();
std::optional<deluge::plugin::ParamId> performanceShortcut(int32_t x, int32_t y);

class PerformanceView final : public ClipNavigationTimelineView {
	/// @brief The settings-channel gate's view into the defaults-read state; see `settings_channel_scenario.cpp`.
	friend struct SettingsChannelProbe;
	friend struct PerformanceViewKnobsProbe;
	friend struct PerformanceViewDifferentialProbe;

public:
	PerformanceView();
	bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) override;
	bool opened() override;
	void focusRegained() override;

	void graphicsRoutine() override;
	ActionResult timerCallback() override;

	// ui
	UIType getUIType() override { return UIType::PERFORMANCE; }
	UIType getUIContextType() override;
	UIModControllableContext getUIModControllableContext() override { return UIModControllableContext::SONG; }
	[[nodiscard]] int32_t getNavSysId() const override;

	// rendering
	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea = true) override;
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;
	void renderViewDisplay();
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;
	void setLedStates();

	// button action
	ActionResult buttonAction(deluge::hid::Button b, bool on) override;

	// pad action
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;

	// horizontal encoder action
	ActionResult horizontalEncoderAction(int32_t offset) override;

	// vertical encoder action
	ActionResult verticalEncoderAction(int32_t offset) override;

	// mod encoder action
	void modEncoderAction(int32_t whichModEncoder, int32_t offset) override;
	void modEncoderButtonAction(uint8_t whichModEncoder, bool on) override;
	void modButtonAction(uint8_t whichButton, bool on) override;

	// select encoder action
	void selectEncoderAction(int8_t offset) override;

	// not sure why we need these...
	uint32_t getMaxZoom() override;
	uint32_t getMaxLength() override;

	// public so soundEditor can access it
	void savePerformanceViewLayout();
	void loadPerformanceViewLayout();
	void updateLayoutChangeStatus();
	void resetPerformanceView(ModelStackWithThreeMainThings* modelStack);
	bool defaultEditingMode;
	bool editingParam{}; // if you're not editing a param, you're editing a value

	// public so Action Logger can access it
	FXColumnPress fxPress[kDisplayWidth]{};

	// public so view.modEncoderAction and midi follow can access it
	PadPress lastPadPress{};
	void renderFXDisplay(deluge::modulation::params::Kind paramKind, int32_t paramID, int32_t knobPos = kNoSelection);
	bool onFXDisplay;

	uint32_t timeKeyboardShortcutPress;

	// public so mod controllable audio and midi follow can access it
	bool possiblyRefreshPerformanceViewDisplay(deluge::modulation::params::Kind kind, int32_t id, int32_t newKnobPos);

private:
	// initialize
	void initPadPress(PadPress& padPress);
	void initFXPress(FXColumnPress& columnPress);
	void initLayout(ParamsForPerformance& layout);
	void initDefaultFXValues(int32_t xDisplay);

	// rendering
	void renderRow(RGB* image, int32_t yDisplay);
	bool isParamAssignedToFXColumn(deluge::modulation::params::Kind paramKind, int32_t paramID);
	void setCentralLEDStates();

	// pad action
	void normalPadAction(ModelStackWithThreeMainThings* modelStack, int32_t xDisplay, int32_t yDisplay, int32_t on);
	void paramEditorPadAction(ModelStackWithThreeMainThings* modelStack, int32_t xDisplay, int32_t yDisplay,
	                          int32_t on);
	bool isPadShortcut(int32_t xDisplay, int32_t yDisplay);
	bool setParameterValue(ModelStackWithThreeMainThings* modelStack, deluge::modulation::params::Kind paramKind,
	                       int32_t paramID, int32_t xDisplay, int32_t knobPos, bool renderDisplay = true);
	void getParameterValue(ModelStackWithThreeMainThings* modelStack, deluge::modulation::params::Kind paramKind,
	                       int32_t paramID, int32_t xDisplay, bool renderDisplay = true);
	void padPressAction(ModelStackWithThreeMainThings* modelStack, deluge::modulation::params::Kind paramKind,
	                    int32_t paramID, int32_t xDisplay, int32_t yDisplay, bool renderDisplay = true);
	void padReleaseAction(ModelStackWithThreeMainThings* modelStack, deluge::modulation::params::Kind paramKind,
	                      int32_t paramID, int32_t xDisplay, bool renderDisplay = true);
	void resetFXColumn(ModelStackWithThreeMainThings* modelStack, int32_t xDisplay);
	void releaseViewOnExit(ModelStackWithThreeMainThings* modelStack);
	void resetPadPressInfo();
	void releaseStutter(ModelStackWithThreeMainThings* modelStack);

	/// write/load default values
	void writeDefaultsToFile();
	/// @brief writeDefaultsToFile's body, run where blocking on the card is legal.
	void writeDefaultsInline();
	/// @brief Write the performance defaults into an already-opened serialiser, file- or
	///        memory-backed.
	/// @param writer The already-opened serialiser to write into.
	void serialiseDefaults(Serializer& writer);
	void writeDefaultFXValuesToFile(Serializer& writer);
	void writeDefaultFXParamToFile(Serializer& writer, int32_t xDisplay);
	void writeDefaultFXRowValuesToFile(Serializer& writer, int32_t xDisplay);
	void writeDefaultFXHoldStatusToFile(Serializer& writer, int32_t xDisplay);
	void loadDefaultLayout();
	void readDefaultsFromBackedUpFile();
	void readDefaultsFromFile();
	/// @brief readDefaultsFromFile's body, run where blocking on the card is legal.
	void readDefaultsInline();
	/// @brief `deluge::storage::bytes::ParseFn` for the defaults, over channel-delivered bytes.
	/// @param ctx   The `PerformanceView` instance, passed through unexamined by the channel.
	/// @param bytes The file's contents. Valid only for the duration of the call.
	/// @param len   Byte count.
	static void parseDefaultsBytes(void* ctx, char* bytes, uint32_t len);
	/// @brief `deluge::storage::bytes::AbsentFn`: the defaults file is absent in both locations.
	/// @param ctx The `PerformanceView` instance, passed through unexamined by the channel.
	static void defaultsAbsent(void* ctx);
	/// @brief `deluge::storage::bytes::DoneFn` for the defaults read: the default layout on an unreadable card, and
	///        the view's pads drawn with the layout that arrived.
	/// @param ctx     The `PerformanceView` instance, passed through unexamined by the channel.
	/// @param outcome How the read ended.
	static void defaultsReadDone(void* ctx, deluge::storage::bytes::SettingsOutcome outcome);
	void readDefaultFXValuesFromFile(Deserializer& reader);
	void readDefaultFXParamAndRowValuesFromFile(Deserializer& reader, int32_t xDisplay);
	void readDefaultFXParamFromFile(Deserializer& reader, int32_t xDisplay);
	void readDefaultFXRowNumberValuesFromFile(Deserializer& reader, int32_t xDisplay);
	void readDefaultFXHoldStatusFromFile(Deserializer& reader, int32_t xDisplay);
	void initializeHeldFX(int32_t xDisplay);
	bool successfullyReadDefaultsFromFile;
	bool anyChangesToSave;

	/// backup loaded layout (what's currently in XML file)
	/// backup the last loaded/last saved changes, so you can compare and let user know if any changes
	/// need to be saved
	FXColumnPress backupXMLDefaultFXPress[kDisplayWidth]{};
	ParamsForPerformance backupXMLDefaultLayoutForPerformance[kDisplayWidth]{};
	int32_t backupXMLDefaultFXValues[kDisplayWidth][kDisplayHeight]{};

	int32_t getKnobPosForSinglePadPress(int32_t xDisplay, int32_t yDisplay);
	int32_t calculateKnobPosForSelectEncoderTurn(int32_t knobPos, int32_t offset);

	PadPress firstPadPress{};
	ParamsForPerformance layoutForPerformance[kDisplayWidth]{};
	int32_t defaultFXValues[kDisplayWidth][kDisplayHeight]{};
	int32_t layoutBank{};  // A or B (assign a layout to the bank for cross fader action)
	int32_t layoutVariant; // 1, 2, 3, 4, 5 (1 = Load, 2 = Synth, 3 = Kit, 4 = Midi, 5 = CV)

	// backup current layout
	void backupPerformanceLayout();
	bool performanceLayoutBackedUp;
	bool shouldRestorePreviousHoldPress(int32_t xDisplay);
	void restorePreviousHoldPress(int32_t xDisplay);
	void logPerformanceViewPress(int32_t xDisplay, bool closeAction = true);
	bool anyChangesToLog();
	FXColumnPress backupFXPress[kDisplayWidth]{};

	// Members regarding rendering different layouts
private:
	bool sessionButtonActive = false;
	bool sessionButtonUsed = false;
};

extern PerformanceView performanceView;

/// @brief Whether the root is the performance view: legacy's, or the scene's (`performanceSceneView`).
[[nodiscard]] bool rootIsPerformanceView();
