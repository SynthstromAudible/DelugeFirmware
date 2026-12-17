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

#include "ui/scenes/bind/ports/song_actions.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip_minder.h"
#include "storage/load/song_actions.h"

#include "base/panic.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/action/action_logger.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "music/scales.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/load/song_loader.h"
#include "util/notify.h"

#include "memory/heaps.h"
#include "music/key.h"
#include "music/scales.h"
#include "project/arrangement.h"
#include <atomic>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

extern void setUIForNewSong(Song* song);
extern void deleteOldSongBeforeLoadingNew();

namespace deluge::gui::shell_host {
namespace {

/// @brief `currentUIMode` set for a scope, and `UI_MODE_NONE` again on every way out of it.
class UiModeScope {
public:
	explicit UiModeScope(uint32_t mode) noexcept { currentUIMode = mode; }
	~UiModeScope() { currentUIMode = UI_MODE_NONE; }
	UiModeScope(const UiModeScope&) = delete;
	UiModeScope& operator=(const UiModeScope&) = delete;
};

/// @brief No memory for the new song: the old one may be gone already and every UI is down, so nothing can go on.
[[noreturn]] void freezeOutOfMemory() {
	FREEZE_WITH_ERROR("E458");
	for (;;) {}
}

/// Whether the clear-song menu's OK is waiting for the drain to run it.
bool clearSongPending = false;

class HostSongActions final : public deluge::ui::scenes::bind::SongActions {
public:
	/// The clear tears every UI down, the guest whose menu asked for it among them, so it runs from the drain, outside
	/// any tick, as legacy's ran from its button handler.
	void clear_song() override { clearSongPending = true; }

	void cancel_stem_export() override { stemExport.stopStemExportProcess(); }

	void start_stem_export() override { shell_host::start_stem_export(); }

	void start_drum_stem_export() override { stemExport.startStemExportProcess(StemExportType::DRUM); }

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
		const bool inKeyboard = getRootUI() == &keyboardScreen;
		if (!instrumentClipMinder().setScale(chosen)) {
			return;
		}
		if (inKeyboard) {
			keyboardScaleChanged();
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
	stemExport.startStemExportProcess(stemExport.exportMixdown ? StemExportType::MIXDOWN : StemExportType::TRACK);
}

void clearSong() {
	// A MIDI next song still listing its folder gives way to the clear.
	songLoader.dropNextSongListing();
	// Nothing that checks the UI mode may start a gesture on either song while one replaces the other.
	const UiModeScope gate{UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES};
	if (playbackHandler.playbackState
	    && (playbackHandler.isInternalClockActive() || currentPlaybackMode == &arrangement)) {
		playbackHandler.endPlayback();
	}
	actionLogger.deleteAllLogs();
	playbackHandler.dropHeldNextSong();
	nullifyUIs();
	if (!playbackHandler.isEitherClockActive()) {
		deleteOldSongBeforeLoadingNew();
	}
	else {
		AudioEngine::songSwapAboutToHappen();
	}

	void* const memory = deluge::memory::alloc_fast(sizeof(Song));
	if (memory == nullptr) {
		freezeOutOfMemory();
	}
	preLoadedSong = std::construct_at(static_cast<Song*>(memory));
	preLoadedSong->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&preLoadedSong->paramManager);
	preLoadedSong->setupDefault();

	Song* const old = currentSong;
	preLoadedSong->ensureAtLeastOneSessionClip();               // the built-in default synth; reads no card
	(void)deluge::modulation::publishSongLanes(*preLoadedSong); // the swap below hands it to the render
	(void)deluge::bridge::publish_incoming(*preLoadedSong);     // and its outputs, read from the swap's first block
	// Complete: until now a launch event on the render must not have swapped it in. The swap below clears this again.
	preLoadedSongIsComplete.store(true, std::memory_order_release);
	playbackHandler.doSongSwap(playbackHandler.isEitherClockActive());
	if (old != nullptr) {
		AudioEngine::retire(old);
		AudioEngine::awaitRetired();
	}

	audioFileManager.deleteAnyTempRecordedSamplesFromMemory();
	setUIForNewSong(currentSong);
	deluge::base::notify::notice_clear_working();
}

bool songActionsPending() {
	return clearSongPending;
}

void forgetPendingSongActions() {
	clearSongPending = false;
}

void runPendingSongActions() {
	if (std::exchange(clearSongPending, false)) {
		clearSong();
	}
}

deluge::ui::scenes::bind::SongActions& song_actions() {
	static HostSongActions actions;
	return actions;
}

} // namespace deluge::gui::shell_host
