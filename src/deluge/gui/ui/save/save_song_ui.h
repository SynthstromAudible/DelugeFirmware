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

#include "gui/ui/save/save_ui.h"
#include "gui/ui/save/song_saver.h"
#include "storage/save_dispatch.h"

#include <string>

class SaveSongUI final : public SaveUI {
	/// The sample-collect gate drives the real ENTER gesture and turns collect-media on.
	friend class SampleCollectProbe;
	/// The sample-load tree gate saves its fixture song through the same gesture, with collect-media on.
	friend class SampleLoadTreeProbe;

public:
	SaveSongUI();
	bool opened() override;
	/// @brief The file a save under the entered name writes: songs save in kSongSaveFormat, whatever the selected
	/// file was saved in.
	[[nodiscard]] std::string getSaveFilePath() override;
	void focusRegained() override;
	/// @brief Start a song save through `songSaver`, unless overdubs are pending.
	[[nodiscard]] bool beginUnstagedSave(const deluge::storage::SaveRequest& request) override;

private:
	/// @brief What this browser does about each step of the song save: the dispatch ends when the name is known, a
	///        taken name asks to overwrite, a saved song closes the browser.
	static void songSaveEvent(SongSaveEvent event, const deluge::storage::SaveRequest& request);

public:
	bool collectingSamples{};
	[[nodiscard]] bool collectingSamplesForDispatch() const override { return collectingSamples; }
	// ui
	UIType getUIType() override { return UIType::SAVE_SONG; }

protected:
	void onBrowserOpened() override;
	// int32_t arrivedInNewFolder(int32_t direction);
};

extern SaveSongUI saveSongUI;
