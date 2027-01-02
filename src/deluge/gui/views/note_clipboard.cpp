/*
 * Copyright © 2026 Sean Ditny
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

#include "gui/views/note_clipboard.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/note/clipboard.h"
#include "gui/ui/menus.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/accidental_rows.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/note_edit_math.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence_note_array_change.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/scale/accidentals.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_set.h"
#include "util/finally.h"
#include <algorithm>
#include <new>
#include <optional>

namespace deluge::gui {
NoteClipboard noteClipboard;

namespace {
// getNoteRowFromId can create melodic rows; previews and source validation must not.
NoteRow* findRow(InstrumentClip* clip, int32_t id) {
	if (clip->output->type == OutputType::KIT) {
		return id >= 0 && id < clip->getNumNoteRows() ? clip->noteRows.getElement(id) : nullptr;
	}
	return clip->getNoteRowForYNote(id);
}

bool sameNote(const Note& a, const Note& b) {
	return a.pos == b.pos && a.length == b.length && a.velocity == b.velocity && a.lift == b.lift
	       && a.probability == b.probability && a.iterance == b.iterance && a.fill == b.fill && a.lockSet == b.lockSet
	       && a.anchorMarker == b.anchorMarker;
}

// The note editor's highlighted paste item: true for Paste Firmly, false for Paste Gently, nullopt for anything else
// (including a submenu such as parameter locks being open).
std::optional<bool> highlightedPasteMode() {
	if (getCurrentUI() != &soundEditor || !soundEditor.inNoteEditor()
	    || soundEditor.getCurrentMenuItem() != &noteEditorRootMenu) {
		return std::nullopt;
	}
	MenuItem* item = noteEditorRootMenu.getCurrentItem();
	if (item == &notePasteFirmlyMenu) {
		return true;
	}
	if (item == &notePasteGentlyMenu) {
		return false;
	}
	return std::nullopt;
}

// Firm paste: remove or shorten every note sounding within [start, end), as the pasted notes replace them. True if
// any note changed.
bool clearPasteRange(NoteVector& notes, int32_t loopLength, int32_t start, int64_t end) {
	bool changed = false;
	for (int32_t i = notes.getNumElements() - 1; i >= 0; --i) {
		auto* note = notes.getElement(i);
		int32_t remaining = noteLengthAfterPasteClear(note->pos, note->length, loopLength, start, end);
		if (remaining != note->length) {
			changed = true;
		}
		if (!remaining) {
			notes.deleteAtIndex(i);
		}
		else {
			note->length = remaining;
		}
	}
	return changed;
}

// Calls apply(dimension, paramStack) for each of the row's expression (MPE) params. Does nothing if it has none.
template <typename Apply>
void forEachExpressionParam(ModelStackWithNoteRow* rowStack, Apply apply) {
	ParamCollectionSummary* summary = rowStack->getNoteRow()->paramManager.getExpressionParamSetSummary();
	auto* params = static_cast<ExpressionParamSet*>(summary->paramCollection);
	if (!params) {
		return;
	}
	auto* collectionStack = rowStack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParamCollection(params, summary);
	for (int32_t m = 0; m < kNumExpressionDimensions; ++m) {
		apply(m, collectionStack->addAutoParam(m, &params->params[m]));
	}
}

// Deletes the expression in [pos, pos + length) of a row, undoably, as deleting a note with a pad does.
void clearExpression(ModelStackWithNoteRow* rowStack, int32_t pos, int32_t length, Action* action) {
	int32_t loopLength = rowStack->getLoopLength();
	if (pos < 0 || pos >= loopLength || length <= 0) {
		return;
	}
	length = std::min(length, loopLength);
	forEachExpressionParam(rowStack, [&](int32_t, ModelStackWithAutoParam* paramStack) {
		action->recordParamChangeIfNotAlreadySnapshotted(paramStack);
		paramStack->autoParam->stealNodes(paramStack, pos, length, loopLength, action);
	});
}

// All allocations and note-array edits are staged before the first live row changes.
struct RowChange {
	int32_t id;
	NoteVector notes;
	ConsequenceNoteArrayChange* undo = nullptr;
	RowChange* next = nullptr;
	bool clearedForFirmPaste = false;
	~RowChange() {
		if (undo) {
			undo->~ConsequenceNoteArrayChange();
			delugeDealloc(undo);
		}
	}
};
} // namespace

NoteClipboard::~NoteClipboard() {
	clear();
}

NoteClipboard::Expression::~Expression() {
	for (auto& nodes : dimensions) {
		if (nodes.num) {
			delugeDealloc(nodes.nodes);
		}
	}
}

bool NoteClipboard::Expression::any() const {
	return std::any_of(std::begin(dimensions), std::end(dimensions), [](const auto& nodes) { return nodes.num; });
}

bool NoteClipboard::captureExpression(ModelStackWithNoteRow* rowStack, int32_t pos, Expression& expression) {
	auto* row = rowStack->getNoteRow();
	// The region a note's expression covers, as when it's lifted with a pad.
	int32_t region = row->getDistanceToNextNote(pos, rowStack);
	int32_t loopLength = rowStack->getLoopLength();
	bool ok = true;
	forEachExpressionParam(rowStack, [&](int32_t m, ModelStackWithAutoParam* paramStack) {
		ok = ok && paramStack->autoParam->copyNodes(pos, region, loopLength, &expression.dimensions[m]);
	});
	return ok;
}

void NoteClipboard::clear() {
	while (entries_) {
		auto* next = entries_->next;
		entries_->~Entry();
		delugeDealloc(entries_);
		entries_ = next;
	}
	cut_ = false;
	preview_ = false;
	sourceClip_ = nullptr;
	sourceSong_ = nullptr;
	previewClip_ = nullptr;
}

void NoteClipboard::songDestroyed(const Song* song) {
	if (sourceSong_ == song) {
		clear();
	}
}

void NoteClipboard::reset() {
	clear(); // Also discards a pending cut and exits paste placement without deleting source notes.
	learnCopyStarted_ = false;
	notePulseOff_ = false;
	shownPasteMode_.reset();
	uiTimerManager.unsetTimer(TimerName::NOTE_CLIPBOARD_BLINK);
	// Keep consumed pad releases suppressed, even if a preview pad is still held.
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
}

uint8_t NoteClipboard::iconNoteCount() const {
	uint8_t count = 0;
	for (auto* entry = entries_; entry && count < 6; entry = entry->next) {
		++count;
	}
	return count;
}

bool NoteClipboard::clipboardNoteVisible() {
	if (!hasNotes()) {
		notePulseOff_ = false;
		return false;
	}
	if (!uiTimerManager.isTimerSet(TimerName::NOTE_CLIPBOARD_BLINK)) {
		uiTimerManager.setTimer(TimerName::NOTE_CLIPBOARD_BLINK, notePulseOff_ ? 200 : 2400);
	}
	return !notePulseOff_;
}

void NoteClipboard::blinkClipboardNote() {
	if (getCurrentUI() != &soundEditor || !soundEditor.inNoteEditor()) {
		notePulseOff_ = false;
		return;
	}
	notePulseOff_ = hasNotes() && !notePulseOff_;
	// Rendering the clipboard icons schedules the next tick. Leaving their page
	// stops the animation automatically, without redrawing unrelated screens.
	renderUIsForOled();
}

bool NoteClipboard::appendNote(const Note& note, ModelStackWithNoteRow* rowStack, int32_t visual) {
	int32_t rowId = rowStack->noteRowId;
	for (auto* entry = entries_; entry; entry = entry->next) {
		if (entry->rowId == rowId && entry->note.pos == note.pos) {
			return true;
		}
	}
	void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(Entry));
	if (!memory) {
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	}
	auto* entry = new (memory)
	    Entry{note, rowId, visual, kit_ ? 0 : rowId - sourceClip_->getDisplayAnchorYNote(rowId, sourceSong_), entries_};
	if (!captureExpression(rowStack, note.pos, entry->expression)) {
		entry->~Entry();
		delugeDealloc(entry);
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	}
	if (!entries_) {
		originPos_ = note.pos;
		originVisual_ = visual;
	}
	else {
		originPos_ = std::min(originPos_, note.pos);
		// Grid rows increase upward: the highest row is the top of the copied shape.
		originVisual_ = std::max(originVisual_, visual);
	}
	entries_ = entry;
	return true;
}

bool NoteClipboard::appendTarget(const EditPadPress& target) {
	char memory[MODEL_STACK_MAX_SIZE];
	auto* stack = currentSong->setupModelStackWithCurrentClip(memory);
	auto* rowStack = instrumentClipView.get_note_edit_row(stack, target);
	auto* row = rowStack->getNoteRowAllowNull();
	if (!row) {
		return true;
	}
	auto* clip = getCurrentInstrumentClip();
	int32_t visual =
	    kit_ ? rowStack->noteRowId
	         : clip->getYVisualFromYNote(clip->getDisplayAnchorYNote(rowStack->noteRowId, currentSong), currentSong);
	for (int32_t i = row->notes.search(target.intendedPos, GREATER_OR_EQUAL); i < row->notes.getNumElements(); ++i) {
		auto* note = row->notes.getElement(i);
		if (target.isBlurredSquare ? note->pos - target.intendedPos >= target.intendedLength
		                           : note->pos != target.intendedPos) {
			break;
		}
		if (!appendNote(*note, rowStack, visual)) {
			return false;
		}
	}
	return true;
}

bool NoteClipboard::captureSelection() {
	sourceClip_ = getCurrentInstrumentClip();
	sourceSong_ = currentSong;
	kit_ = sourceClip_->output->type == OutputType::KIT;
	copiedScreenWidth_ = shownScreenWidth();
	for (const auto& target : instrumentClipView.get_note_edit_targets()) {
		if (target.isActive && !appendTarget(target)) {
			clear();
			return false;
		}
	}
	if (!entries_) {
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_SELECT_NOTE));
		return false;
	}
	return true;
}

bool NoteClipboard::copySelection(bool cut) {
	NoteClipboard captured;
	if (!captured.captureSelection()) {
		return false;
	}
	clear();
	std::swap(entries_, captured.entries_);
	sourceClip_ = captured.sourceClip_;
	sourceSong_ = captured.sourceSong_;
	kit_ = captured.kit_;
	originPos_ = captured.originPos_;
	originVisual_ = captured.originVisual_;
	copiedScreenWidth_ = captured.copiedScreenWidth_;
	cut_ = cut;
	instrumentClipView.dontDeleteNotesOnDepress();
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	renderUIsForOled();
	display->displayPopup(l10n::get(cut ? l10n::String::STRING_FOR_NOTES_CUT : l10n::String::STRING_FOR_NOTES_COPIED));
	return true;
}

bool NoteClipboard::isSourceNote(int32_t rowId, int32_t pos) const {
	for (auto* entry = entries_; entry; entry = entry->next) {
		if (entry->rowId == rowId && entry->note.pos == pos) {
			return true;
		}
	}
	return false;
}

bool NoteClipboard::sourceStillMatches() {
	if (sourceSong_ != currentSong || sourceClip_ != getCurrentInstrumentClip()) {
		return false;
	}
	for (auto* entry = entries_; entry; entry = entry->next) {
		auto* row = findRow(sourceClip_, entry->rowId);
		auto* note = row ? row->notes.getElement(row->notes.search(entry->note.pos, GREATER_OR_EQUAL)) : nullptr;
		if (!note || !sameNote(*note, entry->note)) {
			return false;
		}
	}
	return true;
}

int32_t NoteClipboard::shownScreenWidth() {
	// Measured as Learn + horizontal encoder measures it, so the two clipboards scale notes alike.
	return instrumentClipView.getPosFromSquare(kDisplayWidth) - instrumentClipView.getPosFromSquare(0);
}

int64_t NoteClipboard::scaledOffset(int64_t ticks) const {
	return scaleNotePasteOffset(ticks, copiedScreenWidth_, pasteScreenWidth_);
}

int32_t NoteClipboard::scaledLength(const Entry& entry) const {
	return scaleNotePasteLength(entry.note.pos - originPos_, entry.note.length, copiedScreenWidth_, pasteScreenWidth_);
}

bool NoteClipboard::destination(const Entry& entry, int32_t& rowId, int32_t& pos) {
	auto* clip = getCurrentInstrumentClip();
	int64_t position = static_cast<int64_t>(pastePos_) + scaledOffset(entry.note.pos - originPos_);
	if (position < 0 || position > kMaxSequenceLength) {
		return false;
	}
	pos = position;
	int32_t visual = pasteVisual_ + entry.visual - originVisual_;
	if (kit_) {
		rowId = visual;
		return rowId >= 0 && rowId < clip->getNumNoteRows();
	}
	rowId = clip->getYNoteFromYDisplay(visual - clip->yScroll, currentSong) + entry.accidental;
	return clip->isScrollWithinRange(0, rowId);
}

int32_t NoteClipboard::pastedLength(const Entry& entry, int32_t rowId, int32_t pos) {
	int32_t length = scaledLength(entry);
	if (firmly_) {
		return length;
	}
	auto* clip = getCurrentInstrumentClip();
	auto* row = findRow(clip, rowId);
	if (row == nullptr) {
		return length;
	}
	char memory[MODEL_STACK_MAX_SIZE];
	auto* stack = currentSong->setupModelStackWithCurrentClip(memory);
	int32_t loopLength = stack->addNoteRow(rowId, row)->getLoopLength();
	for (int32_t i = 0; i < row->notes.getNumElements(); ++i) {
		auto* other = row->notes.getElement(i);
		if (cut_ && isSourceNote(rowId, other->pos)) {
			continue;
		}
		length = gentleNotePasteLength(pos, length, other->pos, other->length, loopLength);
		if (!length) {
			break;
		}
	}
	return length;
}

NoteClipboard::PasteCheck NoteClipboard::checkPaste() {
	auto* clip = getCurrentInstrumentClip();
	// Every paste and preview checks first, so this is the zoom they place notes at.
	pasteScreenWidth_ = shownScreenWidth();
	if (!entries_ || sourceSong_ != currentSong) {
		return PasteCheck::EMPTY;
	}
	if (!preview_ || previewClip_ != clip) {
		return PasteCheck::NO_SQUARE;
	}
	if (kit_ != (clip->output->type == OutputType::KIT)) {
		return PasteCheck::TRACK_TYPE;
	}
	if (cut_ && !sourceStillMatches()) {
		return PasteCheck::NOTES_CHANGED;
	}
	char memory[MODEL_STACK_MAX_SIZE];
	auto* stack = currentSong->setupModelStackWithCurrentClip(memory);
	bool anyFits = false;
	for (auto* entry = entries_; entry; entry = entry->next) {
		int32_t rowId, pos;
		if (!destination(*entry, rowId, pos)) {
			return PasteCheck::DOESNT_FIT;
		}
		auto* row = findRow(clip, rowId);
		int32_t loop = row != nullptr ? stack->addNoteRow(rowId, row)->getLoopLength() : clip->loopLength;
		int32_t length = scaledLength(*entry);
		if (!notePasteFits(pos, length, loop)) {
			return PasteCheck::DOESNT_FIT;
		}
		// An accidental keeps its semitone offset from the in-scale row it lands on, so it can land on the same pitch
		// as another copied note (C# and D pasted where D lands on F: C# becomes E + 1 = F). Never stack two notes.
		// Scaled down, notes from one source row can land on one another too: the pattern is too dense to paste zoomed
		// out this far.
		for (auto* other = entry->next; other; other = other->next) {
			if (other->rowId == entry->rowId && !scaling()) {
				continue; // Notes from one source row keep their spacing, so they can't collide with each other.
			}
			int32_t otherRowId, otherPos;
			if (destination(*other, otherRowId, otherPos) && otherRowId == rowId
			    && pos < static_cast<int64_t>(otherPos) + scaledLength(*other)
			    && otherPos < static_cast<int64_t>(pos) + length) {
				return PasteCheck::DOESNT_FIT;
			}
		}
		int32_t addedLength = pastedLength(*entry, rowId, pos);
		// A cut must move the complete selection, never discard a blocked source note.
		if (cut_ && addedLength != length) {
			return PasteCheck::DOESNT_FIT;
		}
		anyFits |= addedLength > 0;
	}
	return anyFits ? PasteCheck::OK : PasteCheck::DOESNT_FIT;
}

void NoteClipboard::showPasteProblem(PasteCheck check) {
	using enum l10n::String;
	l10n::String message = STRING_FOR_CANT_PASTE_HERE;
	switch (check) {
	case PasteCheck::OK:
		return;
	case PasteCheck::EMPTY:
		message = STRING_FOR_COPY_NOTES_FIRST;
		break;
	case PasteCheck::NO_SQUARE:
		message = STRING_FOR_PICK_PASTE_SQUARE;
		break;
	case PasteCheck::TRACK_TYPE:
		message = STRING_FOR_CANT_PASTE_KIT_SYNTH;
		break;
	case PasteCheck::NOTES_CHANGED:
		message = STRING_FOR_NOTES_CHANGED;
		break;
	case PasteCheck::DOESNT_FIT:
		break;
	}
	display->displayPopup(l10n::get(message));
}

bool NoteClipboard::previewAt(int32_t x, int32_t y) {
	if (!entries_) {
		showPasteProblem(PasteCheck::EMPTY);
		return false;
	}
	pastePos_ = instrumentClipView.getPosFromSquare(x);
	pasteVisual_ = getCurrentInstrumentClip()->yScroll + y;
	previewClip_ = getCurrentInstrumentClip();
	preview_ = true;
	consumedPads_[y] |= 1u << x;
	PasteCheck check = checkPaste();
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	showPasteProblem(check);
	return check == PasteCheck::OK;
}

void NoteClipboard::cancelPreview() {
	preview_ = false;
	previewClip_ = nullptr;
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
}

bool NoteClipboard::pastePadAction(int32_t x, int32_t y) {
	auto mode = highlightedPasteMode();
	// With nothing to paste, the press selects notes as on any other item.
	if (!mode || !hasNotes()) {
		return false;
	}
	firmly_ = *mode;
	previewAt(x, y);
	return true;
}

void NoteClipboard::syncPasteItem() {
	auto mode = highlightedPasteMode();
	if (mode != shownPasteMode_) {
		shownPasteMode_ = mode;
		uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
	}
}

void NoteClipboard::abandonPlacement() {
	cancelPreview();
	// A cut is a pending move of notes that may no longer be there.
	if (cut_) {
		clear();
	}
}

void NoteClipboard::exitEditor() {
	// The clipboard belongs to the note editor session: closing the editor, by any path, empties it.
	reset();
}

bool NoteClipboard::commit(bool deleteOnly) {
	PasteCheck check = deleteOnly ? (sourceStillMatches() ? PasteCheck::OK : PasteCheck::NOTES_CHANGED) : checkPaste();
	if (check != PasteCheck::OK) {
		showPasteProblem(check);
		return false;
	}
	auto* clip = getCurrentInstrumentClip();
	RowChange* changes = nullptr;
	auto cleanup = util::finally([&] {
		while (changes) {
			auto* next = changes->next;
			changes->~RowChange();
			delugeDealloc(changes);
			changes = next;
		}
	});
	char memory[MODEL_STACK_MAX_SIZE];
	auto* stack = currentSong->setupModelStackWithCurrentClip(memory);
	auto stage = [&](int32_t id) -> RowChange* {
		for (auto* change = changes; change; change = change->next) {
			if (change->id == id) {
				return change;
			}
		}
		auto* row = findRow(clip, id);
		if (!row && !kit_) {
			row = clip->getOrCreateNoteRowForYNote(id, stack)->getNoteRowAllowNull();
		}
		if (!row) {
			return nullptr;
		}
		void* storage = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(RowChange));
		if (!storage) {
			return nullptr;
		}
		auto* change = new (storage) RowChange;
		change->id = id;
		change->next = changes;
		changes = change;
		if (!change->notes.cloneFrom(&row->notes)) {
			return nullptr;
		}
		storage = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceNoteArrayChange));
		if (!storage) {
			return nullptr;
		}
		NoteVector empty;
		change->undo = new (storage) ConsequenceNoteArrayChange(clip, id, &empty, true);
		return change;
	};
	auto ramError = [] {
		display->displayError(Error::INSUFFICIENT_RAM);
		return false;
	};
	if (cut_ || deleteOnly) {
		for (auto* entry = entries_; entry; entry = entry->next) {
			auto* change = stage(entry->rowId);
			if (!change) {
				return ramError();
			}
			change->notes.deleteAtKey(entry->note.pos);
		}
	}
	int64_t firmEnd = pastePos_;
	if (!deleteOnly && firmly_) {
		int32_t bottom = pasteVisual_;
		for (auto* entry = entries_; entry; entry = entry->next) {
			firmEnd = std::max(firmEnd, static_cast<int64_t>(pastePos_) + scaledOffset(entry->note.pos - originPos_)
			                                + scaledLength(*entry));
			bottom = std::min(bottom, pasteVisual_ + entry->visual - originVisual_);
		}
		// Existing rows only, so staging can't create a row and move the array being walked.
		for (int32_t rowIndex = 0; rowIndex < clip->noteRows.getNumElements(); ++rowIndex) {
			auto* row = clip->noteRows.getElement(rowIndex);
			int32_t id = kit_ ? rowIndex : row->y;
			int32_t visual =
			    kit_ ? id : clip->getYVisualFromYNote(clip->getDisplayAnchorYNote(id, currentSong), currentSong);
			if (visual < bottom || visual > pasteVisual_) {
				continue;
			}
			int32_t loopLength = stack->addNoteRow(id, row)->getLoopLength();
			auto* change = stage(id);
			if (!change) {
				return ramError();
			}
			change->clearedForFirmPaste = clearPasteRange(change->notes, loopLength, pastePos_, firmEnd);
		}
	}
	for (auto* entry = entries_; entry; entry = entry->next) {
		entry->placed = false;
	}
	if (!deleteOnly) {
		std::optional<accidentals::SpelledKey> key;
		if (!kit_ && clip->isScaleModeClip()) {
			key.emplace(currentSong->key);
		}
		for (auto* entry = entries_; entry; entry = entry->next) {
			int32_t rowId, pos;
			if (!destination(*entry, rowId, pos)) {
				return false;
			}
			int32_t length = pastedLength(*entry, rowId, pos);
			if (!length) {
				continue;
			}
			auto* change = stage(rowId);
			if (!change) {
				return ramError();
			}
			if (firmly_) {
				// An accidental landing on an in-scale pitch can sit on a row outside the cleared rectangle. canPaste()
				// ruled out overlapping pasted notes, so this only clears what was there before.
				int32_t loopLength = stack->addNoteRow(rowId, findRow(clip, rowId))->getLoopLength();
				clearPasteRange(change->notes, loopLength, pos, static_cast<int64_t>(pos) + length);
			}
			int32_t index = change->notes.insertAtKey(pos);
			if (index < 0) {
				return ramError();
			}
			auto* note = change->notes.getElement(index);
			*note = entry->note;
			// Placement establishes a new anchor (the in-scale row it was pasted on); discard the source lineage.
			note->anchorMarker =
			    key ? accidentals::markerFor(rowId, rowId - entry->accidental, *key) : AnchorMarker::derived();
			note->pos = pos;
			note->length = length;
			entry->placed = true;
		}
	}
	Action* action = actionLogger.getNewAction(deleteOnly ? ActionType::NOTE_EDIT : ActionType::NOTES_PASTE,
	                                           ActionAddition::NOT_ALLOWED);
	if (!action) {
		return ramError();
	}
	// Nothing in this loop allocates memory or can fail: undo owns every original row.
	for (auto* change = changes; change; change = change->next) {
		// Creating another melodic row can relocate the note-row array; resolve by ID again.
		findRow(clip, change->id)->notes.swapStateWith(&change->notes);
		change->undo->backedUpNoteVector.swapStateWith(&change->notes);
		action->addConsequence(change->undo);
		change->undo = nullptr;
	}
	// Expression (MPE) goes with its notes, as when moving them with the pads: it's cleared where notes were removed,
	// then each pasted note brings its own (or none) up to the next note in its new row. As on that path, running out
	// of memory for it doesn't stop the edit.
	auto rowStackFor = [&](int32_t id) { return stack->addNoteRow(id, findRow(clip, id)); };
	for (auto* change = changes; change; change = change->next) {
		if (change->clearedForFirmPaste) {
			clearExpression(rowStackFor(change->id), pastePos_, std::min<int64_t>(firmEnd - pastePos_, INT32_MAX),
			                action);
		}
	}
	if (cut_ || deleteOnly) {
		for (auto* entry = entries_; entry; entry = entry->next) {
			auto* rowStack = rowStackFor(entry->rowId);
			int32_t pos = entry->note.pos;
			clearExpression(rowStack, pos, rowStack->getNoteRow()->getDistanceToNextNote(pos, rowStack), action);
		}
	}
	for (auto* entry = entries_; entry; entry = entry->next) {
		int32_t rowId, pos;
		if (!entry->placed || !destination(*entry, rowId, pos)) {
			continue;
		}
		auto* rowStack = rowStackFor(rowId);
		auto* row = rowStack->getNoteRow();
		if (entry->expression.any()) {
			row->paramManager.ensureExpressionParamSetExists(kit_);
		}
		int32_t region = row->getDistanceToNextNote(pos, rowStack);
		int32_t loopLength = rowStack->getLoopLength();
		forEachExpressionParam(rowStack, [&](int32_t m, ModelStackWithAutoParam* paramStack) {
			paramStack->autoParam->insertStolenNodes(paramStack, pos, region, loopLength, action,
			                                         &entry->expression.dimensions[m]);
		});
	}
	finishEdit();
	return true;
}

void NoteClipboard::finishEdit() {
	instrumentClipView.dontDeleteNotesOnDepress();
	instrumentClipView.endAllEditPadPresses();
	instrumentClipView.clearRememberedNotes();
	instrumentClipView.stopSelectedNotePulsing();
	instrumentClipView.reassessAllAuditionStatus();
	getCurrentInstrumentClip()->expectEvent();
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0xFFFFFFFF);
	if (getCurrentUI() == &soundEditor) {
		soundEditor.getCurrentMenuItem()->readValueAgain();
	}
}

void NoteClipboard::setPasteMode(bool firmly) {
	firmly_ = firmly;
	uiNeedsRendering(&instrumentClipView, 0xFFFFFFFF, 0);
}

bool NoteClipboard::paste(bool firmly) {
	setPasteMode(firmly);
	if (!commit(false)) {
		return false;
	}
	if (cut_) {
		clear(); // A successful cut is consumed; it cannot delete the old sources twice.
	}
	else {
		cancelPreview(); // The copy stays on the clipboard: press another pad to place it again.
	}
	display->displayPopup(l10n::get(l10n::String::STRING_FOR_NOTES_PASTED));
	return true;
}

bool NoteClipboard::deleteSelection() {
	NoteClipboard selected;
	if (!selected.captureSelection() || !selected.commit(true)) {
		return false;
	}
	abandonPlacement();
	display->displayPopup(l10n::get(l10n::String::STRING_FOR_NOTES_DELETED));
	return true;
}

void NoteClipboard::learnButton(bool) {
	// Each Learn hold starts a fresh copy gesture; only subsequent pad presses copy notes.
	learnCopyStarted_ = false;
}

bool NoteClipboard::copySquare(int32_t x, int32_t y) {
	auto* clip = getCurrentInstrumentClip();
	char memory[MODEL_STACK_MAX_SIZE];
	auto* stack = currentSong->setupModelStackWithCurrentClip(memory);
	auto* rowStack = AccidentalRows::noteRowForPad(x, y, stack);
	auto* row = rowStack->getNoteRowAllowNull();
	if (!row) {
		return false;
	}
	SquareInfo square;
	row->getSquareInfo(x, rowStack->getLoopLength(), square);
	if (!square.numNotes) {
		return false;
	}
	if (!learnCopyStarted_ || sourceClip_ != clip || sourceSong_ != currentSong) {
		clear();
		sourceClip_ = clip;
		sourceSong_ = currentSong;
		kit_ = clip->output->type == OutputType::KIT;
		copiedScreenWidth_ = shownScreenWidth();
	}
	if (square.squareType == SQUARE_NOTE_TAIL && square.firstNote) {
		if (!appendNote(*square.firstNote, rowStack, clip->yScroll + y)) {
			clear();
			learnCopyStarted_ = false;
			return false;
		}
		learnCopyStarted_ = true;
		renderUIsForOled();
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_NOTES_COPIED));
		return true;
	}
	int32_t start = instrumentClipView.getPosFromSquare(x);
	int32_t end = start + instrumentClipView.getSquareWidth(x, rowStack->getLoopLength());
	int32_t visual = clip->yScroll + y;
	for (int32_t i = row->notes.search(start, GREATER_OR_EQUAL); i < row->notes.getNumElements(); ++i) {
		auto* note = row->notes.getElement(i);
		if (note->pos >= end) {
			break;
		}
		if (!appendNote(*note, rowStack, visual)) {
			clear();
			learnCopyStarted_ = false;
			return false;
		}
	}
	learnCopyStarted_ = hasNotes();
	if (learnCopyStarted_) {
		renderUIsForOled();
		display->displayPopup(l10n::get(l10n::String::STRING_FOR_NOTES_COPIED));
	}
	return learnCopyStarted_;
}

bool NoteClipboard::consumePadRelease(int32_t x, int32_t y, int32_t velocity) {
	if (!velocity && (consumedPads_[y] & (1u << x))) {
		consumedPads_[y] &= ~(1u << x);
		return true;
	}
	return false;
}

bool NoteClipboard::shortcutPadAction(int32_t x, int32_t y, int32_t velocity) {
	if (velocity) {
		// A claimed release can go to another view (Learn + pad, Song, release pad), leaving its claim behind. A new
		// press starts over, so that claim can't swallow the release of a press that isn't ours.
		consumedPads_[y] &= ~(1u << x);
	}
	else if (consumePadRelease(x, y, velocity)) {
		return true;
	}
	if (!velocity
	    || (getCurrentUI() != &instrumentClipView && !(getCurrentUI() == &soundEditor && soundEditor.inNoteEditor()))) {
		return false;
	}
	bool learn = Buttons::isButtonPressed(hid::button::LEARN);
	bool gentle = Buttons::isShiftButtonPressed() && Buttons::isButtonPressed(hid::button::CROSS_SCREEN_EDIT);
	if (!learn && !gentle) {
		return false;
	}
	consumedPads_[y] |= 1u << x;
	if (Buttons::isShiftButtonPressed()) {
		if (gentle) {
			Buttons::considerCrossScreenReleaseForCrossScreenMode = false;
		}
		setPasteMode(learn);
		if (previewAt(x, y)) {
			paste(learn);
		}
		cancelPreview();
	}
	else {
		copySquare(x, y);
	}
	return true;
}

void NoteClipboard::renderPreview(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth]) {
	// The preview belongs to the highlighted paste item, and shows that item's mode.
	auto mode = highlightedPasteMode();
	if (!mode) {
		return;
	}
	firmly_ = *mode;
	if (!canPaste()) {
		return;
	}
	auto* clip = getCurrentInstrumentClip();
	for (auto* entry = entries_; entry; entry = entry->next) {
		int32_t rowId, pos;
		if (!destination(*entry, rowId, pos)) {
			continue;
		}
		int32_t length = pastedLength(*entry, rowId, pos);
		if (!length) {
			continue;
		}
		int32_t y =
		    (kit_ ? rowId : clip->getYVisualFromYNote(clip->getDisplayAnchorYNote(rowId, currentSong), currentSong))
		    - clip->yScroll;
		if (y < 0 || y >= kDisplayHeight || !(whichRows & (1u << y))) {
			continue;
		}
		int32_t first = instrumentClipView.getSquareFromPos(pos);
		int32_t last = instrumentClipView.getSquareFromPos(pos + length - 1);
		for (int32_t x = std::max<int32_t>(0, first); x <= std::min<int32_t>(last, kDisplayWidth - 1); ++x) {
			image[y][x] = x == first ? RGB{70, 70, 70} : RGB{25, 25, 25};
		}
	}
}
} // namespace deluge::gui
