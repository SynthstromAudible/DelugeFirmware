/*
 * Copyright © 2026 Synthstrom Audible Limited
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

/// @file
/// @brief The host's SongActions: each the legacy song context menu's own call.

#include "ports/song_actions.h"
#include "ports/view.h"
#include "ui/scenes/keyboard/keyboard_scene.h"

import std;

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip_minder.h"
#include "model/song/song.h"
#include "ports/instrument_clip_view.h"
#include "ports/keyboard_root.h"
#include "ports/session_root.h"
#include "processing/stem_export/stem_export.h"
#include "project/arrangement.h"
#include "project/scale_settings.h"
#include "project/song.h"
#include "storage/load/song_actions.h"
#include "ui/scenes/bind/ports/song_actions.h"

import deluge.music.core;

namespace deluge::ports {
namespace {

/// Whether the clear-song menu's OK is waiting for the drain to run it.
bool clearSongPending = false;

class HostSongActions final : public deluge::ui::scenes::bind::SongActions {
public:
	/// The clear tears every UI down, the guest whose menu asked for it among them, so it runs from the drain, outside
	/// any tick, as legacy's ran from its button handler.
	void clear_song() override { clearSongPending = true; }

	void cancel_stem_export() override { stemExport.stopStemExportProcess(); }

	void start_stem_export() override { deluge::ports::start_stem_export(); }

	void start_drum_stem_export() override {
		if (!stemExport.isExportInFlight()) {
			stemExport.startStemExportProcess(StemExportType::DRUM);
		}
	}

	void start_clip_stem_export() override {
		if (!stemExport.isExportInFlight()) {
			stemExport.startStemExportProcess(StemExportType::CLIP);
		}
	}

	std::expected<void, deluge::ui::scenes::bind::Refusal> enter_midi_learn() override {
		if (!sessionEnterMidiLearnMode()) {
			return std::unexpected(deluge::ui::scenes::bind::Refusal::ModeNotAvailable);
		}
		return {};
	}

	void exit_midi_learn() override { sessionExitMidiLearnMode(); }
	void enter_macros_config() override { sessionEnterMacrosConfigMode(); }
	void exit_macros_config() override { sessionExitMacrosConfigMode(); }

	void select_scale(deluge::music::ScaleChoice chosen) override {
		if (currentSong == nullptr || chosen == currentSong->project.scale.key.scale_choice()) {
			return;
		}
		// The instrument clip minder shows the new scale's name (or that it can't be used), the keyboard's or the clip
		// view's alike; the view beneath then redraws with the new colours
		const bool inKeyboard = deluge::ports::view::root_is(deluge::ui::scenes::keyboard::kKeyboardSceneKind);
		if (!instrumentClipMinder().setScale(chosen)) {
			return;
		}
		if (inKeyboard) {
			deluge::ports::keyboard_scale_changed();
		}
		else {
			instrumentClipOnScaleChanged();
		}
	}

	std::optional<std::string_view> selected_macro_kind() const override {
		if (sessionSelectedMacro() == -1 || currentSong == nullptr) {
			return std::nullopt;
		}
		return std::string_view{
		    sessionMacroKindName(currentSong->project.arrangement.session_macros[sessionSelectedMacro()].kind)};
	}
};

} // namespace

void start_stem_export() {
	// An export still in flight (a cancelled one's teardown) keeps its recorder: no second starts beside it.
	if (stemExport.isExportInFlight()) {
		return;
	}
	stemExport.startStemExportProcess(stemExport.exportMixdown ? StemExportType::MIXDOWN : StemExportType::TRACK);
}

bool songActionsPending() {
	return clearSongPending;
}

void forgetPendingSongActions() {
	clearSongPending = false;
}

void runPendingSongActions() {
	if (std::exchange(clearSongPending, false)) {
		deluge::storage::load::clearSong();
	}
}

deluge::ui::scenes::bind::SongActions& song_actions() {
	static HostSongActions actions;
	return actions;
}

} // namespace deluge::ports
