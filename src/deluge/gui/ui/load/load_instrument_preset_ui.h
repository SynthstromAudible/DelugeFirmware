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
#include "gui/ui/load/preset_load_session.h"
#include "hid/button.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "processing/sound/sound_drum.h"
#include "storage/latest_wins.h"
#include "storage/preset_acquisition.h"

class Instrument;
class InstrumentClip;
class Output;

class LoadInstrumentPresetUI final : public LoadUI {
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
		deluge::gui::presetLoadSession.bindInstrument(newOutputType, instrumentToReplace_, instrumentClipToLoadFor_);
	}
	void setupLoadSynthToKit(Instrument* kit, InstrumentClip* clip, SoundDrum* drum, NoteRow* row, int32_t rowIndex) {
		Browser::outputTypeToLoad = OutputType::SYNTH;
		deluge::gui::presetLoadSession.bindSynthToKitRow(kit, clip, drum, row, rowIndex);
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
	void exitAction() override;

	/// @brief The snapshot a load of the current file is asked for with. Taken when it is asked for, the only point
	///        at which the browser's live list and entered text may be read for it.
	[[nodiscard]] deluge::gui::InstrumentLoadTarget snapshotTarget(int32_t movementDirection);
	/// @brief A scroll-load's end: records the error, and shows it.
	static void onScrollLoaded(Error error);
	/// @brief A commit's end: shows an error, or recalculates a kit's colours and closes the browser.
	static void onCommitLoaded(Error error);
	/// @brief The session's hooks: whether the listing holds @p name, bare or with its extension.
	static bool listsName(std::string_view name);
	/// @brief The session's hooks: the listing forgets @p instrument, which a swap took out of the song.
	static void forgetInstrument(const Instrument* instrument);
	/// @brief The session's hooks: the path a revert reads, as the browser names the file it has selected.
	static std::string revertPath(OutputType type, const std::string& dir, const std::string& name);

	// Tells changeOutputType()'s Open listing apart from opened()'s in the shared onBrowserOpened()/
	// onListingFailed() hooks (see changeOutputType()'s comment).
	bool changingOutputType_{};
	OutputType outputTypeBeforeChange_{};

	/// The browser's most recent scroll-load; see scrollLoadTicket().
	deluge::gui::LoadTicket scrollLoadTicket_{};
};

extern LoadInstrumentPresetUI loadInstrumentPresetUI;
