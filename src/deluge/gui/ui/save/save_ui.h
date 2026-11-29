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
#include "gui/ui/browser/slot_browser.h"
#include "gui/ui/save/document_saver.h"
#include "hid/button.h"
#include "storage/save_dispatch.h"

class SaveUI : public SlotBrowser {
public:
	SaveUI();
	bool opened() override;

	void focusRegained() override;
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth] = nullptr,
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth] = nullptr) override {
		return true;
	}
	bool canSeeViewUnderneath() final { return false; }
	ActionResult timerCallback() override;
	/// @name Input while a save is running
	/// A save spans many ticks with the UI live, and each of these could take the save screen away
	/// mid-save -- after which the save's own close() ran against a UI stack it was no longer on. They
	/// are refused while any save is in flight, and they are final so no save screen can bypass that.
	/// @{
	ActionResult buttonAction(deluge::hid::Button b, bool on) final;
	ActionResult exitUI() final;
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) final;
	ActionResult verticalEncoderAction(int32_t offset) final;
	ActionResult horizontalEncoderAction(int32_t offset) final;
	void selectEncoderAction(int8_t offset) final;
	/// @}

	/// @brief Whether any save -- a staged document or the song save -- is still running.
	[[nodiscard]] static bool anySaveInFlight();

	/// @brief The file a save under the entered name writes, which is not always the selected file: a song saves as
	/// JSON whatever the selected song was saved as. Presets save as XML.
	[[nodiscard]] virtual std::string getSaveFilePath();

protected:
	/// The song and document save machines run under this class's save job and wait the way it lets them.
	friend class SongSaver;
	friend class DocumentSaver;
	/// @brief Note that the machine being run ends this run waiting: on the channel's DELUGE_WAKE_STORAGE, and at the
	///        latest at @p deadlineUs (a stall bound's deadline, or a write-from's re-check).
	static void waitUntil(uint64_t deadlineUs);
	/// Set by @ref waitUntil during the machine's step; a machine still in flight that did not set it runs again at
	/// once.
	static inline bool waitedThisRun_{};

	// void displayText(bool blinkImmediately) final;
	void enterKeyPress() final;
	/// @brief A save screen's own button handling, reached only when no save is in flight.
	///
	/// Override THIS, not buttonAction(): buttonAction() is final so that the in-flight refusal cannot be
	/// skipped by a screen that handles BACK itself before forwarding.
	virtual ActionResult saveScreenButtonAction(deluge::hid::Button b, bool on);
	static bool currentFolderIsEmpty;

	/// The save round-trip gate drives the REAL ENTER gesture rather than the save machinery underneath
	/// it, so it needs the protected entry. Mirrors BrowserListingAbProbe's friendship in browser.h.
	friend class SaveRoundtripProbe;
	/// The song-load channel gate saves a song to load back, and drives the same real gesture for the
	/// same reason: a save made by calling into the save machinery directly would not be the save a user makes.
	friend class SongLoadChannelProbe;
	/// The document-save channel gate drives the same real gesture, for the same reason.
	friend class DocumentSaveChannelProbe;
	/// The song-save channel gate drives the same real gesture, for the same reason.
	friend class SongSaveChannelProbe;

public:
	/// @brief Start one save.
	///
	/// @note Save does NOT coalesce. A second save arriving while one is in flight is REFUSED, not
	///       queued and not superseded: LatestWins silently drops the middle of three rapid
	///       requests, which for a repaint is fine and for a save is a lost file.
	///
	/// @param request The snapshot; see SaveRequest.
	/// @return true if the save was started, or ended at once having been dealt with; false only if any
	///         save was already in flight -- a staged document, or a song save still collecting or writing
	///         its document -- in which case nothing was written.
	[[nodiscard]] bool dispatchSave(const deluge::storage::SaveRequest& request);

	/// @brief Runs one save's caller-specific follow-up, on the interaction tier.
	/// @param request   The snapshot the save ran on.
	/// @param succeeded Whether the save succeeded or was otherwise dealt with (the overwrite prompt opening).
	void runSaveCompletion(const deluge::storage::SaveRequest& request, bool succeeded);
	/// @brief What this screen saves: by default its own document, through the hooks below.
	[[nodiscard]] virtual deluge::gui::save::DocumentJob documentJob() {
		return {.kind = deluge::gui::save::DocumentKind::Legacy, .legacy = this};
	}

	/// @brief Serialise this save's document into @p into.
	///
	/// Runs on the INTERACTION tier and must touch no storage whatsoever -- building a document is
	/// pure computation, and that is the asymmetry that lets a save store its document in one
	/// operation without the segmentation a load needs.
	virtual bool serializeForSave(XMLSerializer& into) { return false; }

	/// @brief The closing bytes this save's document must end with, or nullptr for no read-back.
	///
	/// Non-null only for saves whose document is verified by checking that it ends with these bytes;
	/// building the document in memory leaves no file to reopen, so this is how that check runs
	/// instead. A save that is not verified returns nullptr and gains nothing it did not have.
	[[nodiscard]] virtual const char* verifyTailForSave() const { return nullptr; }

	/// @brief Run this save's checks BEFORE its document is built, and refuse if they fail.
	///
	/// Where a staged save's preconditions live -- a preset may not take a slot another instrument in
	/// the song already holds.
	/// @param request The dispatched save.
	/// @return false to refuse; the save then ends as failed and writes nothing.
	[[nodiscard]] virtual bool beforeStagedWrite(const deluge::storage::SaveRequest& /*request*/) { return true; }

	/// @brief What this save does once its document is genuinely on the card.
	///
	/// Closing the screen, confirming, and giving the saved object its new name. Runs only after a
	/// completed write -- never after a refused one, and never after the overwrite prompt opens, which
	/// also ends a staged save "successfully" having written nothing.
	/// @param request The dispatched save.
	virtual void afterStagedSave(const deluge::storage::SaveRequest& /*request*/) {}

	/// @brief Drive the document save one step, and the song save's collection and document machines. Run by
	///        @ref saveJob.
	static void saveRoutine();

	/// @brief The job that runs @ref saveRoutine, set by `registerJobs`.
	///
	/// It has no gap and listens for `DELUGE_WAKE_STORAGE`: a save's start requests it, and each run asks for the next
	/// one it needs -- at once when a machine can move again, or at the stall bound's deadline of the wait it is on.
	static inline deluge::runtime::JobId saveJob{deluge::runtime::kNoJob};

private:
	/// @brief Told how this screen's document save ended: asks to overwrite, or runs the completion.
	static void onDocumentSaveEvent(DocumentSaveEvent event, const deluge::storage::SaveRequest& request);
	/// The screen whose save is in flight. Saves are single-flight, so one is enough.
	static inline SaveUI* savingUI_{nullptr};
	/// The job that screen's save runs.
	static inline deluge::gui::save::DocumentJob savingJob_{};
};
