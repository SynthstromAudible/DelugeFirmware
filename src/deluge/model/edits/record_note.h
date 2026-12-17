#pragma once

/// @file
/// @brief Live recording's note writes as model operations: a note recorded at its start, and its end. Their inverse is
///        exact: the notes the take added, removed or changed on a row, each with its values, so undo is right in
///        whatever order a take's notes and its clip's length changes lie in the step.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "project/note_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

class ModelStackWithNoteRow;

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

/// @brief A note recorded live at @p pos (the engine has decided the place: quantized, the take's end).
class RecordNoteOn final : public ReversibleEdit {
public:
	/// @param row      The row.
	/// @param pos      Where the note starts, in ticks.
	/// @param velocity Its velocity.
	/// @param reversed Whether the clip plays reversed: the note goes in as a reversed take writes it.
	RecordNoteOn(project::NoteRowAddress row, int32_t pos, uint8_t velocity, bool reversed)
	    : row_(row), pos_(pos), velocity_(velocity), reversed_(reversed) {}

	/// @return The changes undone, as RecordedNotes (none with no step to record into); Error::BUG for a gone row.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return RECORDED_NOTES.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::RECORDED_NOTES; }
	/// @return The row's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @return The distance to the next note from the note added, once applied: 0 when the add was refused.
	[[nodiscard]] int32_t distance_to_next() const noexcept { return distance_to_next_; }

private:
	project::NoteRowAddress row_;
	int32_t pos_;
	uint8_t velocity_;
	bool reversed_;
	int32_t distance_to_next_ = 0;
};

/// @brief A live note ended: the note the engine found set to its end, its lift the note-off's velocity.
class RecordNoteOff final : public ReversibleEdit {
public:
	/// @param row  The row.
	/// @param end  Which note ends where (the engine's decision).
	/// @param lift The note-off's velocity.
	RecordNoteOff(project::NoteRowAddress row, RecordedNoteEnd end, uint8_t lift) : row_(row), end_(end), lift_(lift) {}

	/// @return The changes undone, as RecordedNotes (none with no step); Error::BUG for a gone row or note.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return RECORDED_NOTES.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::RECORDED_NOTES; }
	/// @return The row's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::NoteRowAddress row_;
	RecordedNoteEnd end_;
	uint8_t lift_;
};

} // namespace deluge::edits

namespace deluge::edits {

/// @brief The note add a live note-on makes, as RecordNoteOn and the write for a row with no address share it.
/// @return The distance from the note added to the next, or 0 when the add was refused.
int32_t write_recorded_note_on(NoteRow& row, ModelStackWithNoteRow* stack, int32_t pos, uint8_t velocity,
                               bool reversed);

/// @brief The end a live note-off writes, as RecordNoteOff and the write for a row with no address share it: a
///        reversed take's wrap moves the note under one structural section.
void write_recorded_note_end(NoteRow& row, const RecordedNoteEnd& end, uint8_t lift);

} // namespace deluge::edits
