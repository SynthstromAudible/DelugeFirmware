#include "gui/ui/load/pattern_loader.h"
#include "gui/views/instrument_clip_view.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clear_note_row.h"
#include "model/edits/note_address_for.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "runtime/app_loop.h"
#include "storage/storage_manager.h"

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
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip == nullptr) {
		return;
	}
	// One action with the visit's pastes, so undoing the visit puts the cleared notes back.
	Action* const action = actionLogger.getNewAction(ActionType::PATTERN_PASTE, ActionAddition::ALLOWED);
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* const modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
	// The notes and their expression go; the automation stays, as an overwriting paste leaves it.
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	if (!selectedDrumOnly_) {
		deluge::edits::ClearClip edit{deluge::project::ClipAddress{clip->id()}, false, true};
		(void)deluge::edits::apply(ctx, edit, action);
		return;
	}
	// A drum's visit is that drum's row alone: the kit's other drums keep their notes.
	auto* kit =
	    clip->output != nullptr && clip->output->type == OutputType::KIT ? static_cast<Kit*>(clip->output) : nullptr;
	Drum* selected = kit != nullptr ? kit->selected_drum() : nullptr;
	ModelStackWithNoteRow* const row = selected != nullptr && selected->lane()
	                                       ? deluge::bridge::drum_stack_on(*modelStack, *kit, clip, *selected->lane())
	                                       : nullptr;
	const std::optional<deluge::project::NoteRowAddress> address =
	    row != nullptr && row->getNoteRowAllowNull() != nullptr ? deluge::edits::noteRowAddressFor(*row) : std::nullopt;
	if (address) {
		deluge::edits::ClearNoteRow edit{*address, false, true};
		(void)deluge::edits::apply(ctx, edit, action);
	}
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
		error = StorageManager::parsePatternDocument(read.overwriteExisting, read.noScaling, read.read.preview_only,
		                                             read.selectedDrumOnly);
	}
	activeDeserializer = previous;
	dropRead();
	if (onEnded != nullptr) {
		onEnded(error, read.read.preview_only);
	}
}

} // namespace deluge::gui
