/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/load/load_ui.h"
#include "hid/button.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "processing/sound/sound_drum.h"
#include "storage/latest_wins.h"
#include "storage/preset_acquisition.h"

class Instrument;
class InstrumentClip;
class Output;

namespace deluge::gui {
class ConfirmPreset;
class PresetWalk;
class SlotNameScan;
} // namespace deluge::gui

class LoadInstrumentPresetUI final : public LoadUI {
private:
	/// InstrumentLoad runs the browser's own loads, and calls back into its card-free prologue and its swap.
	friend class deluge::gui::InstrumentLoad;
	/// PresetWalk makes the folder reads the preset search is built out of, which are the browser's
	/// own protected ones. It is a separate class rather than a member because it outlives a single
	/// call -- the whole point is that it can stop between folders.
	friend class deluge::gui::PresetWalk;
	/// SlotNameScan makes the one folder read a new instrument's slot name comes from -- the same protected read
	/// PresetWalk uses, for the same reason.
	friend class deluge::gui::SlotNameScan;
	/// ConfirmPreset makes the change-type's folder reads -- the same protected read, for the same reason.
	friend class deluge::gui::ConfirmPreset;

public:
	LoadInstrumentPresetUI() = default;
	bool opened() override;
	// void selectEncoderAction(int8_t offset);
	ActionResult buttonAction(deluge::hid::Button b, bool on) override;
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	ActionResult verticalEncoderAction(int32_t offset) override;
	/// @brief Clone the selected preset: a new Instrument under an unused variation of its name, as the long-press
	///        menu asks. The browser's gate is closed until the clone ends.
	/// @param completion Told how the clone ended: Error::NONE once it is swapped in.
	void requestClone(void (*completion)(Error error));
	void selectEncoderAction(int8_t offset) override;
	/// @brief Close the browser, cancelling any load still out: whatever last swapped in stays.
	void close() override;
	ActionResult timerCallback() override;
	bool getGreyoutColsAndRows(uint32_t* cols, uint32_t* rows) override;
	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth] = nullptr,
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth] = nullptr, bool drawUndefinedArea = true,
	                    int32_t navSys = -1) {
		return true;
	}
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;
	void setupLoadInstrument(OutputType newOutputType, Instrument* instrumentToReplace_,
	                         InstrumentClip* instrumentClipToLoadFor_) {
		Browser::outputTypeToLoad = newOutputType;
		instrumentToReplace = instrumentToReplace_;
		instrumentClipToLoadFor = instrumentClipToLoadFor_;
		loadingSynthToKitRow = false;
		soundDrumToReplace = nullptr;
		noteRowIndex = 255; // (not set value for note rows)
		noteRow = nullptr;
	}
	void setupLoadSynthToKit(Instrument* kit, InstrumentClip* clip, SoundDrum* drum, NoteRow* row, int32_t rowIndex) {
		Browser::outputTypeToLoad = OutputType::SYNTH;
		instrumentToReplace = kit;
		instrumentClipToLoadFor = clip;
		loadingSynthToKitRow = true;
		soundDrumToReplace = drum;
		noteRowIndex = rowIndex; // (not set value for note rows)
		noteRow = row;
	}

	// ui
	UIType getUIType() override { return UIType::LOAD_INSTRUMENT_PRESET; }
	bool canDisplayFavourites() override { return true; }

	/// @brief Whether a preset load is in flight or queued.
	[[nodiscard]] bool scrollLoadInFlight() const;

	/// @brief The ticket of the browser's most recent scroll-load: the load BACK cancels while it is still out.
	[[nodiscard]] deluge::gui::LoadTicket scrollLoadTicket() const { return scrollLoadTicket_; }

protected:
	void enterKeyPress() override;
	void folderContentsReady(int32_t entryDirection) override;
	void currentFileChanged(int32_t movementDirection) override;
	void onBrowserOpened() override;
	void onListingFailed(Error error) override;
	ActionResult backButtonAction() override;

private:
	bool showingAuditionPads();
	std::string setupForOutputType();
	void finishArrivedInFolder(char const* defaultDir);
	void changeOutputType(OutputType newOutputType);
	void revertToInitialPreset();
	void exitAction() override;
	bool isInstrumentInList(Instrument* searchInstrument, Output* list);
	bool findUnusedSlotVariation(std::string* oldName, std::string* newName);

	/// @brief The snapshot a load of the current file is asked for with. Taken when it is asked for, the only point
	///        at which the browser's live list and entered text may be read for it.
	[[nodiscard]] deluge::gui::InstrumentLoadTarget snapshotTarget(int32_t movementDirection);
	/// @brief The card-free prologue of a load: nothing to load, reuse an existing or hibernating Instrument, or read
	///        the preset (with a clone's name found). Reads instrumentToReplace live, as the load it follows left it.
	deluge::gui::InstrumentLoadDecision decideLoad(const deluge::gui::InstrumentLoadRequest& request);
	/// @brief Swap @p newInstrument in for instrumentToReplace, in one pass, as @p decision says.
	/// @return Error::NONE, or the swap's failure.
	Error swapInstrument(const deluge::gui::InstrumentLoadRequest& request,
	                     const deluge::gui::InstrumentLoadDecision& decision, Instrument* newInstrument);
	/// @brief Replace the kit row's drum with @p newDrum, in one pass.
	/// @return Error::NONE, or FILE_CORRUPTED when the new drum has no param manager.
	Error swapKitRow(const deluge::gui::InstrumentLoadRequest& request, SoundDrum* newDrum);
	/// @brief Put @p initialInstrument back on the clip, as @p target says: the tail every revert ends with, whether
	///        the original came from memory or off the card.
	void swapRevert(const deluge::gui::RevertTarget& target, Instrument* initialInstrument);
	/// @brief A scroll-load's end: records the error, and shows it.
	static void onScrollLoaded(Error error);
	/// @brief A commit's end: shows an error, or recalculates a kit's colours and closes the browser.
	static void onCommitLoaded(Error error);

	// Tells changeOutputType()'s Open listing apart from opened()'s in the shared onBrowserOpened()/
	// onListingFailed() hooks (see changeOutputType()'s comment).
	bool changingOutputType_{};
	OutputType outputTypeBeforeChange_{};

	InstrumentClip* instrumentClipToLoadFor{}; // Can be NULL - if called from Arranger.
	Instrument* instrumentToReplace{}; // The Instrument that's actually successfully loaded and assigned to the Clip.

	// these are all necessary to setup a sound drum
	bool loadingSynthToKitRow{};
	SoundDrum* soundDrumToReplace{};
	int32_t noteRowIndex{};
	NoteRow* noteRow{};
	Error currentInstrumentLoadError;
	/// The browser's most recent scroll-load; see scrollLoadTicket().
	deluge::gui::LoadTicket scrollLoadTicket_{};

	int16_t initialChannel{};
	int8_t initialChannelSuffix{};
	OutputType initialOutputType;

	bool changedInstrumentForClip{};
	bool replacedWholeInstrument{};

	std::string initialName{};
	std::string initialDirPath{};
};

extern LoadInstrumentPresetUI loadInstrumentPresetUI;
