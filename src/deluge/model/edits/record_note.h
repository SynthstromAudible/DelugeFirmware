#pragma once

/// @file
/// @brief Live recording's note writes: a note recorded at its start and its end, each a frame of the take's whose
///        version pairs its step holds; and a take's note changes on a row as exact entries (RecordedNotes), which the
///        drain records for the changes the render reports.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "project/note_address.h"

import std.compat;

class InstrumentClip;
class ModelStackWithNoteRow;
class Song;

namespace deluge::edits {

/// @brief A take's note changes on one row, as exact entries, the newest first.
class RecordedNotes final : public ReversibleEdit {
public:
	/// @brief One change.
	struct Entry {
		/// @brief What the change was.
		enum class Kind : uint8_t {
			ADDED,   ///< @ref after was added: undo removes it.
			REMOVED, ///< @ref before was removed: undo puts it back.
			CHANGED, ///< The note at one position became @ref after (its length, lift, values): undo puts @ref
			         ///< before back. A moved note is a REMOVED and an ADDED.
		};
		Kind kind;
		Note before{}; ///< REMOVED, CHANGED: the note as it was.
		Note after{};  ///< ADDED, CHANGED: the note as it is.
	};

	/// @brief The changes from @p before to @p after on one row: every note only in @p after added, only in @p before
	///        removed, and at one position in both but different, changed.
	[[nodiscard]] static std::vector<Entry> diff(const NoteVector& before, const NoteVector& after);

	/// @param row     The row.
	/// @param entries The changes, the newest first.
	RecordedNotes(project::NoteRowAddress row, std::vector<Entry>&& entries)
	    : row_(row), entries_(std::move(entries)) {}

	/// @return The opposite changes, as RecordedNotes; Error::BUG for a gone row.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes and its entries'.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + entries_.capacity() * sizeof(Entry);
	}
	/// @return RECORDED_NOTES: a take's changes on one row are one inverse.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::RECORDED_NOTES; }
	/// @return The row's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @brief Takes a newer turn's changes before its own: undo applies them first.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;

private:
	project::NoteRowAddress row_;
	std::vector<Entry> entries_;
};

} // namespace deluge::edits

namespace deluge::edits {

/// @brief The note add a live note-on makes (record_note_on()).
/// @return The distance from the note added to the next, or 0 when the add was refused.
int32_t write_recorded_note_on(NoteRow& row, ModelStackWithNoteRow* stack, int32_t pos, uint8_t velocity,
                               bool reversed);

/// @brief The end a live note-off writes (record_note_end()): a reversed take's wrap moves the note under one
///        structural section.
void write_recorded_note_end(NoteRow& row, const RecordedNoteEnd& end, uint8_t lift);

/// @brief [interaction] A note recorded live at @p pos on @p row of @p clip (the engine has decided the place:
/// quantized,
///        the take's end), written in a frame of the take's (record_take_writes) held by its pass's RECORD step; on a
///        row undo cannot name, or with no step to be had (an arrangement take), written unrecorded.
/// @param reversed Whether the clip plays reversed: the note goes in as a reversed take writes it.
/// @return The distance from the note added to the next, or 0 when the add was refused.
int32_t record_note_on(::Song& song, ::InstrumentClip& clip, NoteRow& row, int32_t pos, uint8_t velocity,
                       bool reversed);

/// @brief [interaction] A live note ended on @p row of @p clip: @p end (the engine's decision) written, its lift
///        @p lift, as record_note_on() writes a note.
void record_note_end(::Song& song, ::InstrumentClip& clip, NoteRow& row, const RecordedNoteEnd& end, uint8_t lift);

} // namespace deluge::edits
