#include "gui/ui/load/pattern_loader.h"
#include "base/error.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/note_clipboard.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "processing/engines/audio_engine.h"
#include "runtime/app_loop.h"
#include "storage/load/pattern_loader.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <utility>

namespace deluge::gui {

PLACE_SDRAM_DATA PatternLoader patternLoader{};

namespace {

/// @return Whether the undo log's newest action is a pattern paste.
[[nodiscard]] bool pasteOnTop() {
	return actionLogger.firstAction[BEFORE] != nullptr
	       && actionLogger.firstAction[BEFORE]->type == ActionType::PATTERN_PASTE;
}

} // namespace

void PatternLoader::begin(PatternPasteMode mode, bool selectedDrumOnly) {
	// A preview still out from the last visit belongs to it, not to this one; a paste stays and lands.
	dropPreview();
	mode_ = mode;
	selectedDrumOnly_ = selectedDrumOnly;
	actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED);
	if (mode_ == PatternPasteMode::NoScaling) {
		clearForNoScaling();
	}
}

void PatternLoader::request(PatternRead read) {
	if (!read.preview_only && mode_ != PatternPasteMode::NoScaling) {
		// The paste replaces the one before it: that one is reverted, and the new one has an action of its own.
		if (pasteOnTop()) {
			actionLogger.closeAction(ActionType::PATTERN_PASTE);
			actionLogger.revert(BEFORE, false, false);
		}
		actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED);
	}
	// The newest request wins.
	dropRead();
	active_ = Active{.read = std::move(read),
	                 .overwriteExisting = mode_ != PatternPasteMode::NoOverwrite,
	                 .noScaling = mode_ == PatternPasteMode::NoScaling,
	                 .selectedDrumOnly = selectedDrumOnly_};
	// Before boot the read is inline and lands here; after it, this issues the first channel request.
	routine();
	// The run above may have been made outside the loop's pass, where a time it asked for wakes nothing.
	if (active_.has_value()) {
		deluge::runtime::appLoop.request(jobId);
	}
}

void PatternLoader::scrolled() {
	if (mode_ == PatternPasteMode::NoOverwrite && pasteOnTop()) {
		actionLogger.revert(BEFORE);
		// A fresh action for the next paste's events.
		actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED);
	}
	if (mode_ == PatternPasteMode::NoScaling) {
		clearForNoScaling();
	}
}

void PatternLoader::undoAll() {
	if (pasteOnTop()) {
		actionLogger.closeAction(ActionType::PATTERN_PASTE);
		actionLogger.revert(BEFORE, false, false);
	}
}

void PatternLoader::dropPreview() {
	if (active_.has_value() && active_->read.preview_only) {
		dropRead();
	}
}

void PatternLoader::clearForNoScaling() {
	deluge::gui::shell_host::clear_for_pattern(selectedDrumOnly_);
}

void PatternLoader::dropRead() {
	// Safe mid-read: releaseStaging() keeps a buffer the channel is still reading into until the read has finished.
	StorageManager::releaseStaging(&staging_);
	active_.reset();
}

void PatternLoader::routine() {
	if (!active_.has_value()) {
		return;
	}
	// The staged open points activeDeserializer at the staged bytes, which are freed below.
	FileDeserializer* const previous = activeDeserializer;
	const StorageManager::StagedOpen opened =
	    StorageManager::openDocumentStaged(active_->read.path.c_str(), "pattern", "", &staging_);
	if (opened == StorageManager::StagedOpen::Deferred) {
		const uint64_t next = StorageManager::stagingNextRunUs(staging_);
		if (next == 0) {
			deluge::runtime::appLoop.request(jobId);
		}
		else {
			deluge::runtime::appLoop.requestAt(jobId, next);
		}
		return;
	}
	const Active read = *active_;
	Error error = Error::FILE_NOT_FOUND;
	if (opened == StorageManager::StagedOpen::Opened) {
		AudioEngine::logAction("readPatternFile");
		error = shell_host::read_pattern(*activeDeserializer, shell_host::shown_clip_window(),
		                                 {.overwrite = read.overwriteExisting,
		                                  .no_scaling = read.noScaling,
		                                  .preview_only = read.read.preview_only,
		                                  .selected_drum_only = read.selectedDrumOnly});
		if (!activeDeserializer->closeWriter()) {
			error = Error::SD_CARD;
		}
	}
	activeDeserializer = previous;
	dropRead();
	if (onEnded != nullptr) {
		onEnded(error, read.read.preview_only);
	}
}

} // namespace deluge::gui
