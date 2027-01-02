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

#pragma once

#include "definitions_cxx.hpp"
#include "gui/colour/rgb.h"
#include "model/note/note.h"
#include "modulation/params/param_node.h"
#include <cstdint>
#include <optional>

class InstrumentClip;
class ModelStackWithNoteRow;
class Song;

namespace deluge::gui {
struct EditPadPress;

// A selected-note clipboard, independent of the existing whole-screen pattern clipboard.
class NoteClipboard {
public:
	NoteClipboard() = default;
	NoteClipboard(const NoteClipboard&) = delete;
	NoteClipboard& operator=(const NoteClipboard&) = delete;
	~NoteClipboard();
	bool copySelection(bool cut);
	void songDestroyed(const Song* song);
	bool clipboardNoteVisible();
	uint8_t iconNoteCount() const;
	void blinkClipboardNote();
	bool deleteSelection();
	bool hasNotes() const { return entries_ != nullptr; }
	bool previewAt(int32_t x, int32_t y);
	bool paste(bool firmly);
	void setPasteMode(bool firmly);
	/// In the note editor with Paste Firmly or Paste Gently highlighted and notes on the clipboard, a grid press
	/// places the paste preview instead of selecting notes. True if it did.
	bool pastePadAction(int32_t x, int32_t y);
	/// Call after the note editor's highlighted item may have changed: shows or hides the paste preview.
	void syncPasteItem();
	void cancelPreview();
	void exitEditor();
	void learnButton(bool on);
	bool shortcutPadAction(int32_t x, int32_t y, int32_t velocity);
	void renderPreview(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth]);

private:
	// Why a paste can't happen here, in the order they're checked.
	enum class PasteCheck : uint8_t { OK, EMPTY, NO_SQUARE, TRACK_TYPE, NOTES_CHANGED, DOESNT_FIT };

	// A note's expression (MPE) nodes, up to the next note in its row, as moving a note with the pads carries them.
	struct Expression {
		StolenParamNodes dimensions[kNumExpressionDimensions]{};
		Expression() = default;
		Expression(const Expression&) = delete;
		Expression& operator=(const Expression&) = delete;
		~Expression();
		bool any() const;
	};
	struct Entry {
		Note note;
		int32_t rowId;
		int32_t visual;
		int32_t accidental;
		Entry* next = nullptr;
		Expression expression{};
		bool placed = false; // Pasted by the commit in progress
	};
	Entry* entries_ = nullptr;
	InstrumentClip* sourceClip_ = nullptr;
	Song* sourceSong_ = nullptr;
	InstrumentClip* previewClip_ = nullptr;
	bool kit_ = false;
	bool cut_ = false;
	bool preview_ = false;
	bool firmly_ = false;
	std::optional<bool> shownPasteMode_; // The highlighted paste item (firmly or not) the grid was last drawn for
	bool learnCopyStarted_ = false;
	bool notePulseOff_ = false;
	int32_t originPos_ = 0;
	int32_t originVisual_ = 0; // Highest displayed row: the top edge of the copied pattern.
	int32_t pastePos_ = 0;
	int32_t pasteVisual_ = 0;
	// Screen widths in ticks when the notes were copied and now. As with Learn + horizontal encoder, pasted notes are
	// scaled by their ratio, so notes copied zoomed out keep their place on the grid when pasted zoomed in.
	int32_t copiedScreenWidth_ = 0;
	int32_t pasteScreenWidth_ = 0;
	uint32_t consumedPads_[kDisplayHeight]{};

	void clear();
	void reset();
	void abandonPlacement();
	bool captureSelection();
	bool appendTarget(const EditPadPress& target);
	bool appendNote(const Note& note, ModelStackWithNoteRow* rowStack, int32_t visual);
	bool copySquare(int32_t x, int32_t y);
	bool sourceStillMatches();
	bool isSourceNote(int32_t rowId, int32_t pos) const;
	static int32_t shownScreenWidth();
	[[nodiscard]] bool scaling() const { return pasteScreenWidth_ != copiedScreenWidth_; }
	[[nodiscard]] int64_t scaledOffset(int64_t ticks) const;
	[[nodiscard]] int32_t scaledLength(const Entry& entry) const;
	bool destination(const Entry& entry, int32_t& rowId, int32_t& pos);
	PasteCheck checkPaste();
	bool canPaste() { return checkPaste() == PasteCheck::OK; }
	static void showPasteProblem(PasteCheck check);
	bool consumePadRelease(int32_t x, int32_t y, int32_t velocity);
	bool captureExpression(ModelStackWithNoteRow* rowStack, int32_t pos, Expression& expression);
	int32_t pastedLength(const Entry& entry, int32_t rowId, int32_t pos);
	bool commit(bool deleteOnly);
	void finishEdit();
};

extern NoteClipboard noteClipboard;
} // namespace deluge::gui
